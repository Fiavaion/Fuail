// The connection through WinHTTP, asynchronous so that it can be given up at any moment.
#include <fuail/core/endpoint.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>
#include <windows.h>
#include <winhttp.h>

namespace fuail {

namespace {

constexpr std::size_t most_reply_bytes = std::size_t{4} << 20U; // 4 MiB; an answer is a few KiB

class Handle {
public:
    explicit Handle(HINTERNET handle) : handle_(handle) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&&) = delete;
    Handle& operator=(Handle&&) = delete;
    ~Handle() { close(); }
    [[nodiscard]] HINTERNET get() const { return handle_; }
    void close() {
        if (handle_ != nullptr) {
            WinHttpCloseHandle(std::exchange(handle_, nullptr));
        }
    }

private:
    HINTERNET handle_;
};

// What the callback, on a thread of WinHTTP's, tells the caller.
struct Progress {
    HANDLE step = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE closed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::mutex mutex;
    DWORD error = 0;
    DWORD bytes = 0;

    Progress() = default;
    Progress(const Progress&) = delete;
    Progress& operator=(const Progress&) = delete;
    Progress(Progress&&) = delete;
    Progress& operator=(Progress&&) = delete;
    ~Progress() {
        CloseHandle(step);
        CloseHandle(closed);
    }
};

void CALLBACK told(HINTERNET /*handle*/, DWORD_PTR context, DWORD status, LPVOID info,
                   DWORD length) {
    auto* progress = reinterpret_cast<Progress*>(context); // NOLINT(performance-no-int-to-ptr)
    if (progress == nullptr) {
        return;
    }
    switch (status) {
    case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
        SetEvent(progress->closed);
        return;
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR: {
        const std::scoped_lock lock(progress->mutex);
        progress->error = static_cast<WINHTTP_ASYNC_RESULT*>(info)->dwError;
        break;
    }
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE: {
        const std::scoped_lock lock(progress->mutex);
        progress->bytes = length;
        break;
    }
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
        break;
    default:
        return;
    }
    SetEvent(progress->step);
}

std::wstring wide(std::string_view text) {
    const int size = static_cast<int>(text.size());
    std::wstring out(
        static_cast<std::size_t>(MultiByteToWideChar(CP_UTF8, 0, text.data(), size, nullptr, 0)),
        L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), size, out.data(), static_cast<int>(out.size()));
    return out;
}

} // namespace

std::optional<std::string> ask_endpoint(const AiEndpoint& endpoint, const std::string& body,
                                        const std::atomic<bool>& stop, double timeout_s,
                                        Message& error) {
    error = {};
    const auto fail = [&](const char* key) {
        error = {key, {{"url", endpoint.url}}};
        return std::nullopt;
    };
    const std::wstring url =
        wide(endpoint.url) + (endpoint.url.ends_with('/') ? L"" : L"/") + L"chat/completions";
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    if (WinHttpCrackUrl(url.c_str(), 0, 0, &parts) == FALSE) {
        return fail("endpoint.error.address");
    }
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    const std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);

    Progress progress; // outlives the request, whose last callback is awaited below
    const Handle session(WinHttpOpen(L"fuail", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC));
    const Handle connection(session.get() != nullptr
                                ? WinHttpConnect(session.get(), host.c_str(), parts.nPort, 0)
                                : nullptr);
    Handle request(
        connection.get() != nullptr
            ? WinHttpOpenRequest(connection.get(), L"POST", path.c_str(), nullptr,
                                 WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                 parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
            : nullptr);
    if (request.get() == nullptr) {
        return fail("endpoint.error.unreachable");
    }
    DWORD off = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off));
    DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof(never));
    // The deadline below is the only limit; a model may think for minutes before its first byte.
    WinHttpSetTimeouts(request.get(), 0, 0, 0, 0);
    auto context = reinterpret_cast<DWORD_PTR>(&progress);
    if (WinHttpSetOption(request.get(), WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context)) ==
            FALSE ||
        WinHttpSetStatusCallback(request.get(), told, WINHTTP_CALLBACK_FLAG_ALL_NOTIFICATIONS, 0) ==
            WINHTTP_INVALID_STATUS_CALLBACK) {
        return fail("endpoint.error.unreachable");
    }

    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                              std::chrono::duration<double>(timeout_s));
    enum class Outcome : std::uint8_t { done, failed, late, stopped };
    // Waits for the step just started.
    const auto wait = [&](BOOL started) {
        if (started == FALSE) {
            return Outcome::failed;
        }
        while (WaitForSingleObject(progress.step, 50) != WAIT_OBJECT_0) {
            if (stop) {
                return Outcome::stopped;
            }
            if (std::chrono::steady_clock::now() > deadline) {
                return Outcome::late;
            }
        }
        const std::scoped_lock lock(progress.mutex);
        return progress.error == 0 ? Outcome::done : Outcome::failed;
    };

    std::string sent = body; // WinHTTP takes it as writable
    std::string reply;
    DWORD status = 0;
    const Outcome outcome = [&] {
        const auto size = static_cast<DWORD>(sent.size());
        Outcome at =
            wait(WinHttpSendRequest(request.get(), L"Content-Type: application/json\r\n",
                                    static_cast<DWORD>(-1), sent.data(), size, size, context));
        if (at != Outcome::done) {
            return at;
        }
        at = wait(WinHttpReceiveResponse(request.get(), nullptr));
        if (at != Outcome::done) {
            return at;
        }
        DWORD length = sizeof(status);
        WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &length,
                            WINHTTP_NO_HEADER_INDEX);
        std::vector<char> part(std::size_t{16} << 10U);
        while (reply.size() <= most_reply_bytes) {
            at = wait(WinHttpReadData(request.get(), part.data(), static_cast<DWORD>(part.size()),
                                      nullptr));
            if (at != Outcome::done) {
                // The read still owns `part`: end it first.
                request.close();
                WaitForSingleObject(progress.closed, INFINITE);
                return at;
            }
            const std::scoped_lock lock(progress.mutex);
            if (progress.bytes == 0) {
                return Outcome::done;
            }
            reply.append(part.data(), progress.bytes);
        }
        return Outcome::failed;
    }();
    request.close();
    WaitForSingleObject(progress.closed, INFINITE);

    switch (outcome) {
    case Outcome::stopped:
        return std::nullopt;
    case Outcome::late:
        return fail("endpoint.error.late");
    case Outcome::failed:
        return fail("endpoint.error.unreachable");
    case Outcome::done:
        break;
    }
    if (status != 200) {
        error = {
            "endpoint.error.refused",
            {{"url", endpoint.url}, {"status", std::to_string(status)}, {"model", endpoint.model}}};
        return std::nullopt;
    }
    return reply;
}

} // namespace fuail

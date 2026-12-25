// Running programs on Windows (see program.hpp).
#include "program.hpp"

#include <fuail/core/paths.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <system_error>
#include <windows.h>

namespace fuail::app::editor {

namespace {

constexpr std::size_t kept_errors = 2000; // bytes
constexpr DWORD poll_ms = 30;

struct CloseHandleOf {
    void operator()(HANDLE h) const { CloseHandle(h); }
};
using Handle = std::unique_ptr<void, CloseHandleOf>;

std::wstring wide(const std::string& utf8) {
    return to_path(utf8).wstring();
}

// One argument as the C runtime splits a command line: quoted, with the backslashes before a quote
// doubled.
void append_argument(std::wstring& line, const std::wstring& argument) {
    line += L" \"";
    std::size_t slashes = 0;
    for (const wchar_t c : argument) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        if (c == L'"') {
            line.append(2 * slashes + 1, L'\\');
        } else {
            line.append(slashes, L'\\');
        }
        slashes = 0;
        line += c;
    }
    line.append(2 * slashes, L'\\');
    line += L'"';
}

// What is waiting in the pipe, added to `errors`.
void drain(HANDLE pipe, std::string& errors) {
    DWORD waiting = 0;
    while (PeekNamedPipe(pipe, nullptr, 0, nullptr, &waiting, nullptr) != 0 && waiting > 0) {
        std::array<char, 1024> buffer{};
        DWORD got = 0;
        if (ReadFile(pipe, buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr) == 0) {
            return;
        }
        errors.append(buffer.data(), got);
        if (errors.size() > kept_errors) {
            errors.erase(0, errors.size() - kept_errors);
        }
    }
}

} // namespace

std::optional<std::string> find_program(const std::string& name) {
    const DWORD length = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    std::wstring path(length, L'\0');
    path.resize(length == 0 ? 0 : GetEnvironmentVariableW(L"PATH", path.data(), length));
    for (std::size_t from = 0; from < path.size();) {
        const std::size_t to = std::min(path.find(L';', from), path.size());
        std::wstring folder = path.substr(from, to - from);
        std::erase(folder, L'"');
        from = to + 1;
        const std::filesystem::path file = std::filesystem::path(folder) / (wide(name) + L".exe");
        std::error_code error;
        if (file.is_absolute() && std::filesystem::is_regular_file(file, error)) {
            return path_text(file);
        }
    }
    return std::nullopt;
}

ProgramResult run_program(const std::string& program, const std::vector<std::string>& arguments,
                          const std::atomic<bool>& stop) {
    ProgramResult result;
    const std::wstring file = wide(program);
    if (!std::filesystem::path(file).is_absolute()) {
        return result;
    }
    std::wstring line = L"\"" + file + L"\"";
    for (const std::string& argument : arguments) {
        append_argument(line, wide(argument));
    }

    SECURITY_ATTRIBUTES inherited{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE read_end = nullptr;
    HANDLE write_end = nullptr;
    if (CreatePipe(&read_end, &write_end, &inherited, 0) == 0) {
        return result;
    }
    const Handle reading(read_end);
    Handle writing(write_end);
    SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);
    const HANDLE nothing =
        CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    &inherited, OPEN_EXISTING, 0, nullptr);
    if (nothing == INVALID_HANDLE_VALUE) {
        return result;
    }
    const Handle null_device(nothing);

    // The program inherits these two handles and no other of this process.
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<std::byte> storage(size);
    auto* const list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (InitializeProcThreadAttributeList(list, 1, 0, &size) == 0) {
        return result;
    }
    std::array<HANDLE, 2> handles{write_end, nothing};
    UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                              static_cast<void*>(handles.data()), sizeof(handles), nullptr,
                              nullptr);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = nothing;
    startup.StartupInfo.hStdOutput = nothing;
    startup.StartupInfo.hStdError = write_end;
    startup.lpAttributeList = list;
    PROCESS_INFORMATION process{};
    result.started = CreateProcessW(file.c_str(), line.data(), nullptr, nullptr, TRUE,
                                    CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                                    nullptr, &startup.StartupInfo, &process) != 0;
    DeleteProcThreadAttributeList(list);
    writing.reset();
    if (!result.started) {
        return result;
    }
    const Handle running(process.hProcess);
    const Handle thread(process.hThread);
    while (WaitForSingleObject(process.hProcess, poll_ms) == WAIT_TIMEOUT) {
        drain(read_end, result.errors);
        if (stop && !result.stopped) {
            result.stopped = true;
            TerminateProcess(process.hProcess, 1);
        }
    }
    drain(read_end, result.errors);
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    result.exit_code = static_cast<int>(code);
    return result;
}

std::uint64_t this_process() {
    return GetCurrentProcessId();
}

bool is_running(std::uint64_t process) {
    // Windows gives a number again once its process has ended, so the program must match too.
    const auto program = [](HANDLE handle) {
        std::wstring path(32768, L'\0');
        auto length = static_cast<DWORD>(path.size());
        path.resize(QueryFullProcessImageNameW(handle, 0, path.data(), &length) != 0 ? length : 0);
        return std::filesystem::path(path).filename();
    };
    const Handle handle(
        OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(process)));
    DWORD code = 0;
    return handle != nullptr && GetExitCodeProcess(handle.get(), &code) != 0 &&
           code == STILL_ACTIVE && program(handle.get()) == program(GetCurrentProcess());
}

} // namespace fuail::app::editor

// A server on this computer for tests of the connection to the language model (D16, D23): it writes
// down what it is sent and gives the answers it was made with. Windows only, as the connection is.
#pragma once

#include <fuail/core/machine_config.hpp>

#include <doctest/doctest.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <winsock2.h>
#include <ws2tcpip.h>

namespace fuail::test {

// Answers each connection with the next of its replies, then stops listening. An empty reply is
// none at all: the connection stays open until the client gives up.
class LocalServer {
public:
    explicit LocalServer(std::vector<std::string> replies) : replies_(std::move(replies)) {
        WSADATA data{};
        REQUIRE(WSAStartup(MAKEWORD(2, 2), &data) == 0);
        listener_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in at{};
        at.sin_family = AF_INET;
        at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        REQUIRE(bind(listener_, reinterpret_cast<sockaddr*>(&at), sizeof(at)) == 0);
        REQUIRE(listen(listener_, 4) == 0);
        int size = sizeof(at);
        REQUIRE(getsockname(listener_, reinterpret_cast<sockaddr*>(&at), &size) == 0);
        port_ = ntohs(at.sin_port);
        thread_ = std::thread([this] { serve(); });
    }
    LocalServer(const LocalServer&) = delete;
    LocalServer& operator=(const LocalServer&) = delete;
    LocalServer(LocalServer&&) = delete;
    LocalServer& operator=(LocalServer&&) = delete;
    ~LocalServer() {
        closesocket(listener_); // ends a waiting accept
        thread_.join();
        WSACleanup();
    }

    [[nodiscard]] AiEndpoint endpoint() const {
        return {"http://127.0.0.1:" + std::to_string(port_) + "/v1", "a-model"};
    }
    [[nodiscard]] int connections() const { return connections_; }
    // Read it after the call has returned.
    [[nodiscard]] const std::string& received() const { return received_; }

private:
    void serve() {
        for (const std::string& reply : replies_) {
            const SOCKET client = accept(listener_, nullptr, nullptr);
            if (client == INVALID_SOCKET) {
                return;
            }
            ++connections_;
            std::string text;
            std::array<char, 4096> part{};
            while (!whole(text)) {
                const int n = recv(client, part.data(), static_cast<int>(part.size()), 0);
                if (n <= 0) {
                    break;
                }
                text.append(part.data(), static_cast<std::size_t>(n));
            }
            received_ = text;
            if (reply.empty()) {
                recv(client, part.data(), 1, 0);
            } else {
                send(client, reply.data(), static_cast<int>(reply.size()), 0);
            }
            closesocket(client);
        }
    }
    static bool whole(const std::string& text) {
        const std::size_t head = text.find("\r\n\r\n");
        const std::size_t length = text.find("Content-Length: ");
        return head != std::string::npos && length != std::string::npos &&
               text.size() >= head + 4 + std::stoul(text.substr(length + 16));
    }

    std::vector<std::string> replies_;
    SOCKET listener_ = INVALID_SOCKET;
    unsigned short port_ = 0;
    std::atomic<int> connections_{0};
    std::string received_;
    std::thread thread_;
};

inline std::string http(const std::string& status, const std::string& body,
                        const std::string& header = {}) {
    return "HTTP/1.1 " + status + "\r\n" + header +
           "Content-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" +
           body;
}

} // namespace fuail::test

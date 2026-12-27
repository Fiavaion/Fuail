// The connection to the language model (D16, D23; M6 C20), against a server in this process that
// writes down what it is sent. Windows only, as the connection is (TD-002).
#include <fuail/core/endpoint.hpp>
#include <fuail/core/message.hpp>

#include <doctest/doctest.h>

#ifdef _WIN32

#include "../support/local_server.hpp"

#include <atomic>
#include <chrono>
#include <future>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <thread>

namespace {

using namespace fuail;
using fuail::test::http;
using fuail::test::LocalServer;
using Clock = std::chrono::steady_clock;

double seconds_since(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

} // namespace

TEST_CASE("D23: the question goes to the endpoint's chat address and its reply comes back") {
    const std::string answer(70000, 'x'); // more than one read
    const LocalServer server({http("200 OK", answer)});
    const std::atomic<bool> stop{false};
    Message error;
    const auto got = ask_endpoint(server.endpoint(), R"({"q":"á"})", stop, 10.0, error);
    REQUIRE_MESSAGE(got, error.key);
    CHECK(*got == answer);
    CHECK(server.received().starts_with("POST /v1/chat/completions HTTP/1.1\r\n"));
    CHECK(server.received().ends_with("\r\n\r\n{\"q\":\"á\"}"));
    CHECK(server.received().find("Cookie") == std::string::npos);
}

TEST_CASE("D16: a redirect is not followed") {
    const LocalServer elsewhere({http("200 OK", "{}")});
    const std::string to = elsewhere.endpoint().url;
    const LocalServer server({http("302 Found", "", "Location: " + to + "\r\n")});
    const std::atomic<bool> stop{false};
    Message error;
    CHECK_FALSE(ask_endpoint(server.endpoint(), "{}", stop, 10.0, error));
    CHECK(error.key == "endpoint.error.refused");
    CHECK(elsewhere.connections() == 0);
}

TEST_CASE("D23: what goes wrong at the endpoint is told apart") {
    const std::atomic<bool> stop{false};
    Message error;
    {
        const LocalServer server({http("404 Not Found", "no such model")});
        CHECK_FALSE(ask_endpoint(server.endpoint(), "{}", stop, 10.0, error));
        CHECK(error.key == "endpoint.error.refused");
    }
    {
        const LocalServer server({""});
        const Clock::time_point start = Clock::now();
        CHECK_FALSE(ask_endpoint(server.endpoint(), "{}", stop, 0.5, error));
        CHECK(error.key == "endpoint.error.late");
        CHECK(seconds_since(start) < 3.0);
    }
    AiEndpoint gone;
    {
        const LocalServer server({});
        gone = server.endpoint();
    }
    CHECK_FALSE(ask_endpoint(gone, "{}", stop, 10.0, error));
    CHECK(error.key == "endpoint.error.unreachable");
    CHECK_FALSE(ask_endpoint({"nowhere", "m"}, "{}", stop, 10.0, error));
    CHECK(error.key == "endpoint.error.address");
}

TEST_CASE("D23: a question can be given up while it waits") {
    const LocalServer server({""});
    std::atomic<bool> stop{false};
    Message error{"left over", {}};
    const Clock::time_point start = Clock::now();
    auto asked = std::async(std::launch::async, [&] {
        return ask_endpoint(server.endpoint(), "{}", stop, 60.0, error);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    stop = true;
    CHECK_FALSE(asked.get());
    CHECK(error.empty());
    CHECK(seconds_since(start) < 3.0);
}

#endif

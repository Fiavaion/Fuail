#include <fuail/core/endpoint.hpp>

namespace fuail {

std::optional<std::string> ask_endpoint(const AiEndpoint& /*endpoint*/, const std::string& /*body*/,
                                        const std::atomic<bool>& /*stop*/, double /*timeout_s*/,
                                        Message& error) {
    error = {"endpoint.error.unsupported", {}};
    return std::nullopt;
}

} // namespace fuail

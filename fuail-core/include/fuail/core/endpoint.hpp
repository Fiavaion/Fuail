// The language model's server (D23): the only address the program ever connects to, and only when
// the machine config names one (D16). Windows only so far; elsewhere every call fails with a
// message that says so.
#pragma once

#include <fuail/core/machine_config.hpp>
#include <fuail/core/message.hpp>

#include <atomic>
#include <optional>
#include <string>

namespace fuail {

// Posts JSON to the endpoint's /chat/completions and returns the body of its reply. Blocks until
// there is one, `timeout_s` has passed or `stop` is set, so call it off the window's thread.
// Follows no redirect, sends no cookies and uses no proxy: nothing goes anywhere but to that
// server. On failure returns nullopt and sets `error`, which stays empty when it was stopped.
[[nodiscard]] std::optional<std::string> ask_endpoint(const AiEndpoint& endpoint,
                                                      const std::string& body,
                                                      const std::atomic<bool>& stop,
                                                      double timeout_s, Message& error);

} // namespace fuail

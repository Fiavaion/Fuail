// A user-facing message from the core: a string-table key and its placeholder values (D17).
// The core never builds English sentences; the shell and the CLI translate these.
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace fuail {

struct Message {
    std::string key;
    std::vector<std::pair<std::string, std::string>> args; // placeholder name, value

    [[nodiscard]] bool empty() const { return key.empty(); }
};

} // namespace fuail

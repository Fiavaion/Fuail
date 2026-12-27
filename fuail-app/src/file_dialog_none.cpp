// No native file dialogs on this platform (see file_dialog.hpp).
#include "file_dialog.hpp"

namespace fuail::app {

bool can_browse() {
    return false;
}

std::optional<std::string> browse(const FileDialog& /*dialog*/, const std::string& /*start*/) {
    return std::nullopt;
}

} // namespace fuail::app

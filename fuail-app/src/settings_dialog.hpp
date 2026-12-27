// The Settings and Credits windows (FR-APP-03, FR-APP-04, FR-APP-07, NFR-UX-03).
#pragma once

#include "editor/settings.hpp"

#include <fuail/core/i18n.hpp>
#include <fuail/core/machine_config.hpp>
#include <fuail/core/message.hpp>

#include <cstddef>
#include <optional>
#include <string>

namespace fuail::app {

class SettingsDialog {
public:
    void open() { opening_ = true; }
    // Changes `settings` as things are chosen. `where` is the machine's own file, if there is one.
    void draw(editor::Settings& settings, const i18n::Translator& tr, const MachineConfig& machine,
              const std::optional<std::string>& where);

private:
    void keys(editor::Settings& settings, const i18n::Translator& tr);

    bool opening_ = false;
    std::string asking_{};   // the action whose new shortcut is waited for
    std::string clash_{};    // why the last one was refused
    std::string clash_at_{}; // and for which action
};

class CreditsDialog {
public:
    void open() { opening_ = true; }
    void draw(const i18n::Translator& tr, bool update_notices);

private:
    bool opening_ = false;
    std::size_t chosen_ = 0;
};

} // namespace fuail::app

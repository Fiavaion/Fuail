// The Properties panel: typed values for the selection and the active tool's settings
// (FR-PAT-02, FR-PAT-06, FR-PAT-07, FR-PAT-12, NFR-UX-05), the selected seam (FR-SEW-04), and where
// the selected piece starts round the body and whether it is frozen (ADR 0005, FR-SIM-06), and
// its interfacing (FR-PNT-05), and the pictures behind the pattern (FR-IMP-07).
#pragma once

#include "editor/editor.hpp"

#include <fuail/core/i18n.hpp>

#include <array>

namespace fuail::app {

class PropertiesPanel {
public:
    // Draws the panel's contents into the current window.
    void draw(editor::Editor& editor, const i18n::Translator& tr);

private:
    void piece(editor::Editor& editor, const i18n::Translator& tr);
    static void item(editor::Editor& editor, const i18n::Translator& tr);
    static void placement(editor::Editor& editor, const i18n::Translator& tr);
    static void seam(editor::Editor& editor, const i18n::Translator& tr, const pattern::Seam& seam);
    static void sew_draft(editor::Editor& editor, const i18n::Translator& tr);
    static void interfacing(editor::Editor& editor, const i18n::Translator& tr);
    static void paint(editor::Editor& editor, const i18n::Translator& tr);
    static void backgrounds(editor::Editor& editor, const i18n::Translator& tr);
    static void tool(editor::Editor& editor, const i18n::Translator& tr);

    static constexpr std::size_t name_capacity = 256;
    std::array<char, name_capacity> name_{};
    bool name_editing_ = false;
};

} // namespace fuail::app

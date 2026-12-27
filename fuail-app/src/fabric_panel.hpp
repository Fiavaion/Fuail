// The Fabric panel (FR-FAB-01, FR-FAB-02, FR-FAB-06): the project's fabrics, adding them from the
// built-in presets, a library folder or a .fufab file, assigning them to the selected piece, and
// editing the selected fabric's values in physical units (D7). Every change is a command, so Undo
// and Redo cover it.
#pragma once

#include "editor/editor.hpp"
#include "editor/fabrics.hpp"
#include "fabric_tests_section.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/uuid.hpp>

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::app {

// "Calico (default)" in the current language: what a piece with no fabric is cut from.
[[nodiscard]] std::string default_fabric_name(const i18n::Translator& tr);

class FabricPanel {
public:
    // Reads the library folder (FR-FAB-06), as --fabric-library does. Files that cannot be used
    // are listed with their problem; nothing blocks.
    void set_library(const std::string& folder);

    // Draws the panel's contents into the current window.
    void draw(editor::Editor& editor, const i18n::Translator& tr);
    // The fabric to measure from a photo (FR-AI-01), when that was asked for on this frame.
    [[nodiscard]] const std::optional<Uuid>& photo_of() const { return photo_of_; }

private:
    static constexpr std::size_t text_capacity = 1024;
    using TextBuffer = std::array<char, text_capacity>;

    void fabric_list(editor::Editor& editor, const i18n::Translator& tr);
    void selected_piece(editor::Editor& editor, const i18n::Translator& tr);
    void add_fabrics(editor::Editor& editor, const i18n::Translator& tr);
    void library(editor::Editor& editor, const i18n::Translator& tr);
    void fabric_editor(editor::Editor& editor, const i18n::Translator& tr);
    // How the fabric looks (FR-FAB-07), and its print on the selected piece (FR-VIS-02).
    void look(editor::Editor& editor, const i18n::Translator& tr, const pattern::ProjectFabric& pf);
    void look_colour(editor::Editor& editor, const i18n::Translator& tr,
                     const pattern::ProjectFabric& pf, const char* key,
                     fabric::Rgb fabric::Appearance::* colour);
    void look_number(editor::Editor& editor, const i18n::Translator& tr,
                     const pattern::ProjectFabric& pf, std::string_view key);
    void look_picture(editor::Editor& editor, const i18n::Translator& tr,
                      const pattern::ProjectFabric& pf, const char* slot,
                      const std::string& current, std::span<char> path);
    void print_placement(editor::Editor& editor, const i18n::Translator& tr,
                         const pattern::Piece& piece);
    void parameter(editor::Editor& editor, const i18n::Translator& tr,
                   const pattern::ProjectFabric& pf, const editor::FabricField& field);
    // Records the result of an action: a refusal is shown beside `where`.
    void result(const editor::Editor& editor, bool done, const char* where);
    // The result of editing the parameter `where`; notes when it was measured and no longer is.
    void edited(const editor::Editor& editor, editor::Editor::FabricEdit edit, const char* where);
    // An added fabric's result; selects it.
    void added(const editor::Editor& editor, const std::optional<Uuid>& id, const char* where);
    void show_problem(const i18n::Translator& tr, const char* where) const;

    std::optional<Uuid> selected_;
    // The parameter whose measured value a hand edit replaced last, until another fabric is chosen.
    std::optional<std::string> now_provisional_;
    std::optional<Message> problem_;
    const char* problem_at_ = ""; // the place the problem belongs to
    std::string notice_;          // a success message, such as an export's path

    int preset_ = 0;
    TextBuffer name_{};
    bool name_editing_ = false;
    TextBuffer import_path_{};
    TextBuffer export_path_{};
    TextBuffer texture_path_{};
    TextBuffer normal_map_path_{};
    // A colour being chosen: set once, when the mouse or the field lets go, so it is one undo.
    struct ColourEdit {
        Uuid fabric;
        std::string key;
        fabric::Rgb value{};
    };
    std::optional<ColourEdit> colour_edit_{};
    FabricTestsSection tests_;
    std::optional<Uuid> photo_of_;

    TextBuffer library_folder_{};
    std::optional<std::vector<fabric::LibraryEntry>> library_;
    Message library_error_;
};

} // namespace fuail::app

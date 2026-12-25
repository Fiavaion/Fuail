// The File menu's dialogs for paper patterns: tracing a photo or scan (FR-IMP-03, FR-IMP-05), and
// printing the sheets that go in the photo (PRD 4.2.1).
#pragma once

#include "editor/editor.hpp"
#include "image_import.hpp"

#include <fuail/core/digitise.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/message.hpp>
#include <fuail/render/gpu.hpp>

#include <array>
#include <cstddef>
#include <future>
#include <optional>
#include <string>
#include <vector>

namespace fuail::app {

// One of a kind, so its members stay in the order they are read, not the tightest one.
// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding)
class PhotoDialogs {
public:
    // The items of the File menu that open the dialogs.
    void menu_items(const i18n::Translator& tr);
    // Draws whichever dialog is open.
    void draw(const render::Gpu& gpu, editor::Editor& editor, const i18n::Translator& tr);

private:
    // What was found in a photo or scan.
    struct Traced {
        std::optional<digitise::FlatPicture> flat;
        digitise::PaperPieces paper;
        Message error;
    };

    void begin(const char* id);
    void trace_dialog(editor::Editor& editor, const i18n::Translator& tr);
    void start(const editor::Editor& editor, const i18n::Translator& tr);
    void found(const Traced& traced, const editor::Editor& editor, const i18n::Translator& tr);
    void preview(const Traced& traced);
    bool add(const Traced& traced, editor::Editor& editor);
    void sheet_dialog(const i18n::Translator& tr);

    static constexpr std::size_t path_capacity = 1024;
    std::array<char, path_capacity> path_{};
    const char* open_ = nullptr; // a dialog to open on this frame
    bool focus_path_ = false;
    std::optional<Message> error_;

    bool scan_ = false;
    double line_mm_ = digitise::check_line_mm;
    double dots_per_inch_ = 0.0;
    std::future<Traced> job_;
    bool stale_ = false;      // what the running job brings is not wanted
    std::string traced_path_; // the file the pieces were found in
    std::optional<Traced> traced_;
    std::vector<char> wanted_; // whether each piece is to be added
    bool keep_picture_ = true;
    wgpu::TextureView texture_;

    digitise::Sheet sheet_ = digitise::Sheet::a4;
    std::optional<Message> saved_;
};

} // namespace fuail::app

// The File menu's dialogs for patterns: importing a pattern file with its scale step (FR-IMP-01,
// FR-IMP-02), laying a picture behind the pattern (FR-IMP-05, FR-IMP-07), and exporting the pattern
// (FR-EXP-05, FR-EXP-06).
#pragma once

#include "editor/editor.hpp"
#include "editor/pattern_files.hpp"
#include "file_dialog.hpp"
#include "image_import.hpp"

#include <fuail/core/i18n.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern_pdf.hpp>

#include <array>
#include <cstddef>
#include <future>
#include <optional>
#include <string>

namespace fuail::app {

class PatternDialogs {
public:
    // The items of the File menu that open the dialogs.
    void menu_items(const editor::Editor& editor, const i18n::Translator& tr);
    // Draws whichever dialog is open.
    void draw(editor::Editor& editor, const i18n::Translator& tr);

private:
    void begin(const char* id);
    // The start of a dialog that reads a file: its path and a button; true when it is to be read.
    bool read_path(const i18n::Translator& tr, const char* path_key, const FileDialog& dialog);
    void collect();
    void show_error(const i18n::Translator& tr) const;
    void import_dialog(editor::Editor& editor, const i18n::Translator& tr);
    // What to bring in from a PDF: which kinds of line, and how its pages go together.
    void pdf_step(editor::PatternDraft& draft, const editor::Editor& editor,
                  const i18n::Translator& tr);
    void scale_step(editor::PatternDraft& draft, const editor::Editor& editor,
                    const i18n::Translator& tr);
    void preview(editor::PatternDraft& draft);
    void picture_dialog(editor::Editor& editor, const i18n::Translator& tr);
    void export_dialog(const editor::Editor& editor, const i18n::Translator& tr);

    static constexpr std::size_t path_capacity = 1024;
    std::array<char, path_capacity> path_{};
    const char* open_ = nullptr; // a dialog to open on this frame
    bool focus_path_ = false;
    std::optional<Message> error_;

    // Files are read beside the window's own work: a large one takes seconds.
    struct Read {
        std::optional<editor::PatternDraft> draft{};
        std::optional<Picture> picture{};
        std::string path;
        Message error{};
    };
    std::future<Read> reading_;
    bool stale_ = false; // what is being read is not wanted

    std::optional<editor::PatternDraft> draft_;
    std::size_t next_end_ = 0; // the end that the next click in the drawing moves

    std::optional<Picture> picture_;
    std::string picture_path_;
    double picture_width_mm_ = 0.0;

    editor::PatternFormat format_ = editor::PatternFormat::pdf;
    io::PatternPdfOptions pdf_;
    std::optional<Message> saved_;
};

} // namespace fuail::app

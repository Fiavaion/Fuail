// Bringing patterns in and taking them out (FR-IMP-01, FR-IMP-02, FR-EXP-05, FR-EXP-06): the scale
// step of an import, and writing the pattern in each format. No ImGui here.
#pragma once

#include <fuail/core/i18n.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/pattern_import.hpp>
#include <fuail/core/pattern_pdf.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace fuail::app::editor {

// A pattern file that has been read and waits for the student to confirm its size: either as it
// is, or by the real distance between two of its corners.
class PatternDraft {
public:
    // nullopt, with `error` set, when the file cannot be read or holds no pattern.
    [[nodiscard]] static std::optional<PatternDraft> read(const std::string& path,
                                                          i18n::Language language, Message& error);

    // The pieces at the size now chosen.
    [[nodiscard]] const std::vector<pattern::Piece>& pieces() const { return import_.pieces; }
    [[nodiscard]] const std::vector<Message>& warnings() const { return import_.warnings; }
    // Whether the file said how large it is; otherwise the size is a guess.
    [[nodiscard]] bool scale_from_file() const { return import_.scale_from_file; }
    // The corners of the box round the pieces, mm.
    [[nodiscard]] pattern::Vec2 low() const;
    [[nodiscard]] pattern::Vec2 high() const;

    // The two corners measured, 0 and 1: at first the leftmost and the rightmost.
    [[nodiscard]] pattern::Vec2 end(std::size_t which) const { return corners_[ends_.at(which)]; }
    // Moves an end to the corner nearest to `at`, or along to the next or previous corner.
    void pick(std::size_t which, pattern::Vec2 at);
    void step(std::size_t which, bool back);
    [[nodiscard]] double distance_mm() const;
    // Resizes everything so that the ends are this far apart; false when that cannot be.
    bool set_distance(double mm);

private:
    io::PatternImport import_;
    std::vector<pattern::Vec2> corners_;
    std::array<std::size_t, 2> ends_{};
};

enum class PatternFormat : std::uint8_t { pdf, svg, dxf };

// The format's file ending, without the dot.
[[nodiscard]] const char* pattern_extension(PatternFormat format);

// Writes the pattern to `path`. The PDF's page count is put in `pages`; the others have none (0).
[[nodiscard]] std::optional<Message> save_pattern(const pattern::Project& project,
                                                  PatternFormat format,
                                                  const io::PatternPdfOptions& pdf,
                                                  const std::string& path, std::size_t& pages);

} // namespace fuail::app::editor

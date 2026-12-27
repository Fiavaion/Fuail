// Paper patterns from photos and scans (FR-IMP-03, FR-IMP-05; ADR 0012): the sheets to print, the
// flat picture at a known scale, and the outlines of the paper in it.
#pragma once

#include <fuail/core/i18n.hpp>
#include <fuail/core/image.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/uuid.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace fuail::digitise {

// --- what is printed ---------------------------------------------------------------------------

enum class Sheet : std::uint8_t {
    a4,
    a3,
    corners, // an A4 page of four small boards, to cut apart and lay round a large piece
};

// Every sheet has a line this long, to check that the printer kept the size.
inline constexpr double check_line_mm = 150.0;

// The page's size, and the black rectangles on it, by their lower left and upper right corners:
// mm, y up, from the page's lower left corner.
struct PrintedSheet {
    pattern::Vec2 size;
    std::vector<std::array<pattern::Vec2, 2>> black;
};
[[nodiscard]] PrintedSheet printed_sheet(Sheet sheet);
// The page as a PDF, with its instructions.
[[nodiscard]] std::string sheet_pdf(Sheet sheet, i18n::Language language);

// --- the camera --------------------------------------------------------------------------------

// A pinhole camera with radial distortion looking at the flat table. Table points are mm, y up.
struct Camera {
    double width = 0.0; // of the photo, pixels; the optical axis is at its middle
    double height = 0.0;
    double focal = 0.0; // pixels
    double k1 = 0.0;
    double k2 = 0.0;
    std::array<double, 9> rotation{1, 0, 0, 0, 1, 0, 0, 0, 1}; // table to camera, by rows
    std::array<double, 3> translation{};                       // mm

    // The pixel (y down, 0 at the middle of the first pixel) where a table point appears; nullopt
    // behind the camera.
    [[nodiscard]] std::optional<pattern::Vec2> project(pattern::Vec2 table) const;
    // The table point seen at a pixel; nullopt above the horizon.
    [[nodiscard]] std::optional<pattern::Vec2> table_point(pattern::Vec2 pixel) const;
};

// --- from a photo to outlines ------------------------------------------------------------------

// So small that what follows from a step is in proportion to it.
inline constexpr double likely_step = 0.01;

struct FlatPicture {
    Image image; // seen from straight above; clear where the photo did not reach
    double mm_per_pixel = 1.0;
    // How far, root mean square, the sheets' corners lie from where they were printed. 0 for a
    // scan.
    double residual_mm = 0.0;
    std::size_t corners = 0; // the corners measured
    // The outlines of the printed boards, mm from the picture's lower left corner, y up.
    std::vector<std::array<pattern::Vec2, 4>> boards;
    // The camera found, and others that fit almost as well: likely_step of a standard deviation
    // away in each independent direction. Empty for a scan.
    std::optional<Camera> camera;
    std::vector<Camera> also_likely;
};

// The error above which the student is warned (PRD 4.2.1).
inline constexpr double warn_error_mm = 1.0;

// Finds the printed sheets in a photo and undoes the camera's view. `measured_line_mm` is the
// length of the printed check line as the student measured it. On failure returns nullopt and sets
// `error`; never throws.
[[nodiscard]] std::optional<FlatPicture> flatten_photo(const Image& photo, double measured_line_mm,
                                                       Message& error);
// A scan, which is flat already.
[[nodiscard]] FlatPicture flat_scan(Image scan, double mm_per_pixel);

struct TracedPaper {
    std::vector<pattern::Node> outline; // anticlockwise, mm from the picture's lower left corner
    // How far a length across this piece may be out (95% of the time), or the residual if larger.
    double error_mm = 0.0;
};

// The outline of every piece of paper that lies whole in the picture, the largest first. On
// failure, or when there is none, returns an empty list and sets `error`; never throws.
[[nodiscard]] std::vector<TracedPaper> trace_paper(const FlatPicture& picture, UuidSource& ids,
                                                   Message& error);

// The traced paper as pattern pieces, called by the string table of `names` and numbered from
// `first`.
struct PaperPieces {
    std::vector<pattern::Piece> pieces;
    std::vector<double> error_mm;  // of each piece (see TracedPaper)
    std::vector<Message> warnings; // a sheet that does not fit, and pieces above warn_error_mm
};
[[nodiscard]] PaperPieces paper_pieces(const FlatPicture& picture, UuidSource& ids, Message& error,
                                       i18n::Language names, std::size_t first = 1);

} // namespace fuail::digitise

#include "boards.hpp"

#include "../io/pdf_writer.hpp"

#include <algorithm>
#include <numeric>
#include <string_view>

namespace fuail::digitise {

using pattern::Vec2;

namespace {

constexpr Vec2 a4{210.0, 297.0};
constexpr Vec2 a3{297.0, 420.0};
constexpr double margin = 15.0;
constexpr double text_size = 3.6;
constexpr double marker_share = 0.75; // of a square's side
constexpr int marker_modules = 7;     // 5 by 5 bits and a black border

Vec2 page_size(Sheet sheet) {
    return sheet == Sheet::a3 ? a3 : a4;
}

cv::aruco::CharucoBoard make_board(int across, int down, float square, int first_id) {
    std::vector<int> ids(static_cast<std::size_t>(across) * static_cast<std::size_t>(down) / 2);
    std::iota(ids.begin(), ids.end(), first_id);
    return {cv::Size(across, down), square, static_cast<float>(marker_share) * square,
            cv::aruco::getPredefinedDictionary(cv::aruco::DICT_5X5_250), ids};
}

std::vector<Board> make_boards() {
    std::vector<Board> out;
    // The numbers never change once sheets are printed: a new layout takes new ones.
    out.push_back({Sheet::a4, {27.0, a4.y - margin}, make_board(6, 9, 26.0F, 0)});
    out.push_back({Sheet::a3, {27.0, a3.y - margin}, make_board(9, 13, 27.0F, 27)});
    constexpr float small = 21.0F;
    int id = 100;
    for (const double y : {a4.y - margin, a4.y - margin - 96.0}) {
        for (const double x : {15.0, 111.0}) {
            out.push_back({Sheet::corners, {x, y}, make_board(4, 4, small, id)});
            id += 8;
        }
    }
    return out;
}

// Lines of text down the page from `top`; returns where the next would start.
double paragraph(io::PdfPage& page, double top, double width, double size, std::string_view words) {
    for (const std::string& line : io::wrap_text(words, size, width)) {
        top -= 1.3 * size;
        page.text({margin, top}, size, line);
    }
    return top - 0.6 * size;
}

} // namespace

const std::vector<Board>& boards() {
    static const std::vector<Board> all = make_boards();
    return all;
}

PrintedSheet printed_sheet(Sheet sheet) {
    PrintedSheet out{page_size(sheet), {}};
    for (const Board& b : boards()) {
        if (b.sheet != sheet) {
            continue;
        }
        // A rectangle given by its upper left corner on the board.
        const auto black = [&](double x, double y, double width, double height) {
            const Vec2 corner = b.at + Vec2{x, -y};
            out.black.push_back(
                {Vec2{corner.x, corner.y - height}, Vec2{corner.x + width, corner.y}});
        };
        const double side = static_cast<double>(b.board.getSquareLength());
        const cv::Size squares = b.board.getChessboardSize();
        for (int row = 0; row < squares.height; ++row) {
            for (int column = row % 2; column < squares.width; column += 2) {
                black(column * side, row * side, side, side);
            }
        }
        const std::vector<int>& ids = b.board.getIds();
        for (std::size_t m = 0; m < ids.size(); ++m) {
            cv::Mat bits;
            b.board.getDictionary().generateImageMarker(ids[m], marker_modules, bits, 1);
            const cv::Point3f corner = b.board.getObjPoints()[m][0];
            const double module = marker_share * side / marker_modules;
            for (int row = 0; row < marker_modules; ++row) {
                for (int column = 0; column < marker_modules;) {
                    int end = column;
                    while (end < marker_modules && bits.at<std::uint8_t>(row, end) == 0) {
                        ++end;
                    }
                    if (end > column) {
                        black(static_cast<double>(corner.x) + column * module,
                              static_cast<double>(corner.y) + row * module, (end - column) * module,
                              module);
                    }
                    column = end + 1;
                }
            }
        }
    }
    return out;
}

std::string sheet_pdf(Sheet sheet, i18n::Language language) {
    i18n::Translator tr;
    tr.set_language(language);
    const PrintedSheet printed = printed_sheet(sheet);
    io::PdfDocument document;
    io::PdfPage& page = document.add_page(printed.size.x, printed.size.y);
    page.grey(0.0);
    double foot = printed.size.y;
    for (const auto& [low, high] : printed.black) {
        page.polygon(std::array{low, Vec2{high.x, low.y}, high, Vec2{low.x, high.y}}, true);
        foot = std::min(foot, low.y);
    }
    if (sheet == Sheet::corners) {
        // Where to cut: round each board, leaving white paper beside it.
        page.line_width(0.2);
        page.dash(std::array{2.0, 2.0});
        for (const Board& b : boards()) {
            if (b.sheet == sheet) {
                const Vec2 border{5.0, 5.0};
                const Vec2 low = b.at - Vec2{0.0, b.size().y};
                page.rectangle(low - border, low + b.size() + border);
            }
        }
        page.dash({});
        foot -= 5.0;
    }
    double at = foot - 8.0;
    page.line_width(0.3);
    const Vec2 line{margin, at};
    page.line(line, line + Vec2{check_line_mm, 0.0});
    for (const double x : {0.0, check_line_mm}) {
        page.line(line + Vec2{x, -2.0}, line + Vec2{x, 2.0});
    }
    page.text(line + Vec2{check_line_mm + 3.0, -1.0}, text_size, tr.get("sheet.line"));
    at = paragraph(page, at - 3.0, printed.size.x - 2.0 * margin, text_size, tr.get("sheet.print"));
    paragraph(page, at, printed.size.x - 2.0 * margin, text_size,
              tr.get(sheet == Sheet::corners ? "sheet.use_corners" : "sheet.use"));
    return document.bytes();
}

} // namespace fuail::digitise

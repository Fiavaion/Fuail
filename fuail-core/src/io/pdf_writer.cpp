#include "pdf_writer.hpp"

#include "text_encoding.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <miniz.h>
#include <new>

namespace fuail::io {

namespace {

using pattern::Vec2;

constexpr double points_per_mm = 72.0 / 25.4;
constexpr double largest_page = 14400.0; // points a side, before UserUnit is needed

// Advance widths of Helvetica for the characters 32 to 126, in thousandths of the size (Adobe's
// published font metrics).
constexpr std::array<std::uint16_t, 95> helvetica{
    278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333,  278, 278, 556, 556, 556,
    556, 556, 556, 556, 556, 556, 556, 278, 278, 584, 584, 584, 556, 1015, 667, 667, 722, 722, 667,
    611, 778, 722, 278, 500, 667, 556, 833, 722, 778, 667, 778, 722, 667,  611, 722, 667, 944, 667,
    667, 611, 278, 278, 278, 469, 556, 333, 556, 556, 500, 556, 556, 278,  556, 556, 222, 222, 500,
    222, 833, 556, 556, 556, 556, 333, 500, 278, 556, 500, 722, 500, 500,  500, 334, 260, 334, 584};

// The unaccented letter a Windows-1252 capital or small letter from 0xC0 is drawn from: accents do
// not change Helvetica's widths, except on i, where the dotless letter is wider.
constexpr std::string_view base_letters =
    "AAAAAAACEEEEIIIIDNOOOOO=OUUUUYPbaaaaaaaceeeeffffonooooo=ouuuuypy";

int width_of(unsigned char c) {
    if (c >= 32 && c < 127) {
        return helvetica.at(c - 32U);
    }
    if (c >= 0xC0) {
        return helvetica.at(static_cast<unsigned char>(base_letters[c - 0xC0U]) - 32U);
    }
    return 556;
}

std::string number_text(double v) {
    std::array<char, 40> buffer{};
    const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(),
                                      std::abs(v) < 5e-6 ? 0.0 : v, std::chars_format::fixed, 5);
    std::string out(buffer.data(), result.ptr);
    out.erase(out.find_last_not_of('0') + 1);
    if (out.ends_with('.')) {
        out.pop_back();
    }
    return out;
}

std::string deflated(const std::string& data) {
    mz_ulong size = mz_compressBound(static_cast<mz_ulong>(data.size()));
    std::string out(size, '\0');
    if (mz_compress(reinterpret_cast<unsigned char*>(out.data()), &size,
                    reinterpret_cast<const unsigned char*>(data.data()),
                    static_cast<mz_ulong>(data.size())) != MZ_OK) {
        throw std::bad_alloc(); // the only way it fails with a buffer this large
    }
    out.resize(size);
    return out;
}

} // namespace

double text_width(std::string_view text, double size) {
    double units = 0.0;
    for (const char c : to_windows_1252(text, '?')) {
        units += width_of(static_cast<unsigned char>(c));
    }
    return units * size / 1000.0;
}

std::vector<std::string> wrap_text(std::string_view text, double size, double width) {
    std::vector<std::string> lines;
    while (!text.empty()) {
        const std::size_t space = text.find(' ');
        const std::string_view word = text.substr(0, space);
        text = space == std::string_view::npos ? std::string_view{} : text.substr(space + 1);
        if (word.empty()) {
            continue;
        }
        if (!lines.empty()) {
            std::string longer = lines.back() + ' ' + std::string(word);
            if (text_width(longer, size) <= width) {
                lines.back() = std::move(longer);
                continue;
            }
        }
        lines.emplace_back(word);
    }
    return lines;
}

PdfPage::PdfPage(double width_mm, double height_mm) : width_(width_mm), height_(height_mm) {
}

void PdfPage::number(double v) {
    content_ += number_text(v);
    content_ += ' ';
}

void PdfPage::point(Vec2 p) {
    number(p.x);
    number(p.y);
}

void PdfPage::save_clipped(Vec2 low, Vec2 high, Vec2 offset) {
    content_ += "q ";
    point(low);
    point(high - low);
    content_ += "re W n 1 0 0 1 ";
    point(offset);
    content_ += "cm\n";
}

void PdfPage::restore() {
    content_ += "Q\n";
}

void PdfPage::line_width(double mm) {
    number(mm);
    content_ += "w\n";
}

void PdfPage::dash(std::span<const double> mm) {
    content_ += "[ ";
    for (const double length : mm) {
        number(length);
    }
    content_ += "] 0 d\n";
}

void PdfPage::grey(double level) {
    number(level);
    content_ += "g ";
    number(level);
    content_ += "G\n";
}

void PdfPage::line(Vec2 a, Vec2 b) {
    point(a);
    content_ += "m ";
    point(b);
    content_ += "l S\n";
}

void PdfPage::rectangle(Vec2 low, Vec2 high) {
    point(low);
    point(high - low);
    content_ += "re S\n";
}

void PdfPage::polygon(std::span<const Vec2> points, bool filled) {
    for (std::size_t i = 0; i < points.size(); ++i) {
        point(points[i]);
        content_ += i == 0 ? "m\n" : "l\n";
    }
    content_ += filled ? "h f\n" : "h S\n";
}

void PdfPage::path(std::span<const pattern::Node> nodes, bool closed) {
    if (nodes.empty()) {
        return;
    }
    point(nodes[0].position);
    content_ += "m\n";
    const std::size_t count = closed ? nodes.size() : nodes.size() - 1;
    for (std::size_t i = 0; i < count; ++i) {
        const pattern::Node& from = nodes[i];
        const pattern::Node& to = nodes[(i + 1) % nodes.size()];
        if (from.segment == pattern::SegmentKind::cubic) {
            point(from.handle_out);
            point(from.handle_in);
            point(to.position);
            content_ += "c\n";
        } else {
            point(to.position);
            content_ += "l\n";
        }
    }
    content_ += closed ? "h S\n" : "S\n";
}

void PdfPage::text(Vec2 at, double size, std::string_view text, Align align) {
    const double width = align == Align::left ? 0.0 : text_width(text, size);
    at.x -= align == Align::centre ? 0.5 * width : width;
    content_ += "BT /F ";
    number(size);
    content_ += "Tf ";
    point(at);
    content_ += "Td (";
    for (const char c : to_windows_1252(text, '?')) {
        if (c == '(' || c == ')' || c == '\\') {
            content_ += '\\';
        }
        content_ += static_cast<unsigned char>(c) < 0x20 ? ' ' : c;
    }
    content_ += ") Tj ET\n";
}

PdfPage& PdfDocument::add_page(double width_mm, double height_mm) {
    return pages_.emplace_back(width_mm, height_mm);
}

std::string PdfDocument::bytes() const {
    // Objects: 1 the catalogue, 2 the page tree, 3 the font, then a page and its content each.
    std::vector<std::size_t> offsets;
    std::string out = "%PDF-1.7\n%\xE2\xE3\xCF\xD3\n"; // high bytes mark the file as binary
    const auto object = [&](const std::string& body) {
        offsets.push_back(out.size());
        out += std::to_string(offsets.size()) + " 0 obj\n" + body + "\nendobj\n";
    };
    std::string kids;
    for (std::size_t i = 0; i < pages_.size(); ++i) {
        kids += std::to_string(4 + 2 * i) + " 0 R ";
    }
    object("<< /Type /Catalog /Pages 2 0 R /ViewerPreferences << /PrintScaling /None >> >>");
    object("<< /Type /Pages /Kids [ " + kids + "] /Count " + std::to_string(pages_.size()) + " >>");
    object("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>");
    for (std::size_t i = 0; i < pages_.size(); ++i) {
        const PdfPage& page = pages_[i];
        // A unit is 1/72 inch, or a multiple of it on a sheet longer than 5.08 m.
        const double unit = std::max(
            1.0, std::ceil(std::max(page.width_, page.height_) * points_per_mm / largest_page));
        const double scale = points_per_mm / unit;
        object("<< /Type /Page /Parent 2 0 R /MediaBox [ 0 0 " + number_text(page.width_ * scale) +
               ' ' + number_text(page.height_ * scale) + " ] " +
               (unit > 1.0 ? "/UserUnit " + number_text(unit) + ' ' : "") +
               "/Resources << /Font << /F 3 0 R >> >> /Contents " + std::to_string(5 + 2 * i) +
               " 0 R >>");
        // More digits than a coordinate has: this one factor multiplies all of them.
        std::array<char, 40> factor{};
        const auto end = std::to_chars(factor.data(), factor.data() + factor.size(), scale,
                                       std::chars_format::fixed, 10);
        const std::string s(factor.data(), end.ptr);
        std::string content = s;
        content.append(" 0 0 ").append(s).append(" 0 0 cm 1 J 1 j\n").append(page.content_);
        const std::string data = deflated(content);
        object("<< /Length " + std::to_string(data.size()) + " /Filter /FlateDecode >>\nstream\n" +
               data + "\nendstream");
    }
    const std::size_t table = out.size();
    out += "xref\n0 " + std::to_string(offsets.size() + 1) + "\n0000000000 65535 f \n";
    for (const std::size_t offset : offsets) {
        const std::string digits = std::to_string(offset);
        out += std::string(10 - std::min<std::size_t>(10, digits.size()), '0') + digits +
               " 00000 n \n";
    }
    out += "trailer\n<< /Size " + std::to_string(offsets.size() + 1) +
           " /Root 1 0 R >>\nstartxref\n" + std::to_string(table) + "\n%%EOF\n";
    return out;
}

} // namespace fuail::io

#include "pattern_files.hpp"

#include "project_file.hpp"

#include <fuail/core/construction.hpp>
#include <fuail/core/dxf.hpp>
#include <fuail/core/svg.hpp>
#include <fuail/core/uuid.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace fuail::app::editor {

using pattern::Vec2;

namespace {

std::vector<Vec2> corners_of(const std::vector<pattern::Piece>& pieces) {
    std::vector<Vec2> out;
    for (const pattern::Piece& piece : pieces) {
        for (const pattern::Node& node : piece.outline) {
            out.push_back(node.position);
        }
    }
    return out;
}

double distance(Vec2 a, Vec2 b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

} // namespace

std::optional<PatternDraft> PatternDraft::read(const std::string& path, i18n::Language language,
                                               Message& error) {
    const std::optional<std::string> bytes = read_file(path);
    if (!bytes) {
        error = {"app.file.error.read", {{"path", path}}};
        return std::nullopt;
    }
    PatternDraft draft;
    if (io::is_pdf(path)) {
        draft.pdf_ = io::pdf::read(*bytes, error);
        if (!draft.pdf_) {
            return std::nullopt;
        }
        // Kinds of line that give no piece are not the end: the student can choose others.
        Message none;
        draft.choose(io::pdf::usual_choice(*draft.pdf_), language, none);
        return draft;
    }
    UuidSource ids;
    std::optional<io::PatternImport> read = io::import_pattern(path, *bytes, ids, error, language);
    if (!read) {
        return std::nullopt;
    }
    if (read->pieces.empty()) {
        error = {"app.import.error.empty", {{"path", path}}};
        return std::nullopt;
    }
    draft.take(std::move(*read));
    return draft;
}

bool PatternDraft::choose(io::pdf::Choice choice, i18n::Language language, Message& error) {
    if (!pdf_) {
        return false;
    }
    choice_ = std::move(choice);
    UuidSource ids;
    std::optional<io::PatternImport> read = io::import_pdf(*pdf_, choice_, ids, error, language);
    const bool good = read && !read->pieces.empty();
    take(good ? std::move(*read) : io::PatternImport{.scale_from_file = true});
    return good;
}

void PatternDraft::take(io::PatternImport import) {
    import_ = std::move(import);
    corners_ = corners_of(import_.pieces);
    ends_ = {};
    if (!corners_.empty()) {
        const auto [left, right] = std::ranges::minmax_element(corners_, {}, &Vec2::x);
        ends_ = {static_cast<std::size_t>(left - corners_.begin()),
                 static_cast<std::size_t>(right - corners_.begin())};
    }
}

Vec2 PatternDraft::low() const {
    return {std::ranges::min(corners_, {}, &Vec2::x).x, std::ranges::min(corners_, {}, &Vec2::y).y};
}

Vec2 PatternDraft::high() const {
    return {std::ranges::max(corners_, {}, &Vec2::x).x, std::ranges::max(corners_, {}, &Vec2::y).y};
}

void PatternDraft::pick(std::size_t which, Vec2 at) {
    const auto nearest =
        std::ranges::min_element(corners_, {}, [at](Vec2 c) { return distance(c, at); });
    ends_.at(which) = static_cast<std::size_t>(nearest - corners_.begin());
}

void PatternDraft::step(std::size_t which, bool back) {
    std::size_t& end = ends_.at(which);
    end = (end + (back ? corners_.size() - 1 : 1)) % corners_.size();
}

double PatternDraft::distance_mm() const {
    return distance(end(0), end(1));
}

bool PatternDraft::set_distance(double mm) {
    const std::optional<double> factor = io::scale_factor(end(0), end(1), mm);
    if (!factor) {
        return false;
    }
    io::rescale(import_.pieces, *factor);
    corners_ = corners_of(import_.pieces);
    return true;
}

const char* pattern_extension(PatternFormat format) {
    switch (format) {
    case PatternFormat::pdf:
        return "pdf";
    case PatternFormat::svg:
        return "svg";
    case PatternFormat::dxf:
        return "dxf";
    }
    return "";
}

std::optional<Message> save_pattern(const pattern::Project& project, PatternFormat format,
                                    const io::PatternPdfOptions& pdf, const std::string& path,
                                    std::size_t& pages) {
    pages = 0;
    if (project.pieces.empty()) {
        return Message{"app.export.error.empty", {}};
    }
    switch (format) {
    case PatternFormat::pdf: {
        Message error;
        const std::optional<io::PatternPdf> made = io::export_pattern_pdf(project, pdf, error);
        if (!made) {
            return error;
        }
        pages = made->pages;
        return write_file(path, made->bytes);
    }
    case PatternFormat::svg:
        return write_file(path, io::export_svg(project));
    case PatternFormat::dxf:
        return write_file(path, pattern::export_dxf(project));
    }
    return std::nullopt;
}

} // namespace fuail::app::editor

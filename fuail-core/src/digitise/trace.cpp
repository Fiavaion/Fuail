// The outlines of the paper in a flat picture (ADR 0012).
#include "curve_fit.hpp"

#include <fuail/core/digitise.hpp>
#include <fuail/core/geometry.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <numeric>
#include <opencv2/imgproc.hpp>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace fuail::digitise {

using pattern::Vec2;

namespace {

// Paper is told from the table on a small copy of the picture, about this fine.
constexpr double coarse_mm = 1.5;
constexpr int least_coarse_side = 300;
// Smaller patches than this are not pattern pieces.
constexpr double least_area_mm2 = 2000.0;
// The white paper round a printed board.
constexpr double sheet_border_mm = 8.0;
// The edge is measured at places this far apart, by looking this far to each side.
constexpr double spacing_mm = 1.0;
constexpr double look_mm = 4.0;
constexpr double fit_tolerance_mm = 0.5;
// How many standard deviations hold 95% of cases.
constexpr double ninety_five = 1.96;

double norm(Vec2 v) {
    return std::hypot(v.x, v.y);
}

// --- paper or table ----------------------------------------------------------------------------

// A colour that varies smoothly across the picture: each of the three channels is a quadratic in
// the position, with its own spread.
constexpr int shade_terms = 6;

struct Shade {
    cv::Matx<double, shade_terms, 3> terms;
    cv::Vec3d spread{1.0, 1.0, 1.0};
};

cv::Matx<double, 1, shade_terms> place(int x, int y, const cv::Size& size) {
    const double u = 2.0 * x / size.width - 1.0;
    const double v = 2.0 * y / size.height - 1.0;
    return {1.0, u, v, u * u, u * v, v * v};
}

Shade shade_of(const cv::Mat& lab, const cv::Mat& where) {
    Shade out;
    cv::Matx<double, shade_terms, shade_terms> a =
        cv::Matx<double, shade_terms, shade_terms>::eye();
    a *= 1e-6;
    cv::Matx<double, shade_terms, 3> b = cv::Matx<double, shade_terms, 3>::zeros();
    double count = 0.0;
    for (int y = 0; y < lab.rows; y += 2) {
        for (int x = 0; x < lab.cols; x += 2) {
            if (where.at<std::uint8_t>(y, x) != 0) {
                const auto p = place(x, y, lab.size());
                const cv::Vec3f& c = lab.at<cv::Vec3f>(y, x);
                a += p.t() * p;
                b += p.t() * cv::Matx13d(c[0], c[1], c[2]);
                count += 1.0;
            }
        }
    }
    if (count < shade_terms) {
        return out;
    }
    out.terms = a.solve(b, cv::DECOMP_CHOLESKY);
    cv::Vec3d sum;
    for (int y = 0; y < lab.rows; y += 2) {
        for (int x = 0; x < lab.cols; x += 2) {
            if (where.at<std::uint8_t>(y, x) != 0) {
                const cv::Matx13d fitted = place(x, y, lab.size()) * out.terms;
                const cv::Vec3f& c = lab.at<cv::Vec3f>(y, x);
                for (int k = 0; k < 3; ++k) {
                    // Marks on the paper are no part of its colour.
                    sum[k] += std::min(std::pow(static_cast<double>(c[k]) - fitted(k), 2), 400.0);
                }
            }
        }
    }
    constexpr double least_spread = 2.0;
    for (int k = 0; k < 3; ++k) {
        out.spread[k] = std::max(least_spread, std::sqrt(sum[k] / count));
    }
    return out;
}

// How unlike a shade a colour is.
double unlike(const Shade& s, const cv::Vec3f& c, const cv::Matx<double, 1, shade_terms>& at) {
    const cv::Matx13d fitted = at * s.terms;
    double out = 0.0;
    for (int k = 0; k < 3; ++k) {
        const double d = (static_cast<double>(c[k]) - fitted(k)) / s.spread[k];
        out += d * d + 2.0 * std::log(s.spread[k]);
    }
    return out;
}

// Splits the picture's colours in two: 255 for one kind, 0 for the other, inside `valid`.
cv::Mat two_kinds(const cv::Mat& lab, const cv::Mat& valid) {
    // First along the channel that splits best (Otsu).
    std::array<cv::Mat, 3> channels;
    cv::split(lab, channels.data());
    cv::Mat kind;
    double best = -1.0;
    for (const cv::Mat& channel : channels) {
        std::vector<std::uint8_t> values;
        for (int y = 0; y < lab.rows; ++y) {
            for (int x = 0; x < lab.cols; ++x) {
                if (valid.at<std::uint8_t>(y, x) != 0) {
                    values.push_back(cv::saturate_cast<std::uint8_t>(channel.at<float>(y, x)));
                }
            }
        }
        cv::Mat split;
        const double level = cv::threshold(cv::Mat(values), split, 0, 255, cv::THRESH_OTSU);
        double low = 0.0;
        double high = 0.0;
        double above = 0.0;
        for (const std::uint8_t v : values) {
            const bool up = v > level;
            above += up ? 1.0 : 0.0;
            (up ? high : low) += v;
        }
        const auto n = static_cast<double>(values.size());
        if (above == 0.0 || above == n) {
            continue;
        }
        const double apart = high / above - low / (n - above);
        const double between = above * (n - above) / (n * n) * apart * apart;
        if (between > best) {
            best = between;
            kind = channel > level;
        }
    }
    if (kind.empty()) {
        return cv::Mat::zeros(lab.size(), CV_8U);
    }
    // Then by which of two smooth shades each place is most like.
    constexpr int rounds = 6;
    for (int i = 0; i < rounds; ++i) {
        const Shade one = shade_of(lab, kind & valid);
        const Shade other = shade_of(lab, ~kind & valid);
        for (int y = 0; y < lab.rows; ++y) {
            for (int x = 0; x < lab.cols; ++x) {
                const auto at = place(x, y, lab.size());
                const cv::Vec3f& c = lab.at<cv::Vec3f>(y, x);
                kind.at<std::uint8_t>(y, x) = unlike(one, c, at) < unlike(other, c, at) ? 255 : 0;
            }
        }
        cv::medianBlur(kind, kind, 3);
    }
    return kind;
}

// --- the edge between pixels -------------------------------------------------------------------

using Outline = std::vector<Vec2>;

double area_of(const Outline& p) {
    double twice = 0.0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        twice += cross(p[i], p[(i + 1) % p.size()]);
    }
    return 0.5 * twice;
}

// The closed outline again, by points as near `spacing` apart as go round it evenly.
Outline evenly(const Outline& p, double spacing) {
    double length = 0.0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        length += norm(p[(i + 1) % p.size()] - p[i]);
    }
    const auto count = std::max<std::size_t>(8, static_cast<std::size_t>(length / spacing));
    const double step = length / static_cast<double>(count);
    Outline out;
    double walked = 0.0;
    for (std::size_t i = 0; i < p.size() && out.size() < count; ++i) {
        const Vec2 a = p[i];
        const Vec2 b = p[(i + 1) % p.size()];
        const double side = norm(b - a);
        while (out.size() < count && step * static_cast<double>(out.size()) <= walked + side) {
            const double at = step * static_cast<double>(out.size()) - walked;
            out.push_back(side > 0.0 ? a + (at / side) * (b - a) : a);
        }
        walked += side;
    }
    return out;
}

Outline smoothed(const Outline& p, std::size_t reach) {
    Outline out;
    const std::size_t n = p.size();
    for (std::size_t i = 0; i < n; ++i) {
        Vec2 sum;
        for (std::size_t k = 0; k <= 2 * reach; ++k) {
            sum = sum + p[(i + n + k - reach) % n];
        }
        out.push_back((1.0 / static_cast<double>(2 * reach + 1)) * sum);
    }
    return out;
}

class Sampler {
public:
    Sampler(const cv::Mat& lab, double mm_per_pixel) : lab_(lab), mm_(mm_per_pixel) {}

    // The colour at a place in the picture, mm, y up.
    [[nodiscard]] cv::Vec3d at(Vec2 p) const {
        const double x = std::clamp(p.x / mm_ - 0.5, 0.0, lab_.cols - 1.001);
        const double y = std::clamp(lab_.rows - p.y / mm_ - 0.5, 0.0, lab_.rows - 1.001);
        const int column = static_cast<int>(x);
        const int row = static_cast<int>(y);
        const double u = x - column;
        const double v = y - row;
        const auto pixel = [&](int r, int c) { return cv::Vec3d(lab_.at<cv::Vec3b>(r, c)); };
        return (1.0 - v) * ((1.0 - u) * pixel(row, column) + u * pixel(row, column + 1)) +
               v * ((1.0 - u) * pixel(row + 1, column) + u * pixel(row + 1, column + 1));
    }

private:
    const cv::Mat& lab_;
    double mm_;
};

// Moves each point of the outline, which goes anticlockwise, across it to where the colour is half
// way between the paper's and the table's.
Outline on_the_edge(const Outline& rough, const Sampler& picture, double mm_per_pixel) {
    const std::size_t n = rough.size();
    constexpr std::size_t beside = 4;
    const double step = std::max(0.25, 0.5 * mm_per_pixel);
    const int steps = static_cast<int>(std::ceil(look_mm / step));
    std::vector<double> offsets(n, 0.0);
    Outline outward(n);
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 along = rough[(i + beside) % n] - rough[(i + n - beside) % n];
        const double length = norm(along);
        outward[i] = length > 0.0 ? (1.0 / length) * Vec2{along.y, -along.x} : Vec2{};
        std::vector<cv::Vec3d> line;
        for (int k = -steps; k <= steps; ++k) {
            line.push_back(picture.at(rough[i] + (k * step) * outward[i]));
        }
        const int far = std::max(1, steps / 3);
        cv::Vec3d inside;
        cv::Vec3d outside;
        for (int k = 0; k < far; ++k) {
            inside += line[static_cast<std::size_t>(k)] / far;
            outside += line[line.size() - 1 - static_cast<std::size_t>(k)] / far;
        }
        const cv::Vec3d apart = outside - inside;
        const double strength = apart.dot(apart);
        constexpr double least_strength = 36.0; // six levels
        if (strength < least_strength) {
            continue;
        }
        // Of the crossings, the one nearest the rough edge.
        double nearest = look_mm;
        for (std::size_t k = 0; k + 1 < line.size(); ++k) {
            const double a = (line[k] - inside).dot(apart) / strength - 0.5;
            const double b = (line[k + 1] - inside).dot(apart) / strength - 0.5;
            if (a < 0.0 && b >= 0.0) {
                const double at = (static_cast<double>(k) - steps + a / (a - b)) * step;
                if (std::abs(at) < std::abs(nearest)) {
                    nearest = at;
                }
            }
        }
        offsets[i] = std::abs(nearest) < look_mm ? nearest : 0.0;
    }
    // A mark crossing the edge moves a few points; their neighbours outvote them.
    Outline out;
    constexpr std::size_t half = 3;
    for (std::size_t i = 0; i < n; ++i) {
        std::array<double, 2 * half + 1> near{};
        for (std::size_t k = 0; k < near.size(); ++k) {
            near[k] = offsets[(i + n + k - half) % n];
        }
        std::ranges::nth_element(near, near.begin() + half);
        out.push_back(rough[i] + near[half] * outward[i]);
    }
    return out;
}

// --- how sure ----------------------------------------------------------------------------------

// How far lengths across the outline may be out, given the cameras that fit nearly as well. Moving
// or turning the whole piece changes no length, so that part is taken out.
double likely_error(const FlatPicture& picture, const Outline& outline) {
    if (!picture.camera) {
        return 0.0;
    }
    Outline points;
    std::vector<Vec2> pixels;
    const std::size_t every = std::max<std::size_t>(1, outline.size() / 64);
    for (std::size_t i = 0; i < outline.size(); i += every) {
        if (const std::optional<Vec2> pixel = picture.camera->project(outline[i])) {
            points.push_back(outline[i]);
            pixels.push_back(*pixel);
        }
    }
    if (points.empty()) {
        return 0.0;
    }
    const double share = 1.0 / static_cast<double>(points.size());
    const Vec2 middle = share * std::accumulate(points.begin(), points.end(), Vec2{});
    std::vector<double> variance(points.size(), 0.0);
    for (const Camera& other : picture.also_likely) {
        std::vector<Vec2> moved;
        for (std::size_t i = 0; i < points.size(); ++i) {
            const std::optional<Vec2> p = other.table_point(pixels[i]);
            constexpr double lost = 1e3;
            moved.push_back(p ? *p - points[i] : Vec2{lost, lost});
        }
        const Vec2 shift = share * std::accumulate(moved.begin(), moved.end(), Vec2{});
        double turn = 0.0;
        double arm = 0.0;
        for (std::size_t i = 0; i < points.size(); ++i) {
            const Vec2 r = points[i] - middle;
            turn += cross(r, moved[i] - shift);
            arm += dot(r, r);
        }
        turn /= arm;
        for (std::size_t i = 0; i < points.size(); ++i) {
            const Vec2 r = points[i] - middle;
            const Vec2 rest = moved[i] - shift - turn * Vec2{-r.y, r.x};
            variance[i] += dot(rest, rest);
        }
    }
    return ninety_five / likely_step * std::sqrt(std::ranges::max(variance));
}

std::vector<TracedPaper> trace(const FlatPicture& picture, UuidSource& ids) {
    const Image& image = picture.image;
    const cv::Mat rgba(static_cast<int>(image.height), static_cast<int>(image.width), CV_8UC4,
                       const_cast<std::uint8_t*>(image.rgba.data())); // only read
    cv::Mat rgb;
    cv::cvtColor(rgba, rgb, cv::COLOR_RGBA2RGB);
    cv::Mat lab;
    cv::cvtColor(rgb, lab, cv::COLOR_RGB2Lab);

    // The small copy.
    const double shrink = std::min(
        1.0, std::max(picture.mm_per_pixel / coarse_mm,
                      static_cast<double>(least_coarse_side) / std::min(rgba.cols, rgba.rows)));
    const cv::Size small(std::max(1, cvRound(rgba.cols * shrink)),
                         std::max(1, cvRound(rgba.rows * shrink)));
    const double coarse = picture.mm_per_pixel * rgba.cols / small.width;
    cv::Mat coarse_lab;
    cv::resize(lab, coarse_lab, small, 0.0, 0.0, cv::INTER_AREA);
    coarse_lab.convertTo(coarse_lab, CV_32FC3);
    cv::Mat alpha;
    cv::extractChannel(rgba, alpha, 3);
    cv::Mat valid;
    cv::resize(alpha, valid, small, 0.0, 0.0, cv::INTER_AREA);
    valid = valid > 250;
    const cv::Mat inside_photo = valid.clone();

    // The printed sheets are neither pattern nor table.
    cv::Mat sheets = cv::Mat::zeros(small, CV_8U);
    const auto to_pixel = [&](Vec2 p) {
        return cv::Point(cvRound(p.x / coarse), cvRound(small.height - p.y / coarse));
    };
    for (const std::array<Vec2, 4>& board : picture.boards) {
        std::array<cv::Point, 4> corners;
        std::ranges::transform(board, corners.begin(), to_pixel);
        cv::fillConvexPoly(sheets, corners.data(), 4, 255);
    }
    const int border = 2 * static_cast<int>(std::ceil(sheet_border_mm / coarse)) + 1;
    cv::Mat round_sheets;
    cv::dilate(sheets, round_sheets, cv::Mat::ones(border, border, CV_8U));
    valid &= ~round_sheets;

    const cv::Mat kind = two_kinds(coarse_lab, valid);
    std::vector<Outline> found;
    for (const bool first : {true, false}) {
        cv::Mat patches = first ? kind.clone() : cv::Mat(~kind);
        patches &= inside_photo;
        patches |= sheets; // so that a printed sheet stays one patch with its white border
        cv::morphologyEx(patches, patches, cv::MORPH_OPEN, cv::Mat::ones(3, 3, CV_8U));
        cv::Mat labels;
        cv::Mat stats;
        cv::Mat middles;
        const int count =
            cv::connectedComponentsWithStats(patches, labels, stats, middles, 4, CV_32S);
        std::vector<bool> whole(static_cast<std::size_t>(count), true);
        cv::Mat beyond;
        cv::dilate(~inside_photo, beyond, cv::Mat::ones(5, 5, CV_8U));
        for (int y = 0; y < labels.rows; ++y) {
            for (int x = 0; x < labels.cols; ++x) {
                constexpr int rim = 2;
                if (y < rim || x < rim || y >= labels.rows - rim || x >= labels.cols - rim ||
                    beyond.at<std::uint8_t>(y, x) != 0 || sheets.at<std::uint8_t>(y, x) != 0) {
                    whole[static_cast<std::size_t>(labels.at<int>(y, x))] = false;
                }
            }
        }
        for (int label = 1; label < count; ++label) {
            const cv::Rect box(
                stats.at<int>(label, cv::CC_STAT_LEFT), stats.at<int>(label, cv::CC_STAT_TOP),
                stats.at<int>(label, cv::CC_STAT_WIDTH), stats.at<int>(label, cv::CC_STAT_HEIGHT));
            if (!whole[static_cast<std::size_t>(label)] ||
                box.area() * coarse * coarse < least_area_mm2) {
                continue;
            }
            std::vector<std::vector<cv::Point>> contours;
            cv::findContours(labels(box) == label, contours, cv::RETR_EXTERNAL,
                             cv::CHAIN_APPROX_NONE, box.tl());
            for (const std::vector<cv::Point>& contour : contours) {
                Outline outline;
                for (const cv::Point& p : contour) {
                    outline.push_back({(p.x + 0.5) * coarse, (small.height - p.y - 0.5) * coarse});
                }
                const double area = area_of(outline);
                if (std::abs(area) < least_area_mm2) {
                    continue;
                }
                if (area < 0.0) {
                    std::ranges::reverse(outline);
                }
                found.push_back(std::move(outline));
            }
        }
    }
    std::ranges::sort(found, std::ranges::greater{}, area_of);

    const Sampler sampler(lab, picture.mm_per_pixel);
    std::vector<TracedPaper> out;
    std::vector<Outline> kept;
    for (const Outline& rough : found) {
        // A patch inside a piece is a mark or a hole in it.
        const auto contains = [&](const Outline& whole) {
            std::vector<cv::Point2f> polygon;
            for (const Vec2 p : whole) {
                polygon.emplace_back(static_cast<float>(p.x), static_cast<float>(p.y));
            }
            return cv::pointPolygonTest(polygon,
                                        cv::Point2f(static_cast<float>(rough.front().x),
                                                    static_cast<float>(rough.front().y)),
                                        false) > 0.0;
        };
        if (std::ranges::any_of(kept, contains)) {
            continue;
        }
        kept.push_back(rough);
        // The steps of the small copy's pixels are smoothed away first. Twice, since the first look
        // is across a rough direction.
        Outline edge = evenly(smoothed(evenly(rough, spacing_mm), 2), spacing_mm);
        for (int i = 0; i < 2; ++i) {
            edge = evenly(on_the_edge(edge, sampler, picture.mm_per_pixel), spacing_mm);
        }
        TracedPaper traced;
        traced.error_mm = std::max(picture.residual_mm, likely_error(picture, edge));
        traced.outline = fit_outline(edge, spacing_mm, fit_tolerance_mm, ids);
        if (traced.outline.size() < 2 || !(pattern::signed_area(traced.outline) > 0.0)) {
            continue;
        }
        out.push_back(std::move(traced));
    }
    return out;
}

} // namespace

std::vector<TracedPaper> trace_paper(const FlatPicture& picture, UuidSource& ids, Message& error) {
    error = {};
    const Image& image = picture.image;
    if (image.width < 2 || image.height < 2 || !(picture.mm_per_pixel > 0.0) ||
        image.rgba.size() != std::size_t{4} * image.width * image.height) {
        error = {"digitise.error.failed", {}};
        return {};
    }
    try {
        std::vector<TracedPaper> out = trace(picture, ids);
        if (out.empty()) {
            error = {"digitise.error.no_paper", {}};
        }
        return out;
    } catch (const cv::Exception&) {
        error = {"digitise.error.failed", {}};
        return {};
    }
}

PaperPieces paper_pieces(const FlatPicture& picture, UuidSource& ids, Message& error,
                         i18n::Language names, std::size_t first) {
    i18n::Translator translator;
    translator.set_language(names);
    const auto shown = [](double mm) { return std::format("{:.1f}", mm); };
    PaperPieces out;
    if (picture.residual_mm > warn_error_mm) {
        out.warnings.push_back({"digitise.warning.bent", {{"error", shown(picture.residual_mm)}}});
    }
    for (TracedPaper& traced : trace_paper(picture, ids, error)) {
        pattern::Piece piece;
        piece.id = ids.next();
        piece.name = translator.format("digitise.piece_name",
                                       {{"number", std::to_string(first + out.pieces.size())}});
        piece.outline = std::move(traced.outline);
        out.error_mm.push_back(traced.error_mm);
        if (traced.error_mm > warn_error_mm && picture.residual_mm <= warn_error_mm) {
            out.warnings.push_back({"digitise.warning.far",
                                    {{"name", piece.name}, {"error", shown(traced.error_mm)}}});
        }
        out.pieces.push_back(std::move(piece));
    }
    return out;
}

} // namespace fuail::digitise

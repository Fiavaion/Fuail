// From a photo to the table seen from straight above (ADR 0012).
#include "boards.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>
#include <optional>
#include <span>
#include <utility>

namespace fuail::digitise {

using pattern::Vec2;

namespace {

// A board with fewer corners found than this says too little to place it.
constexpr std::size_t min_corners = 6;
// Corners in all, below which the camera cannot be told from its prior.
constexpr std::size_t min_total_corners = 9;
// The error of a corner's place in the photo, at the very least, pixels.
constexpr double least_noise = 0.1;
// The flat picture is no larger than this a side.
constexpr double max_side = 4096.0;
// It leaves out parts of the table seen this many times coarser than the boards.
constexpr double coarsest = 3.0;

// What phone cameras are like: the usual value of each unknown, and how far from it they stray.
constexpr double usual_focal = 0.8; // of the photo's longer side
constexpr double focal_spread = 0.35;
constexpr double k1_spread = 0.15;
constexpr double k2_spread = 0.1;

double distance(Vec2 a, Vec2 b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

// A board's corners found in the photo.
struct Seen {
    const Board* board = nullptr;
    std::vector<Vec2> on_board; // mm, y up, from the board's upper left corner
    std::vector<Vec2> pixels;
};

std::vector<Seen> find_boards(const cv::Mat& grey) {
    // Every board uses the same dictionary, so the markers are found once.
    cv::aruco::DetectorParameters parameters;
    parameters.cornerRefinementMethod = cv::aruco::CORNER_REFINE_SUBPIX;
    parameters.minMarkerPerimeterRate = 0.008;
    const cv::aruco::ArucoDetector detector(boards().front().board.getDictionary(), parameters);
    std::vector<std::vector<cv::Point2f>> markers;
    std::vector<int> ids;
    detector.detectMarkers(grey, markers, ids);
    std::vector<Seen> out;
    for (const Board& b : boards()) {
        std::vector<std::vector<cv::Point2f>> own;
        std::vector<int> own_ids;
        for (std::size_t i = 0; i < ids.size(); ++i) {
            if (std::ranges::find(b.board.getIds(), ids[i]) != b.board.getIds().end()) {
                own.push_back(markers[i]);
                own_ids.push_back(ids[i]);
            }
        }
        if (own.empty()) {
            continue;
        }
        const cv::aruco::CharucoDetector charuco(b.board);
        std::vector<cv::Point2f> corners;
        std::vector<int> corner_ids;
        charuco.detectBoard(grey, corners, corner_ids, own, own_ids);
        if (corners.size() < min_corners) {
            continue;
        }
        Seen seen{&b, {}, {}};
        const std::vector<cv::Point3f> places = b.board.getChessboardCorners();
        for (std::size_t i = 0; i < corners.size(); ++i) {
            const cv::Point3f& p = places[static_cast<std::size_t>(corner_ids[i])];
            seen.on_board.push_back({static_cast<double>(p.x), -static_cast<double>(p.y)});
            seen.pixels.push_back(
                {static_cast<double>(corners[i].x), static_cast<double>(corners[i].y)});
        }
        out.push_back(std::move(seen));
    }
    std::ranges::sort(out, std::ranges::greater{}, [](const Seen& s) { return s.pixels.size(); });
    return out;
}

// --- the fit -----------------------------------------------------------------------------------

// The unknowns: log focal, k1, k2, the table's rotation vector and translation, then for each board
// after the first its place and turn on the table. The first board is the table's frame.
constexpr std::size_t camera_unknowns = 9;
using Unknowns = std::vector<double>;

struct Placing { // a board on the table
    double x = 0.0;
    double y = 0.0;
    double turn = 0.0;

    [[nodiscard]] Vec2 to_table(Vec2 p) const {
        const double c = std::cos(turn);
        const double s = std::sin(turn);
        return {x + c * p.x - s * p.y, y + s * p.x + c * p.y};
    }
};

Camera camera_of(const Unknowns& u, double width, double height) {
    Camera camera;
    camera.width = width;
    camera.height = height;
    camera.focal = std::exp(u[0]);
    camera.k1 = u[1];
    camera.k2 = u[2];
    const cv::Matx31d vector(u[3], u[4], u[5]);
    cv::Matx33d rotation;
    cv::Rodrigues(vector, rotation);
    std::ranges::copy(rotation.val, camera.rotation.begin());
    camera.translation = {u[6], u[7], u[8]};
    return camera;
}

Placing placing_of(const Unknowns& u, std::size_t board) {
    if (board == 0) {
        return {};
    }
    const std::size_t at = camera_unknowns + 3 * (board - 1);
    return {u[at], u[at + 1], u[at + 2]};
}

// How far each corner lands from where it was seen, in pixels, then how far the camera is from the
// usual one, as if `noise` pixels were one spread.
std::vector<double> misfits(const Unknowns& u, const std::vector<Seen>& seen, double width,
                            double height, double noise) {
    const Camera camera = camera_of(u, width, height);
    std::vector<double> out;
    for (std::size_t b = 0; b < seen.size(); ++b) {
        const Placing placing = placing_of(u, b);
        for (std::size_t i = 0; i < seen[b].pixels.size(); ++i) {
            const std::optional<Vec2> p = camera.project(placing.to_table(seen[b].on_board[i]));
            constexpr double behind = 1e4;
            out.push_back(p ? p->x - seen[b].pixels[i].x : behind);
            out.push_back(p ? p->y - seen[b].pixels[i].y : behind);
        }
    }
    out.push_back(noise * (u[0] - std::log(usual_focal * std::max(width, height))) / focal_spread);
    out.push_back(noise * u[1] / k1_spread);
    out.push_back(noise * u[2] / k2_spread);
    return out;
}

double squares(const std::vector<double>& v) {
    return std::inner_product(v.begin(), v.end(), v.begin(), 0.0);
}

struct Fit {
    Unknowns unknowns;
    double cost = std::numeric_limits<double>::infinity();
    cv::Mat normal; // J^T J
};

// Levenberg-Marquardt with differences for derivatives: a few hundred equations, under thirty
// unknowns.
Fit fit(Unknowns start, const std::vector<Seen>& seen, double width, double height, double noise) {
    const auto evaluate = [&](const Unknowns& u) { return misfits(u, seen, width, height, noise); };
    const auto n = static_cast<int>(start.size());
    Fit best{std::move(start), 0.0, {}};
    std::vector<double> current = evaluate(best.unknowns);
    best.cost = squares(current);
    double damping = 1e-3;
    constexpr int most_steps = 100;
    for (int step = 0; step < most_steps; ++step) {
        cv::Mat slope(static_cast<int>(current.size()), n, CV_64F);
        for (int k = 0; k < n; ++k) {
            const auto at = static_cast<std::size_t>(k);
            const double h = 1e-6 * std::max(1.0, std::abs(best.unknowns[at]));
            Unknowns moved = best.unknowns;
            moved[at] += h;
            const std::vector<double> up = evaluate(moved);
            moved[at] -= 2.0 * h;
            const std::vector<double> down = evaluate(moved);
            for (int i = 0; i < slope.rows; ++i) {
                const auto row = static_cast<std::size_t>(i);
                slope.at<double>(i, k) = (up[row] - down[row]) / (2.0 * h);
            }
        }
        best.normal = slope.t() * slope;
        const cv::Mat right = slope.t() * cv::Mat(current);
        bool better = false;
        double gain = 0.0;
        while (!better && damping < 1e12) {
            cv::Mat damped = best.normal.clone();
            for (int k = 0; k < n; ++k) {
                damped.at<double>(k, k) *= 1.0 + damping;
            }
            cv::Mat change;
            if (cv::solve(damped, right, change, cv::DECOMP_CHOLESKY)) {
                Unknowns moved = best.unknowns;
                for (int k = 0; k < n; ++k) {
                    moved[static_cast<std::size_t>(k)] -= change.at<double>(k);
                }
                std::vector<double> next = evaluate(moved);
                const double cost = squares(next);
                if (std::isfinite(cost) && cost < best.cost) {
                    gain = best.cost - cost;
                    best.cost = cost;
                    best.unknowns = std::move(moved);
                    current = std::move(next);
                    damping = std::max(damping * 0.1, 1e-12);
                    better = true;
                    continue;
                }
            }
            damping *= 10.0;
        }
        if (!better || gain < 1e-10 * best.cost) {
            break;
        }
    }
    return best;
}

// The place and turn that best lay `from` on `to`.
Placing lay(const std::vector<Vec2>& from, const std::vector<Vec2>& to) {
    Vec2 a;
    Vec2 b;
    for (std::size_t i = 0; i < from.size(); ++i) {
        a = a + from[i];
        b = b + to[i];
    }
    const double share = 1.0 / static_cast<double>(from.size());
    a = share * a;
    b = share * b;
    double along = 0.0;
    double across = 0.0;
    for (std::size_t i = 0; i < from.size(); ++i) {
        along += dot(from[i] - a, to[i] - b);
        across += cross(from[i] - a, to[i] - b);
    }
    Placing p{0.0, 0.0, std::atan2(across, along)};
    const Vec2 turned = p.to_table(a);
    p.x = b.x - turned.x;
    p.y = b.y - turned.y;
    return p;
}

// A start for the fit, with a guessed focal length and no distortion.
std::optional<Unknowns> guess(const std::vector<Seen>& seen, double focal, double width,
                              double height) {
    const Seen& first = seen.front();
    std::vector<cv::Point3d> table;
    std::vector<cv::Point2d> pixels;
    for (std::size_t i = 0; i < first.pixels.size(); ++i) {
        table.emplace_back(first.on_board[i].x, first.on_board[i].y, 0.0);
        pixels.emplace_back(first.pixels[i].x, first.pixels[i].y);
    }
    const cv::Matx33d lens(focal, 0, 0.5 * (width - 1), 0, focal, 0.5 * (height - 1), 0, 0, 1);
    cv::Mat turn;
    cv::Mat shift;
    if (!cv::solvePnP(table, pixels, lens, cv::noArray(), turn, shift, false, cv::SOLVEPNP_IPPE)) {
        return std::nullopt;
    }
    Unknowns u{std::log(focal), 0.0, 0.0};
    for (int k = 0; k < 3; ++k) {
        u.push_back(turn.at<double>(k));
    }
    for (int k = 0; k < 3; ++k) {
        u.push_back(shift.at<double>(k));
    }
    const Camera camera = camera_of(u, width, height);
    for (std::size_t b = 1; b < seen.size(); ++b) {
        std::vector<Vec2> from;
        std::vector<Vec2> to;
        for (std::size_t i = 0; i < seen[b].pixels.size(); ++i) {
            if (const std::optional<Vec2> p = camera.table_point(seen[b].pixels[i])) {
                from.push_back(seen[b].on_board[i]);
                to.push_back(*p);
            }
        }
        if (from.empty()) {
            return std::nullopt;
        }
        const Placing p = lay(from, to);
        u.insert(u.end(), {p.x, p.y, p.turn});
    }
    return u;
}

// Moves the table's frame: table points become turn * p + shift.
Camera reframed(const Camera& camera, double turn, Vec2 shift) {
    // The old point is R^T (new - shift), so the camera's rotation takes R^T first.
    const double c = std::cos(turn);
    const double s = std::sin(turn);
    Camera out = camera;
    for (std::size_t row = 0; row < 3; ++row) {
        const double x = camera.rotation[3 * row];
        const double y = camera.rotation[3 * row + 1];
        out.rotation[3 * row] = c * x - s * y;
        out.rotation[3 * row + 1] = s * x + c * y;
        out.translation[row] -=
            out.rotation[3 * row] * shift.x + out.rotation[3 * row + 1] * shift.y;
    }
    return out;
}

// --- the flat picture --------------------------------------------------------------------------

// The size of a pixel on the table, mm; infinite above the horizon.
double pixel_size(const Camera& camera, Vec2 pixel) {
    const std::optional<Vec2> at = camera.table_point(pixel);
    const std::optional<Vec2> right = camera.table_point(pixel + Vec2{1.0, 0.0});
    const std::optional<Vec2> below = camera.table_point(pixel + Vec2{0.0, 1.0});
    if (!at || !right || !below) {
        return std::numeric_limits<double>::infinity();
    }
    return std::max(distance(*at, *right), distance(*at, *below));
}

struct Region {
    Vec2 low;
    Vec2 high;
};

// The part of the table worth keeping: everything seen well enough.
Region seen_region(const Camera& camera, double board_pixel) {
    Region r{{std::numeric_limits<double>::max(), std::numeric_limits<double>::max()},
             {std::numeric_limits<double>::lowest(), std::numeric_limits<double>::lowest()}};
    constexpr int steps = 48;
    for (int i = 0; i <= steps; ++i) {
        for (int k = 0; k <= steps; ++k) {
            const Vec2 pixel{(camera.width - 1.0) * i / steps, (camera.height - 1.0) * k / steps};
            if (pixel_size(camera, pixel) > coarsest * board_pixel) {
                continue;
            }
            const Vec2 p = camera.table_point(pixel).value_or(Vec2{});
            r.low = {std::min(r.low.x, p.x), std::min(r.low.y, p.y)};
            r.high = {std::max(r.high.x, p.x), std::max(r.high.y, p.y)};
        }
    }
    return r;
}

Image flat_image(const cv::Mat& photo, const Camera& camera, Vec2 size, double mm_per_pixel) {
    const int width = std::max(1, static_cast<int>(size.x / mm_per_pixel));
    const int height = std::max(1, static_cast<int>(size.y / mm_per_pixel));
    cv::Mat x(height, width, CV_32F);
    cv::Mat y(height, width, CV_32F);
    for (int row = 0; row < height; ++row) {
        for (int column = 0; column < width; ++column) {
            const std::optional<Vec2> p = camera.project(
                {(column + 0.5) * mm_per_pixel, size.y - (row + 0.5) * mm_per_pixel});
            x.at<float>(row, column) = p ? static_cast<float>(p->x) : -10.0F;
            y.at<float>(row, column) = p ? static_cast<float>(p->y) : -10.0F;
        }
    }
    Image out{static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), {}};
    out.rgba.resize(std::size_t{4} * out.width * out.height);
    cv::Mat flat(height, width, CV_8UC4, out.rgba.data());
    cv::remap(photo, flat, x, y, cv::INTER_LINEAR, cv::BORDER_CONSTANT, cv::Scalar(0, 0, 0, 0));
    return out;
}

FlatPicture flatten(const Image& photo, double measured_line_mm, Message& error) {
    // The boards came out of the printer this much larger or smaller.
    const double printed = measured_line_mm / check_line_mm;
    const cv::Mat rgba(static_cast<int>(photo.height), static_cast<int>(photo.width), CV_8UC4,
                       const_cast<std::uint8_t*>(photo.rgba.data())); // only read
    cv::Mat grey;
    cv::cvtColor(rgba, grey, cv::COLOR_RGBA2GRAY);
    std::vector<Seen> seen = find_boards(grey);
    FlatPicture out;
    for (Seen& s : seen) {
        out.corners += s.pixels.size();
        for (Vec2& p : s.on_board) {
            p = printed * p;
        }
    }
    if (out.corners < min_total_corners) {
        error = {"digitise.error.no_sheet", {}};
        return out;
    }
    const auto width = static_cast<double>(photo.width);
    const auto height = static_cast<double>(photo.height);

    Fit best;
    for (const double focal : {0.6, 0.8, 1.1, 1.8}) {
        if (const std::optional<Unknowns> start =
                guess(seen, focal * std::max(width, height), width, height)) {
            Fit tried = fit(*start, seen, width, height, 1.0);
            if (tried.cost < best.cost) {
                best = std::move(tried);
            }
        }
    }
    if (best.unknowns.empty()) {
        error = {"digitise.error.no_sheet", {}};
        return out;
    }
    // Again, with the weight of the usual camera set by the error the corners really have.
    const auto noise_of = [&](const Unknowns& u) {
        const std::vector<double> off = misfits(u, seen, width, height, 0.0);
        const double free =
            std::max(1.0, static_cast<double>(off.size() - 3) - static_cast<double>(u.size()));
        return std::max(least_noise, std::sqrt(squares(off) / free));
    };
    best = fit(best.unknowns, seen, width, height, noise_of(best.unknowns));
    const double noise = noise_of(best.unknowns);
    Camera camera = camera_of(best.unknowns, width, height);

    // Cameras a little way off, in proportion to the standard deviation. The covariance of the
    // camera's unknowns, whatever the boards' places, is their block of the inverse.
    cv::Mat covariance = noise * noise * best.normal.inv(cv::DECOMP_SVD);
    covariance = covariance(cv::Rect(0, 0, camera_unknowns, camera_unknowns)).clone();
    cv::Mat spread;
    cv::Mat directions;
    cv::eigen(0.5 * (covariance + covariance.t()), spread, directions);
    std::vector<Camera> likely;
    for (int d = 0; d < static_cast<int>(camera_unknowns); ++d) {
        Unknowns moved = best.unknowns;
        const double by = likely_step * std::sqrt(std::max(0.0, spread.at<double>(d)));
        for (int k = 0; k < static_cast<int>(camera_unknowns); ++k) {
            moved[static_cast<std::size_t>(k)] += by * directions.at<double>(d, k);
        }
        likely.push_back(camera_of(moved, width, height));
    }

    // The residual on the table, and how large a pixel is there.
    double off = 0.0;
    std::vector<double> sizes;
    for (std::size_t b = 0; b < seen.size(); ++b) {
        const Placing placing = placing_of(best.unknowns, b);
        for (std::size_t i = 0; i < seen[b].pixels.size(); ++i) {
            sizes.push_back(pixel_size(camera, seen[b].pixels[i]));
            const std::optional<Vec2> p = camera.table_point(seen[b].pixels[i]);
            const double d = p ? distance(*p, placing.to_table(seen[b].on_board[i])) : 1e3;
            off += d * d;
        }
    }
    out.residual_mm = std::sqrt(off / static_cast<double>(sizes.size()));
    std::ranges::nth_element(sizes, sizes.begin() + static_cast<std::ptrdiff_t>(sizes.size() / 2));
    const double board_pixel = sizes[sizes.size() / 2];

    // The picture stands as the photo did: up the photo, at its middle, is up the table.
    const Vec2 middle{0.5 * (width - 1.0), 0.5 * (height - 1.0)};
    const std::optional<Vec2> here = camera.table_point(middle);
    const std::optional<Vec2> above = camera.table_point(middle - Vec2{0.0, 1.0});
    const Vec2 up = here && above ? *above - *here : Vec2{0.0, 1.0};
    const double turn = 0.5 * std::numbers::pi - std::atan2(up.y, up.x);
    const Region region = seen_region(reframed(camera, turn, {}), board_pixel);
    const Vec2 shift = Vec2{} - region.low;
    const Vec2 size = region.high - region.low;
    if (!(size.x > 0.0) || !(size.y > 0.0)) {
        error = {"digitise.error.failed", {}};
        return out;
    }
    camera = reframed(camera, turn, shift);
    for (Camera& c : likely) {
        c = reframed(c, turn, shift);
    }
    out.mm_per_pixel = std::max(board_pixel, std::max(size.x, size.y) / max_side);
    out.image = flat_image(rgba, camera, size, out.mm_per_pixel);
    // The picture is a whole number of pixels high, which moves its lower edge a little.
    const Vec2 trim{0.0, out.image.height * out.mm_per_pixel - size.y};
    camera = reframed(camera, 0.0, trim);
    for (Camera& c : likely) {
        c = reframed(c, 0.0, trim);
    }
    const Placing frame{shift.x + trim.x, shift.y + trim.y, turn};
    for (std::size_t b = 0; b < seen.size(); ++b) {
        const Placing placing = placing_of(best.unknowns, b);
        const Vec2 board = printed * seen[b].board->size();
        std::array<Vec2, 4> corners{Vec2{0.0, 0.0}, Vec2{0.0, -board.y}, Vec2{board.x, -board.y},
                                    Vec2{board.x, 0.0}};
        for (Vec2& p : corners) {
            p = frame.to_table(placing.to_table(p));
        }
        out.boards.push_back(corners);
    }
    out.camera = camera;
    out.also_likely = std::move(likely);
    return out;
}

} // namespace

std::optional<Vec2> Camera::project(Vec2 table) const {
    const auto axis = [&](std::size_t row) {
        return rotation[3 * row] * table.x + rotation[3 * row + 1] * table.y + translation[row];
    };
    const double depth = axis(2);
    if (!(depth > 1e-6)) {
        return std::nullopt;
    }
    const Vec2 p{axis(0) / depth, axis(1) / depth};
    const double r2 = dot(p, p);
    // Past the turning point of the distortion, points far outside the view would fold back in.
    if (1.0 + 3.0 * k1 * r2 + 5.0 * k2 * r2 * r2 <= 0.0) {
        return std::nullopt;
    }
    const double stretch = focal * (1.0 + k1 * r2 + k2 * r2 * r2);
    return Vec2{0.5 * (width - 1.0), 0.5 * (height - 1.0)} + stretch * p;
}

std::optional<Vec2> Camera::table_point(Vec2 pixel) const {
    const Vec2 seen = (1.0 / focal) * (pixel - Vec2{0.5 * (width - 1.0), 0.5 * (height - 1.0)});
    // Undo the distortion: solve r (1 + k1 r^2 + k2 r^4) = |seen| by Newton's method.
    const double target = std::hypot(seen.x, seen.y);
    double r = target;
    for (int i = 0; i < 20; ++i) {
        const double r2 = r * r;
        const double slope = 1.0 + 3.0 * k1 * r2 + 5.0 * k2 * r2 * r2;
        if (slope <= 1e-3) {
            return std::nullopt;
        }
        r -= (r * (1.0 + k1 * r2 + k2 * r2 * r2) - target) / slope;
    }
    const Vec2 p = target > 0.0 ? (r / target) * seen : seen;
    // depth * (p, 1) = R (x, y, 0) + t: two equations in x and y once the depth is taken out.
    const auto row = [&](double along, std::size_t k) {
        return std::array{rotation[3 * k] - along * rotation[6],
                          rotation[3 * k + 1] - along * rotation[7],
                          along * translation[2] - translation[k]};
    };
    const auto [a, b, e] = row(p.x, 0);
    const auto [c, d, f] = row(p.y, 1);
    const double determinant = a * d - b * c;
    if (std::abs(determinant) < 1e-12) {
        return std::nullopt;
    }
    const Vec2 table{(e * d - b * f) / determinant, (a * f - e * c) / determinant};
    const double depth = rotation[6] * table.x + rotation[7] * table.y + translation[2];
    return depth > 0.0 ? std::optional(table) : std::nullopt;
}

std::optional<FlatPicture> flatten_photo(const Image& photo, double measured_line_mm,
                                         Message& error) {
    error = {};
    if (photo.width == 0 || photo.height == 0 ||
        photo.rgba.size() != std::size_t{4} * photo.width * photo.height ||
        !(measured_line_mm > 0.0)) {
        error = {"digitise.error.failed", {}};
        return std::nullopt;
    }
    try {
        FlatPicture out = flatten(photo, measured_line_mm, error);
        return error.key.empty() ? std::optional(std::move(out)) : std::nullopt;
    } catch (const cv::Exception&) {
        error = {"digitise.error.failed", {}};
        return std::nullopt;
    }
}

FlatPicture flat_scan(Image scan, double mm_per_pixel) {
    FlatPicture out;
    out.image = std::move(scan);
    out.mm_per_pixel = mm_per_pixel;
    return out;
}

} // namespace fuail::digitise

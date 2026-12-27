// The draped swatch in a photo (ADR 0013).
#include "outline.hpp"

#include <fuail/core/geometry.hpp>
#include <fuail/core/swatch.hpp>
#include <fuail/core/uuid.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <numbers>
#include <utility>

namespace fuail::assist {

using pattern::Vec2;

namespace {

constexpr double swatch_radius_mm = sim::drape_swatch_mm / 2.0;
constexpr double clear_mm = 10.0;       // of the table, for the lowest cloth
constexpr double mark_tolerance = 0.06; // of its length

// The camera's place on the table's axes, z up.
Place eye_of(const digitise::Camera& camera) {
    Place out{};
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t row = 0; row < 3; ++row) {
            out[i] -= camera.rotation[3 * row + i] * camera.translation[row];
        }
    }
    return out;
}

// About how far below the support's top the edge of the cloth hangs where it reaches this far out.
double drop(double reach_mm, double support_radius_mm) {
    const double overhang = swatch_radius_mm - support_radius_mm;
    const double out = std::clamp(reach_mm - support_radius_mm, 0.0, overhang);
    return std::sqrt(overhang * overhang - out * out);
}

} // namespace

double density_of_swatch(double weight_g) {
    return weight_g / (std::numbers::pi * swatch_radius_mm * swatch_radius_mm * 1e-6);
}

double least_height_mm(double diameter_mm) {
    return swatch_radius_mm - diameter_mm / 2.0 + clear_mm;
}

pattern::Project swatch_template(const std::string& name) {
    UuidSource ids(17);
    // The swatch of the simulated test, without the hole for its support.
    pattern::Piece piece = sim::drape_project(fabric::default_fabric().parameters).pieces[1];
    piece.name = name;
    piece.holes.clear();
    piece.grainline.reset(); // the mark is the grainline
    const auto line = [&](Vec2 a, Vec2 b) {
        pattern::Path path;
        path.id = ids.next();
        for (const Vec2 p : {a, b}) {
            pattern::Node n;
            n.id = ids.next();
            n.position = p;
            path.nodes.push_back(n);
        }
        piece.internals.push_back(std::move(path));
    };
    constexpr double half = grain_mark_mm / 2.0;
    constexpr double tick = 4.0;
    line({-half, 0.0}, {half, 0.0});
    for (const double x : {-half, 0.0, half}) {
        line({x, -tick}, {x, tick});
    }
    pattern::Project project;
    project.pieces.push_back(std::move(piece));
    return project;
}

Vec2 seen_at(const Place& eye, const Place& place) {
    const double t = eye[1] / (eye[1] - place[1]);
    return {eye[0] + t * (place[0] - eye[0]), -(eye[2] + t * (place[2] - eye[2]))};
}

Place place_at(const Place& eye, Vec2 seen, double y) {
    const double t = (eye[1] - y) / eye[1];
    return {eye[0] + t * (seen.x - eye[0]), y, eye[2] + t * (-seen.y - eye[2])};
}

void reach(Vec2 a, Vec2 b, Outline& outline) {
    double from = std::atan2(a.y, a.x) / degree;
    double to = std::atan2(b.y, b.x) / degree;
    if (from > to) {
        std::swap(from, to);
    }
    if (to - from > 180.0) { // across the direction of -180°
        std::swap(from, to);
        to += 360.0;
    }
    for (int d = static_cast<int>(std::ceil(from)); d <= to; ++d) {
        const Vec2 direction{std::cos(d * degree), std::sin(d * degree)};
        const double side_a = pattern::cross(direction, a);
        const double side_b = pattern::cross(direction, b);
        if (side_a == side_b) {
            continue;
        }
        const double t = std::clamp(side_a / (side_a - side_b), 0.0, 1.0);
        double& out = outline[static_cast<std::size_t>((d + 720) % 360)];
        out = std::max(out, pattern::dot(direction, a + t * (b - a)));
    }
}

double at(const Outline& outline, Vec2 direction) {
    double d = std::atan2(direction.y, direction.x) / degree;
    if (d < 0.0) {
        d += 360.0;
    }
    const auto i = static_cast<std::size_t>(d);
    const double u = d - static_cast<double>(i);
    return (1.0 - u) * outline[i % 360] + u * outline[(i + 1) % 360];
}

Vec2 on_picture(const DrapedSwatch& swatch, Vec2 point) {
    const double nearer = (swatch.eye[1] + swatch.support.height_mm) / swatch.eye[1];
    return swatch.middle +
           nearer * (point.x * swatch.warp + point.y * Vec2{-swatch.warp.y, swatch.warp.x});
}

Outline outline_from(const Place& eye, const sim::SimMesh& mesh,
                     std::span<const sim::Vec3f> positions) {
    std::vector<Vec2> seen;
    seen.reserve(positions.size());
    for (const sim::Vec3f& p : positions) {
        seen.push_back(seen_at(eye, {p.x * 1e3, p.y * 1e3, p.z * 1e3}));
    }
    Outline out{};
    for (const std::array<std::uint32_t, 3>& t : mesh.triangles) {
        for (std::size_t i = 0; i < 3; ++i) {
            reach(seen[t[i]], seen[t[(i + 1) % 3]], out);
        }
    }
    return out;
}

std::optional<DrapedSwatch> find_swatch(const digitise::FlatPicture& picture,
                                        const std::array<Vec2, 2>& mark, const Support& support,
                                        Message& error) {
    error = {};
    const auto shown = [](double mm) { return std::format("{:.0f}", mm); };
    const auto fail = [&error](Message message) {
        error = std::move(message);
        return std::nullopt;
    };
    if (!(support.diameter_mm >= least_support_mm && support.diameter_mm <= most_support_mm)) {
        return fail({"assist.error.diameter",
                     {{"min", shown(least_support_mm)}, {"max", shown(most_support_mm)}}});
    }
    const double least_height = least_height_mm(support.diameter_mm);
    if (!(support.height_mm >= least_height && support.height_mm <= most_height_mm)) {
        return fail({"assist.error.height",
                     {{"min", shown(std::ceil(least_height))}, {"max", shown(most_height_mm)}}});
    }
    if (!picture.camera) {
        return fail({"assist.error.scan", {}});
    }
    if (picture.residual_mm > most_residual_mm) {
        return fail(
            {"assist.retake.sheets", {{"error", std::format("{:.1f}", picture.residual_mm)}}});
    }

    // From the table to the level of the support's top, about the middle of the mark.
    const Place eye = eye_of(*picture.camera);
    const double above = eye[2] - support.height_mm;
    if (!(above > support.height_mm)) {
        return fail({"assist.retake.close", {}});
    }
    const Vec2 below_eye{eye[0], eye[1]};
    const auto raised = [&](Vec2 table) {
        return below_eye + (above / eye[2]) * (table - below_eye);
    };
    const Vec2 a = raised(mark[0]);
    const Vec2 b = raised(mark[1]);
    const double length = std::hypot(b.x - a.x, b.y - a.y);
    if (std::abs(length / grain_mark_mm - 1.0) > mark_tolerance) {
        return fail(
            {"assist.retake.mark", {{"length", shown(length)}, {"true", shown(grain_mark_mm)}}});
    }
    const Vec2 warp = (1.0 / length) * (b - a);
    const Vec2 middle = 0.5 * (a + b);
    const auto on_axes = [&](Vec2 p) {
        const Vec2 r = p - middle;
        return Vec2{pattern::dot(warp, r), pattern::cross(warp, r)};
    };

    UuidSource ids;
    std::vector<Vec2> loop;
    DrapedSwatch out;
    for (const digitise::TracedPaper& found : digitise::trace_paper(picture, ids, error)) {
        pattern::Piece piece;
        piece.outline = found.outline;
        if (pattern::piece_contains(piece, 0.5 * (mark[0] + mark[1]), 0.1)) {
            loop = pattern::flatten_loop(found.outline, 0.1);
            out.error_mm = found.error_mm;
            break;
        }
    }
    if (loop.empty()) {
        return fail({"assist.retake.not_found", {}});
    }
    for (Vec2& p : loop) {
        p = on_axes(raised(p));
    }
    const auto outline_about = [&](Vec2 centre) {
        Outline round{};
        for (std::size_t i = 0; i < loop.size(); ++i) {
            reach(loop[i] - centre, loop[(i + 1) % loop.size()] - centre, round);
        }
        return round;
    };
    const Vec2 eye_there = on_axes(below_eye);

    // The cloth hangs evenly round the support, so the middle of its outline, seen from straight
    // above, is the middle of the support. How far each part hangs down, which moves it in the
    // photo, follows from how far out it reaches.
    const double radius = support.diameter_mm / 2.0;
    Vec2 centre;
    for (int round = 0; round < 8; ++round) {
        const Outline seen = outline_about(centre);
        const Place eye_now{eye_there.x - centre.x, above, -(eye_there.y - centre.y)};
        Vec2 shift;
        for (std::size_t d = 0; d < seen.size(); ++d) {
            const double angle = static_cast<double>(d) * degree;
            const Vec2 direction{std::cos(angle), std::sin(angle)};
            Vec2 p = seen[d] * direction;
            for (int i = 0; i < 4; ++i) {
                const Place there =
                    place_at(eye_now, seen[d] * direction, -drop(std::hypot(p.x, p.y), radius));
                p = {there[0], -there[2]};
            }
            // The first harmonic of the distance is the shift of a round outline.
            shift = shift + (2.0 / 360.0) * pattern::dot(p, direction) * direction;
        }
        centre = centre + shift;
    }
    out.off_centre_mm = std::hypot(centre.x, centre.y);
    if (out.off_centre_mm > most_off_centre_mm) {
        return fail({"assist.retake.off_centre",
                     {{"offset", shown(out.off_centre_mm)}, {"most", shown(most_off_centre_mm)}}});
    }
    out.support = support;
    out.warp = warp;
    const Vec2 there = middle + centre.x * warp + centre.y * Vec2{-warp.y, warp.x};
    out.middle = below_eye + (eye[2] / above) * (there - below_eye);
    out.eye = {eye_there.x - centre.x, above, -(eye_there.y - centre.y)};
    out.outline = outline_about(centre);
    // Nothing lies nearer than the support's rim or farther than the swatch reaches.
    const auto [least, most] = std::ranges::minmax(out.outline);
    if (least < 0.9 * radius || most > 1.1 * swatch_radius_mm) {
        return fail({"assist.retake.not_found", {}});
    }
    return out;
}

} // namespace fuail::assist

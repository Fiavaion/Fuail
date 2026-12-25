// Photos made up for the tests of FR-IMP-03 and FR-AI-01: a table with flat things on it, seen by a
// phone's camera with a tilt, lens distortion, blur, noise and uneven light.
#pragma once

#include <fuail/core/digitise.hpp>
#include <fuail/core/geometry.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <numbers>
#include <random>
#include <span>
#include <utility>
#include <vector>

namespace fuail::test {

using Colour = std::array<double, 3>;

// The table, drawn finely, mm with y up from its lower left corner.
class Table {
public:
    static constexpr double mm = 0.25; // per pixel

    Table(double width, double height, Colour colour)
        : size{width, height}, columns_(static_cast<std::size_t>(width / mm)),
          rows_(static_cast<std::size_t>(height / mm)) {
        pixels_.assign(columns_ * rows_, to_pixel(colour));
    }

    const pattern::Vec2 size;

    void fill(std::span<const pattern::Vec2> polygon, Colour colour) {
        constexpr int lines = 4; // of the sum, in each row
        const double top = std::ranges::max(polygon, {}, &pattern::Vec2::y).y;
        const double bottom = std::ranges::min(polygon, {}, &pattern::Vec2::y).y;
        const auto row_count = static_cast<double>(rows_);
        const auto first = static_cast<std::size_t>(std::clamp(bottom / mm, 0.0, row_count));
        const auto last = static_cast<std::size_t>(std::clamp(top / mm + 1.0, 0.0, row_count));
        std::vector<double> cover(columns_);
        for (std::size_t row = first; row < last; ++row) {
            std::ranges::fill(cover, 0.0);
            for (int line = 0; line < lines; ++line) {
                const double y = (static_cast<double>(row) + (line + 0.5) / lines) * mm;
                std::vector<double> crossings;
                for (std::size_t i = 0; i < polygon.size(); ++i) {
                    const pattern::Vec2 a = polygon[i];
                    const pattern::Vec2 b = polygon[(i + 1) % polygon.size()];
                    if ((a.y <= y) != (b.y <= y)) {
                        crossings.push_back((a.x + (y - a.y) / (b.y - a.y) * (b.x - a.x)) / mm);
                    }
                }
                std::ranges::sort(crossings);
                for (std::size_t i = 0; i + 1 < crossings.size(); i += 2) {
                    const double from = std::clamp(crossings[i], 0.0, columns_ - 1.0);
                    const double to = std::clamp(crossings[i + 1], 0.0, columns_ - 1.0);
                    for (auto x = static_cast<std::size_t>(from); static_cast<double>(x) < to;
                         ++x) {
                        const auto at = static_cast<double>(x);
                        cover[x] += (std::min(to, at + 1.0) - std::max(from, at)) / lines;
                    }
                }
            }
            for (std::size_t x = 0; x < columns_; ++x) {
                for (std::size_t k = 0; k < 3 && cover[x] > 0.0; ++k) {
                    std::uint8_t& p = pixels_[row * columns_ + x][k];
                    p = static_cast<std::uint8_t>(
                        std::lround(p + std::min(cover[x], 1.0) * (colour[k] - p)));
                }
            }
        }
    }

    // A pen line.
    void line(pattern::Vec2 a, pattern::Vec2 b, double width, Colour colour) {
        const pattern::Vec2 d = b - a;
        const pattern::Vec2 side = (0.5 * width / std::hypot(d.x, d.y)) * pattern::Vec2{-d.y, d.x};
        fill(std::array{a - side, b - side, b + side, a + side}, colour);
    }

    // A printed sheet, its lower left corner at `at`, turned. `paper_to_table` moves the points of
    // the page first, as a bent page's or a bad printer's would be.
    void lay_sheet(
        digitise::Sheet sheet, pattern::Vec2 at, double turn,
        const std::function<pattern::Vec2(pattern::Vec2)>& paper_to_table = [](pattern::Vec2 p) {
            return p;
        }) {
        const digitise::PrintedSheet printed = digitise::printed_sheet(sheet);
        const auto place = [&](pattern::Vec2 p) {
            p = paper_to_table(p);
            const double c = std::cos(turn);
            const double s = std::sin(turn);
            return at + pattern::Vec2{c * p.x - s * p.y, s * p.x + c * p.y};
        };
        const auto rectangle = [&](pattern::Vec2 low, pattern::Vec2 high) {
            return std::array{place(low), place({high.x, low.y}), place(high),
                              place({low.x, high.y})};
        };
        fill(rectangle({0.0, 0.0}, printed.size), {244, 244, 242});
        for (const auto& [low, high] : printed.black) {
            fill(rectangle(low, high), {28, 28, 30});
        }
    }

    // Between the pixels.
    [[nodiscard]] Colour at(pattern::Vec2 p) const {
        const double x = std::clamp(p.x / mm - 0.5, 0.0, columns_ - 1.001);
        const double y = std::clamp(p.y / mm - 0.5, 0.0, rows_ - 1.001);
        const auto column = static_cast<std::size_t>(x);
        const auto row = static_cast<std::size_t>(y);
        const double u = x - static_cast<double>(column);
        const double v = y - static_cast<double>(row);
        const Pixel* low = &pixels_[row * columns_ + column];
        const Pixel* high = low + columns_;
        Colour out{};
        for (std::size_t k = 0; k < 3; ++k) {
            out[k] = (1.0 - v) * ((1.0 - u) * low[0][k] + u * low[1][k]) +
                     v * ((1.0 - u) * high[0][k] + u * high[1][k]);
        }
        return out;
    }

private:
    using Pixel = std::array<std::uint8_t, 3>;
    static Pixel to_pixel(Colour c) {
        return {static_cast<std::uint8_t>(c[0]), static_cast<std::uint8_t>(c[1]),
                static_cast<std::uint8_t>(c[2])};
    }

    std::size_t columns_;
    std::size_t rows_;
    std::vector<Pixel> pixels_; // the lowest row first
};

// The sheet of four, cut apart, a board near each corner of the table.
inline void lay_corners(Table& table) {
    const digitise::PrintedSheet page = digitise::printed_sheet(digitise::Sheet::corners);
    double top = 0.0; // of the boards
    for (const auto& black : page.black) {
        top = std::max(top, black[1].y);
    }
    constexpr double step = 96.0; // from one board to the next
    constexpr pattern::Vec2 cut{94.0, 94.0};
    const pattern::Vec2 far = table.size - cut - pattern::Vec2{4.0, 4.0};
    const std::array<pattern::Vec2, 4> places{pattern::Vec2{4.0, 4.0}, pattern::Vec2{far.x, 4.0},
                                              pattern::Vec2{4.0, far.y}, far};
    for (std::size_t q = 0; q < places.size(); ++q) {
        const pattern::Vec2 low{10.0 + (q % 2 == 0 ? 0.0 : step),
                                top + 5.0 - cut.y - (q < 2 ? 0.0 : step)};
        const auto put = [&](pattern::Vec2 from, pattern::Vec2 to, Colour colour) {
            from = places[q] + (from - low);
            to = places[q] + (to - low);
            table.fill(
                std::array{from, pattern::Vec2{to.x, from.y}, to, pattern::Vec2{from.x, to.y}},
                colour);
        };
        put(low, low + cut, {244, 244, 242});
        for (const auto& [from, to] : page.black) {
            if (from.x >= low.x && from.y >= low.y && to.x <= low.x + cut.x &&
                to.y <= low.y + cut.y) {
                put(from, to, {28, 28, 30});
            }
        }
    }
}

struct Shot {
    double tilt = 0.0;    // from straight down, radians
    double towards = 0.0; // the side the camera leans to, radians
    double roll = 0.0;
    double focal = 0.8; // of the photo's width
    double k1 = 0.0;
    double k2 = 0.0;
    std::uint32_t width = 2400;
    std::uint32_t height = 1800;
};

// A camera that has the whole table in view.
inline digitise::Camera camera_for(const Shot& shot, pattern::Vec2 table) {
    using V3 = std::array<double, 3>;
    const auto cross3 = [](const V3& a, const V3& b) {
        return V3{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    };
    digitise::Camera camera;
    camera.width = shot.width;
    camera.height = shot.height;
    camera.focal = shot.focal * shot.width;
    camera.k1 = shot.k1;
    camera.k2 = shot.k2;
    const V3 back{std::sin(shot.tilt) * std::cos(shot.towards),
                  std::sin(shot.tilt) * std::sin(shot.towards), std::cos(shot.tilt)};
    const V3 forward{-back[0], -back[1], -back[2]};
    V3 right = cross3(forward, {std::sin(shot.roll), std::cos(shot.roll), 0.0});
    const double length = std::hypot(right[0], right[1], right[2]);
    for (double& v : right) {
        v /= length;
    }
    const V3 down = cross3(forward, right);
    camera.rotation = {right[0], right[1],   right[2],   down[0],   down[1],
                       down[2],  forward[0], forward[1], forward[2]};
    for (double away = 200.0;; away *= 1.02) {
        const V3 eye{0.5 * table.x + away * back[0], 0.5 * table.y + away * back[1],
                     away * back[2]};
        for (std::size_t r = 0; r < 3; ++r) {
            camera.translation[r] =
                -(camera.rotation[3 * r] * eye[0] + camera.rotation[3 * r + 1] * eye[1] +
                  camera.rotation[3 * r + 2] * eye[2]);
        }
        bool all = true;
        for (const pattern::Vec2 corner :
             {pattern::Vec2{}, pattern::Vec2{table.x, 0.0}, table, pattern::Vec2{0.0, table.y}}) {
            const auto p = camera.project(corner);
            all = all && p && p->x > 0.0 && p->y > 0.0 && p->x < camera.width - 1.0 &&
                  p->y < camera.height - 1.0;
        }
        if (all) {
            return camera;
        }
    }
}

struct Light {
    double level = 1.0;  // of full brightness
    double slope = 0.25; // how much darker the far side of the photo is
    double noise = 2.0;  // levels, one standard deviation
};

// Beyond the table the picture carries on with the table's edge.
inline Image photograph(const Table& table, const digitise::Camera& camera, const Light& light,
                        std::uint64_t seed) {
    const auto width = static_cast<std::size_t>(camera.width);
    const auto height = static_cast<std::size_t>(camera.height);
    // Where the light falls, worked out at every eighth pixel and evenly between.
    constexpr std::size_t cell = 8;
    const std::size_t across = width / cell + 2;
    std::vector<pattern::Vec2> places;
    for (std::size_t j = 0; j < height / cell + 2; ++j) {
        for (std::size_t i = 0; i < across; ++i) {
            places.push_back(camera
                                 .table_point({static_cast<double>(i * cell) - 0.5,
                                               static_cast<double>(j * cell) - 0.5})
                                 .value_or(pattern::Vec2{}));
        }
    }
    const auto place = [&](double x, double y) { // from the photo's corner
        const auto i = static_cast<std::size_t>(x / cell);
        const auto j = static_cast<std::size_t>(y / cell);
        const double u = x / cell - static_cast<double>(i);
        const double v = y / cell - static_cast<double>(j);
        const pattern::Vec2* p = &places[j * across + i];
        return (1.0 - v) * ((1.0 - u) * p[0] + u * p[1]) +
               v * ((1.0 - u) * p[across] + u * p[across + 1]);
    };
    std::mt19937_64 random(seed);
    std::normal_distribution<double> noise(0.0, light.noise);
    Image out{static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), {}};
    out.rgba.reserve(4 * width * height);
    for (std::size_t y = 0; y < height; ++y) {
        for (std::size_t x = 0; x < width; ++x) {
            // Four rays a little wider than the pixel are the lens's blur.
            Colour sum{};
            for (const auto& [dx, dy] : {std::pair{0.1, 0.4}, {0.6, 0.1}, {0.9, 0.6}, {0.4, 0.9}}) {
                const Colour c =
                    table.at(place(static_cast<double>(x) + dx, static_cast<double>(y) + dy));
                for (std::size_t k = 0; k < 3; ++k) {
                    sum[k] += 0.25 * c[k];
                }
            }
            const double shade = light.level * (1.0 - light.slope * static_cast<double>(x + y) /
                                                          static_cast<double>(width + height));
            for (const double c : sum) {
                out.rgba.push_back(static_cast<std::uint8_t>(
                    std::clamp(std::lround(shade * c + noise(random)), 0L, 255L)));
            }
            out.rgba.push_back(255);
        }
    }
    return out;
}

} // namespace fuail::test

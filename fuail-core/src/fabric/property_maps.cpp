#include <fuail/core/geometry.hpp>
#include <fuail/core/property_maps.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <numbers>
#include <utility>

namespace fuail::fabric {

using pattern::Texels;

namespace {

constexpr double exponent_steps = 32767.0;   // texel steps per unit of exponent
constexpr double log_20 = 2.995732273553991; // ln 20: the reach of a map, 0.05 to 20 times

struct Axes {
    Vec2 u;
    Vec2 v;
};

// The grid's unit axes. Quarter turns are exact, so a map that was only ever moved, mirrored or
// turned by right angles samples exactly as it was painted.
Axes axes_of(const PropertyMap& map) {
    double degrees = std::fmod(map.rotation_degrees, 360.0);
    if (degrees < 0.0) {
        degrees += 360.0;
    }
    double c = std::cos(degrees * std::numbers::pi / 180.0);
    double s = std::sin(degrees * std::numbers::pi / 180.0);
    if (degrees == 90.0 || degrees == 270.0) {
        c = 0.0;
    } else if (degrees == 180.0) {
        s = 0.0;
    }
    const double side = map.mirrored ? -1.0 : 1.0;
    return {{c, s}, {-side * s, side * c}};
}

struct Box {
    Vec2 lo{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
    Vec2 hi{-std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};

    void add(Vec2 p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
    }
};

// A map being painted: its values as exponents are read and written through `texels`.
struct Canvas {
    PropertyMap map;
    Texels texels;
    Axes axes;

    [[nodiscard]] Vec2 centre(std::uint32_t i, std::uint32_t j) const {
        const double mm = map.mm_per_texel;
        return map.origin + ((i + 0.5) * mm) * axes.u + ((j + 0.5) * mm) * axes.v;
    }
    // In texels from the origin: texel (i, j) is centred at (i + 0.5, j + 0.5).
    [[nodiscard]] Vec2 local(Vec2 p) const {
        const Vec2 d = p - map.origin;
        return {dot(d, axes.u) / map.mm_per_texel, dot(d, axes.v) / map.mm_per_texel};
    }
    [[nodiscard]] std::uint16_t& at(std::uint32_t i, std::uint32_t j) {
        return texels.values[std::size_t{j} * texels.width + i];
    }
};

double texel_exponent(std::uint16_t v) {
    return (static_cast<double>(v) - neutral_texel) / exponent_steps;
}

// Extends the grid by whole texels, holding its edge values, until it covers `box` (in texels
// from the origin). False when it would be too large.
bool extend(Canvas& c, const Box& box) {
    const double left = std::max(0.0, std::ceil(-box.lo.x));
    const double low = std::max(0.0, std::ceil(-box.lo.y));
    const double right = std::max(0.0, std::ceil(box.hi.x - c.texels.width));
    const double high = std::max(0.0, std::ceil(box.hi.y - c.texels.height));
    if (left + low + right + high == 0.0) {
        return true;
    }
    const double width = c.texels.width + left + right;
    const double height = c.texels.height + low + high;
    if (!(width <= pattern::max_map_side) || !(height <= pattern::max_map_side)) {
        return false;
    }
    Texels out;
    out.width = static_cast<std::uint32_t>(width);
    out.height = static_cast<std::uint32_t>(height);
    out.values.resize(std::size_t{out.width} * out.height);
    const auto source = [](std::uint32_t k, double before, std::uint32_t size) {
        return static_cast<std::uint32_t>(std::clamp(k - before, 0.0, size - 1.0));
    };
    for (std::uint32_t j = 0; j < out.height; ++j) {
        const std::uint32_t from = source(j, low, c.texels.height);
        for (std::uint32_t i = 0; i < out.width; ++i) {
            out.values[std::size_t{j} * out.width + i] =
                c.at(source(i, left, c.texels.width), from);
        }
    }
    const double mm = c.map.mm_per_texel;
    c.map.origin = c.map.origin - (left * mm) * c.axes.u - (low * mm) * c.axes.v;
    c.texels = std::move(out);
    return true;
}

std::vector<Vec2> outline_points(const pattern::Piece& piece) {
    return pattern::flatten_loop(piece.outline, 0.1);
}

// The map to paint on: the piece's own, or a new one at 1x, covering the outline and its margin.
std::optional<Canvas> canvas(const pattern::Project& project, const Uuid& piece_id,
                             Channel channel) {
    const pattern::Piece* piece = pattern::find_piece(project, piece_id);
    if (piece == nullptr) {
        return std::nullopt;
    }
    const std::vector<Vec2> outline = outline_points(*piece);
    Canvas c;
    if (const PropertyMap* map = find_map(project, piece_id, channel)) {
        c.map = *map;
        c.texels = *map->texels;
        c.axes = axes_of(*map);
        const double margin = map_margin_mm / map->mm_per_texel;
        Box box;
        for (const Vec2 p : outline) {
            box.add(c.local(p) - Vec2{margin, margin});
            box.add(c.local(p) + Vec2{margin, margin});
        }
        return extend(c, box) ? std::optional<Canvas>(std::move(c)) : std::nullopt;
    }
    Box box;
    for (const Vec2 p : outline) {
        box.add(p);
    }
    c.map.piece = piece_id;
    c.map.channel = channel;
    c.map.origin = box.lo - Vec2{map_margin_mm, map_margin_mm};
    c.axes = axes_of(c.map);
    const Vec2 size = box.hi - c.map.origin + Vec2{map_margin_mm, map_margin_mm};
    // A piece over 8 m long takes coarser texels, leaving room to extend the map later.
    c.map.mm_per_texel =
        std::max(default_mm_per_texel, std::max(size.x, size.y) / (pattern::max_map_side / 2.0));
    c.texels.width = static_cast<std::uint32_t>(std::ceil(size.x / c.map.mm_per_texel));
    c.texels.height = static_cast<std::uint32_t>(std::ceil(size.y / c.map.mm_per_texel));
    c.texels.values.assign(std::size_t{c.texels.width} * c.texels.height, neutral_texel);
    return c;
}

void store(pattern::Project& project, Canvas c) {
    c.map.texels = std::make_shared<const Texels>(std::move(c.texels));
    const auto it =
        std::find_if(project.maps.begin(), project.maps.end(), [&](const PropertyMap& m) {
            return m.piece == c.map.piece && m.channel == c.map.channel;
        });
    if (it == project.maps.end()) {
        project.maps.push_back(std::move(c.map));
    } else {
        *it = std::move(c.map);
    }
}

double segment_distance2(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 d = b - a;
    const double len2 = dot(d, d);
    const double t = len2 > 0.0 ? std::clamp(dot(p - a, d) / len2, 0.0, 1.0) : 0.0;
    const Vec2 e = p - (a + t * d);
    return dot(e, e);
}

// The mean exponent over squares of texels, from running sums; squares are cut at the map's edge.
class BoxMean {
public:
    BoxMean(const Texels& t, std::uint32_t half) : width_(t.width), height_(t.height), half_(half) {
        sums_.assign((std::size_t{width_} + 1) * (std::size_t{height_} + 1), 0);
        for (std::uint32_t j = 0; j < height_; ++j) {
            std::uint64_t row = 0;
            for (std::uint32_t i = 0; i < width_; ++i) {
                row += t.values[std::size_t{j} * width_ + i];
                sums_[at(i + 1, j + 1)] = sums_[at(i + 1, j)] + row;
            }
        }
    }
    [[nodiscard]] double exponent(std::uint32_t i, std::uint32_t j) const {
        const std::uint32_t i0 = i > half_ ? i - half_ : 0;
        const std::uint32_t j0 = j > half_ ? j - half_ : 0;
        const std::uint32_t i1 = std::min(width_, i + half_ + 1);
        const std::uint32_t j1 = std::min(height_, j + half_ + 1);
        const std::uint64_t sum =
            sums_[at(i1, j1)] + sums_[at(i0, j0)] - sums_[at(i0, j1)] - sums_[at(i1, j0)];
        const double count = static_cast<double>(i1 - i0) * static_cast<double>(j1 - j0);
        return (static_cast<double>(sum) / count - neutral_texel) / exponent_steps;
    }

private:
    [[nodiscard]] std::size_t at(std::uint32_t i, std::uint32_t j) const {
        return std::size_t{j} * (std::size_t{width_} + 1) + i;
    }
    std::uint32_t width_;
    std::uint32_t height_;
    std::uint32_t half_;
    std::vector<std::uint64_t> sums_;
};

} // namespace

std::string_view channel_name(Channel channel) {
    return pattern::channel_names[static_cast<std::size_t>(channel)];
}

std::optional<Channel> channel_of(std::string_view name) {
    const auto& names = pattern::channel_names;
    const auto it = std::find(names.begin(), names.end(), name);
    if (it == names.end()) {
        return std::nullopt;
    }
    return static_cast<Channel>(it - names.begin());
}

double exponent_of(double multiplier) {
    return std::log(multiplier) / log_20;
}

double multiplier_of(double exponent) {
    return exponent == 0.0 ? 1.0 : std::exp(exponent * log_20);
}

std::uint16_t texel_of(double exponent) {
    return static_cast<std::uint16_t>(
        std::clamp(std::round(neutral_texel + exponent_steps * exponent), 1.0, 65535.0));
}

const PropertyMap* find_map(const pattern::Project& project, const Uuid& piece, Channel channel) {
    for (const PropertyMap& m : project.maps) {
        if (m.piece == piece && m.channel == channel) {
            return &m;
        }
    }
    return nullptr;
}

MapSampler::MapSampler(const PropertyMap& map) : texels_(map.texels.get()), origin_(map.origin) {
    const Axes axes = axes_of(map);
    u_ = (1.0 / map.mm_per_texel) * axes.u;
    v_ = (1.0 / map.mm_per_texel) * axes.v;
}

double MapSampler::exponent(Vec2 p) const {
    const Vec2 d = p - origin_;
    const double x = std::clamp(dot(d, u_) - 0.5, 0.0, texels_->width - 1.0);
    const double y = std::clamp(dot(d, v_) - 0.5, 0.0, texels_->height - 1.0);
    const auto i = static_cast<std::uint32_t>(x);
    const auto j = static_cast<std::uint32_t>(y);
    const std::uint32_t i1 = std::min(i + 1, texels_->width - 1);
    const std::uint32_t j1 = std::min(j + 1, texels_->height - 1);
    const auto at = [&](std::uint32_t a, std::uint32_t b) {
        return static_cast<double>(texels_->values[std::size_t{b} * texels_->width + a]);
    };
    const double fx = x - i;
    const double fy = y - j;
    const double low = at(i, j) + fx * (at(i1, j) - at(i, j));
    const double high = at(i, j1) + fx * (at(i1, j1) - at(i, j1));
    return (low + fy * (high - low) - neutral_texel) / exponent_steps;
}

std::array<Vec2, 3> frame_points(const PropertyMap& map) {
    const Axes axes = axes_of(map);
    return {map.origin, map.origin + 1000.0 * axes.u, map.origin + 1000.0 * axes.v};
}

PropertyMap replaced(PropertyMap map, Vec2 origin, Vec2 along_u, Vec2 along_v) {
    const Vec2 u = along_u - origin;
    const Vec2 v = along_v - origin;
    // Rounded to a billionth of a degree, so that moving a piece leaves the angle as it was.
    const double degrees = std::round(std::atan2(u.y, u.x) * 180.0 / std::numbers::pi * 1e9) / 1e9;
    map.origin = origin;
    map.rotation_degrees = degrees == 0.0 ? 0.0 : degrees; // never -0
    map.mirrored = cross(u, v) < 0.0;
    return map;
}

PropertyMap mirrored(const PropertyMap& map, Vec2 a, Vec2 b) {
    const Vec2 e = b - a;
    return moved(map, [&](Vec2 p) {
        const Vec2 foot = a + (dot(p - a, e) / dot(e, e)) * e;
        return 2.0 * foot - p;
    });
}

bool paint_stroke(pattern::Project& project, const Uuid& piece, Channel channel,
                  const Stroke& stroke) {
    std::optional<Canvas> c = canvas(project, piece, channel);
    if (!c) {
        return false;
    }
    const std::uint32_t width = c->texels.width;
    const std::uint32_t height = c->texels.height;
    const double mm = c->map.mm_per_texel;
    const double reach2 = stroke.radius_mm * stroke.radius_mm;
    // The squared distance of each texel to the nearest of the lines, mm², where within reach.
    std::vector<float> distance2(c->texels.values.size(), std::numeric_limits<float>::infinity());
    const auto segment = [&](Vec2 a, Vec2 b) {
        const double r = stroke.radius_mm / mm;
        const Vec2 la = c->local(a);
        const Vec2 lb = c->local(b);
        const auto first = [](double x, std::uint32_t size) {
            return static_cast<std::uint32_t>(std::clamp(std::floor(x), 0.0, double{} + size));
        };
        const std::uint32_t i0 = first(std::min(la.x, lb.x) - r, width);
        const std::uint32_t i1 = first(std::max(la.x, lb.x) + r + 1.0, width);
        const std::uint32_t j0 = first(std::min(la.y, lb.y) - r, height);
        const std::uint32_t j1 = first(std::max(la.y, lb.y) + r + 1.0, height);
        for (std::uint32_t j = j0; j < j1; ++j) {
            for (std::uint32_t i = i0; i < i1; ++i) {
                float& d = distance2[std::size_t{j} * width + i];
                d = std::min(d, static_cast<float>(segment_distance2(c->centre(i, j), a, b)));
            }
        }
    };
    for (const std::vector<Vec2>& line : stroke.lines) {
        if (line.size() == 1) {
            segment(line[0], line[0]);
        }
        for (std::size_t k = 0; k + 1 < line.size(); ++k) {
            segment(line[k], line[k + 1]);
        }
    }
    std::optional<BoxMean> mean;
    if (stroke.operation == BrushOperation::smooth) {
        mean.emplace(c->texels, static_cast<std::uint32_t>(
                                    std::clamp(std::round(stroke.radius_mm / 4.0 / mm), 1.0,
                                               static_cast<double>(pattern::max_map_side))));
    }
    const double value =
        stroke.operation == BrushOperation::smooth ? 0.0 : exponent_of(stroke.value);
    for (std::uint32_t j = 0; j < height; ++j) {
        for (std::uint32_t i = 0; i < width; ++i) {
            const double d2 = distance2[std::size_t{j} * width + i];
            if (!(d2 < reach2)) {
                continue;
            }
            const double x = std::sqrt(d2) / stroke.radius_mm;
            double weight = stroke.strength;
            if (x > stroke.hardness) {
                const double t = (1.0 - x) / (1.0 - stroke.hardness);
                weight *= t * t * (3.0 - 2.0 * t);
            }
            std::uint16_t& texel = c->at(i, j);
            const double e = texel_exponent(texel);
            switch (stroke.operation) {
            case BrushOperation::add:
                texel = texel_of(e + weight * value);
                break;
            case BrushOperation::subtract:
                texel = texel_of(e - weight * value);
                break;
            case BrushOperation::set:
                texel = texel_of(e + weight * (value - e));
                break;
            case BrushOperation::smooth:
                if (mean) {
                    texel = texel_of(e + weight * (mean->exponent(i, j) - e));
                }
                break;
            }
        }
    }
    store(project, std::move(*c));
    return true;
}

bool paint_gradient(pattern::Project& project, const Uuid& piece, Channel channel, Vec2 from,
                    Vec2 to, double from_value, double to_value, const pattern::Path* region) {
    std::optional<Canvas> c = canvas(project, piece, channel);
    if (!c) {
        return false;
    }
    const std::optional<RegionTest> inside =
        region != nullptr ? std::optional<RegionTest>(*region) : std::nullopt;
    const double e0 = exponent_of(from_value);
    const double e1 = exponent_of(to_value);
    const Vec2 d = to - from;
    const double len2 = dot(d, d);
    for (std::uint32_t j = 0; j < c->texels.height; ++j) {
        for (std::uint32_t i = 0; i < c->texels.width; ++i) {
            const Vec2 p = c->centre(i, j);
            if (inside && !inside->contains(p)) {
                continue;
            }
            const double t = len2 > 0.0 ? std::clamp(dot(p - from, d) / len2, 0.0, 1.0) : 0.0;
            c->at(i, j) = texel_of(e0 + t * (e1 - e0));
        }
    }
    store(project, std::move(*c));
    return true;
}

bool paint_fill(pattern::Project& project, const Uuid& piece, Channel channel, double value,
                const pattern::Path* region) {
    return paint_gradient(project, piece, channel, {}, {}, value, value, region);
}

bool remap(pattern::Project& project, const Uuid& piece, const std::function<Vec2(Vec2)>& was_at) {
    std::vector<Channel> painted;
    for (const PropertyMap& m : project.maps) {
        if (m.piece == piece) {
            painted.push_back(m.channel);
        }
    }
    for (const Channel channel : painted) {
        const PropertyMap before = *find_map(project, piece, channel);
        const MapSampler sample(before);
        std::optional<Canvas> c = canvas(project, piece, channel);
        if (!c) {
            return false;
        }
        for (std::uint32_t j = 0; j < c->texels.height; ++j) {
            for (std::uint32_t i = 0; i < c->texels.width; ++i) {
                const Vec2 p = c->centre(i, j);
                const Vec2 from = was_at(p);
                if (from != p) { // what did not move keeps its exact values
                    c->at(i, j) = texel_of(sample.exponent(from));
                }
            }
        }
        store(project, std::move(*c));
    }
    return true;
}

bool unfold_maps(pattern::Project& project, const Uuid& piece, Vec2 a, Vec2 b, Vec2 inside) {
    const Vec2 axis = b - a;
    const double side = cross(axis, inside - a);
    return remap(project, piece, [&](Vec2 p) {
        if (!(cross(axis, p - a) * side < 0.0)) {
            return p;
        }
        const Vec2 foot = a + (dot(p - a, axis) / dot(axis, axis)) * axis;
        return 2.0 * foot - p;
    });
}

std::string map_image_name(const PropertyMap& map) {
    return "maps/" + map.piece.to_string() + "-" + std::string(channel_name(map.channel)) + ".png";
}

std::span<const InterfacingField> interfacing_fields() {
    using V = pattern::InterfacingValues;
    constexpr double most = pattern::max_interfacing_multiplier;
    static constexpr std::array<InterfacingField, 7> fields{{
        {"stretch_warp", 1.0, most, &V::stretch_warp},
        {"stretch_weft", 1.0, most, &V::stretch_weft},
        {"shear", 1.0, most, &V::shear},
        {"bending_warp", 1.0, most, &V::bending_warp},
        {"bending_weft", 1.0, most, &V::bending_weft},
        {"added_g_m2", 0.0, pattern::max_interfacing_g_m2, &V::added_g_m2},
        {"added_mm", 0.0, pattern::max_interfacing_mm, &V::added_mm},
    }};
    return fields;
}

// Starting values from general textile ranges, to be replaced by measurements like the fabric
// presets (PRD 4.5.1). A fused layer sits off the cloth's middle, so it stiffens bending far more
// than stretch; canvas is a stiff cloth of its own.
std::span<const InterfacingPreset> interfacing_presets() {
    static const std::array<InterfacingPreset, 4> presets{{
        {"light_fusible", "Light fusible", {1.3, 1.3, 2.0, 5.0, 4.0, 25.0, 0.10}},
        {"medium_fusible", "Medium fusible", {1.6, 1.6, 4.0, 20.0, 16.0, 50.0, 0.18}},
        {"firm_fusible", "Firm fusible", {2.0, 2.0, 8.0, 60.0, 50.0, 90.0, 0.30}},
        {"canvas", "Canvas", {2.0, 2.0, 5.0, 80.0, 80.0, 200.0, 0.50}},
    }};
    return presets;
}

RegionTest::RegionTest(const pattern::Path& region)
    : polygon_(pattern::flatten_loop(region.nodes, 0.05)) {
}

bool RegionTest::contains(Vec2 p) const {
    bool inside = false;
    for (std::size_t i = 0, j = polygon_.size() - 1; i < polygon_.size(); j = i++) {
        const Vec2 a = polygon_[i];
        const Vec2 b = polygon_[j];
        if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) {
            inside = !inside;
        }
    }
    return inside;
}

const Parameters& base_parameters(const pattern::Project& project, const Uuid& piece) {
    const auto assigned = project.assignments.find(piece);
    if (assigned != project.assignments.end()) {
        for (const pattern::ProjectFabric& f : project.fabrics) {
            if (f.id == assigned->second) {
                return f.fabric.parameters;
            }
        }
    }
    return default_fabric().parameters;
}

PieceSampler::PieceSampler(const pattern::Project& project, const pattern::Piece& piece)
    : base_(&base_parameters(project, piece.id)) {
    for (const PropertyMap& map : project.maps) {
        if (map.piece == piece.id) {
            maps_.emplace(map.channel, MapSampler(map));
        }
    }
    for (const pattern::Interfacing& f : project.interfacing) {
        if (f.piece != piece.id) {
            continue;
        }
        Layer layer{&f.values, std::nullopt};
        if (f.region) {
            const auto path =
                std::find_if(piece.internals.begin(), piece.internals.end(),
                             [&](const pattern::Path& p) { return p.id == *f.region; });
            if (path == piece.internals.end()) {
                continue; // validate() refuses this
            }
            layer.region.emplace(*path);
        }
        layers_.push_back(std::move(layer));
    }
}

const MapSampler* PieceSampler::map(Channel channel) const {
    const auto it = maps_.find(channel);
    return it == maps_.end() ? nullptr : &it->second;
}

double PieceSampler::painted(Channel channel, Vec2 p) const {
    const MapSampler* m = map(channel);
    return m == nullptr ? 1.0 : m->multiplier(p);
}

double PieceSampler::value(Channel channel, Vec2 p) const {
    const double multiplier = painted(channel, p);
    const auto with = [&](double base, double pattern::InterfacingValues::* times,
                          double pattern::InterfacingValues::* plus) {
        double v = base * multiplier;
        for (const Layer& layer : layers_) {
            if (!layer.covers(p)) {
                continue;
            }
            if (times != nullptr) {
                v *= layer.values->*times;
            }
            if (plus != nullptr) {
                v += layer.values->*plus;
            }
        }
        return v;
    };
    using Values = pattern::InterfacingValues;
    switch (channel) {
    case Channel::stretch_warp:
        return with(base_->stretch_warp_n_m, &Values::stretch_warp, nullptr);
    case Channel::stretch_weft:
        return with(base_->stretch_weft_n_m, &Values::stretch_weft, nullptr);
    case Channel::shear:
        return with(base_->shear_n_m, &Values::shear, nullptr);
    case Channel::bending_warp:
        return with(base_->bending_warp_un_m, &Values::bending_warp, nullptr);
    case Channel::bending_weft:
        return with(base_->bending_weft_un_m, &Values::bending_weft, nullptr);
    case Channel::density:
        return with(base_->density_g_m2, nullptr, &Values::added_g_m2);
    case Channel::thickness:
        return with(base_->thickness_mm, nullptr, &Values::added_mm);
    case Channel::friction:
        return base_->friction_body * multiplier;
    case Channel::damping:
        return base_->damping * multiplier;
    case Channel::shrink:
    case Channel::pin_weight:
        break;
    }
    return multiplier;
}

const char* channel_parameter(Channel channel) {
    switch (channel) {
    case Channel::stretch_warp:
        return "stretch_warp_n_m";
    case Channel::stretch_weft:
        return "stretch_weft_n_m";
    case Channel::shear:
        return "shear_n_m";
    case Channel::bending_warp:
        return "bending_warp_un_m";
    case Channel::bending_weft:
        return "bending_weft_un_m";
    case Channel::density:
        return "density_g_m2";
    case Channel::thickness:
        return "thickness_mm";
    case Channel::friction:
        return "friction_body";
    case Channel::damping:
        return "damping";
    case Channel::shrink:
    case Channel::pin_weight:
        break;
    }
    return nullptr;
}

} // namespace fuail::fabric

// OBJ import of a static body mesh (FR-SIM-03, NFR-QUAL-05): `v` and `f` statements, with
// polygons fanned into triangles. Everything else an OBJ file may hold (texture coordinates,
// normals, groups, materials, smoothing, lines, points, free-form geometry, unknown statements) is
// skipped, so files from any modeller load. Comments run from '#' to the end of the line; a line
// ending in '\' continues on the next.
#include <fuail/core/obj.hpp>

#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fast_float/fast_float.h>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace fuail::io {
namespace {

// Larger files are refused before they exhaust memory.
constexpr std::size_t max_obj_vertices = std::size_t{1} << 25U;
constexpr std::size_t max_obj_triangles = std::size_t{1} << 25U;
// A position farther from the origin than this, m, is refused as damage.
constexpr double max_obj_coordinate_m = 1e4;

bool space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v';
}

// Splits a statement into whitespace-separated words.
std::vector<std::string_view> words(std::string_view line) {
    std::vector<std::string_view> out;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && space(line[i])) {
            ++i;
        }
        const std::size_t start = i;
        while (i < line.size() && !space(line[i])) {
            ++i;
        }
        if (i > start) {
            out.push_back(line.substr(start, i - start));
        }
    }
    return out;
}

std::string_view without_plus(std::string_view s) {
    if (!s.empty() && s.front() == '+') {
        s.remove_prefix(1);
    }
    return s;
}

std::optional<double> real(std::string_view s) {
    s = without_plus(s);
    double v = 0.0;
    const auto [stop, ec] = fast_float::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || stop != s.data() + s.size() || !std::isfinite(v)) {
        return std::nullopt;
    }
    return v;
}

// A face corner `v`, `v/vt`, `v//vn` or `v/vt/vn` as a 0-based vertex index: positive indices
// count from the first vertex, negative ones back from the last read so far.
std::optional<std::uint32_t> corner(std::string_view s, std::size_t vertices) {
    s = without_plus(s.substr(0, s.find('/')));
    long long v = 0;
    const auto [stop, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (s.empty() || ec != std::errc{} || stop != s.data() + s.size() || v == 0) {
        return std::nullopt;
    }
    const auto count = static_cast<long long>(vertices);
    const long long index = v > 0 ? v - 1 : count + v;
    if (index < 0 || index >= count) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(index);
}

} // namespace

std::optional<sim::BodyMesh> import_obj_mesh(std::string_view text, double scale_to_m,
                                             Message& error) {
    if (!(scale_to_m > 0.0) || !std::isfinite(scale_to_m)) {
        error = {"obj.error.bad_scale", {}};
        return std::nullopt;
    }
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.remove_prefix(3);
    }
    sim::BodyMesh mesh;
    std::size_t line_number = 0;
    std::size_t statement_line = 0;
    std::string statement;
    const auto fail = [&](const char* key) {
        error = {key, {}};
        if (std::string_view(key) == "obj.error.bad_line") {
            error.args.emplace_back("line", std::to_string(statement_line));
        }
        return std::nullopt;
    };
    std::size_t at = 0;
    while (at < text.size()) {
        std::size_t end = text.find('\n', at);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        std::string_view line = text.substr(at, end - at);
        at = end + 1;
        ++line_number;
        if (statement.empty()) {
            statement_line = line_number;
        }
        line = line.substr(0, line.find('#'));
        while (!line.empty() && space(line.back())) {
            line.remove_suffix(1);
        }
        if (!line.empty() && line.back() == '\\') {
            statement.append(line.substr(0, line.size() - 1));
            statement.push_back(' ');
            continue;
        }
        statement.append(line);
        const std::vector<std::string_view> w = words(statement);
        if (w.empty()) {
            statement.clear();
            continue;
        }
        if (w[0] == "v") {
            if (w.size() < 4) {
                return fail("obj.error.bad_line");
            }
            std::array<float, 3> p{};
            for (std::size_t k = 0; k < 3; ++k) {
                const std::optional<double> c = real(w[k + 1]);
                if (!c || !(std::abs(*c * scale_to_m) <= max_obj_coordinate_m)) {
                    return fail("obj.error.bad_line");
                }
                p[k] = static_cast<float>(*c * scale_to_m);
            }
            if (mesh.positions.size() == max_obj_vertices) {
                return fail("obj.error.too_large");
            }
            mesh.positions.push_back({p[0], p[1], p[2]});
        } else if (w[0] == "f") {
            std::vector<std::uint32_t> corners;
            for (std::size_t k = 1; k < w.size(); ++k) {
                const std::optional<std::uint32_t> c = corner(w[k], mesh.positions.size());
                if (!c) {
                    return fail("obj.error.bad_line");
                }
                corners.push_back(*c);
            }
            // A face of fewer than three corners holds no triangle and is skipped.
            for (std::size_t k = 2; k < corners.size(); ++k) {
                if (mesh.triangles.size() == max_obj_triangles) {
                    return fail("obj.error.too_large");
                }
                mesh.triangles.push_back({corners[0], corners[k - 1], corners[k]});
            }
        }
        statement.clear();
    }
    if (mesh.triangles.empty()) {
        return fail("obj.error.no_faces");
    }
    return mesh;
}

} // namespace fuail::io

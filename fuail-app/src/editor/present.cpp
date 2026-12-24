#include "present.hpp"

#include <fuail/core/cloth.hpp>
#include <fuail/core/paths.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <ios>
#include <numbers>
#include <span>

namespace fuail::app::editor {

namespace {

std::optional<Message> write_file(const std::string& path, std::span<const char> bytes) {
    std::ofstream out(to_path(path), std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    return out.fail() ? std::optional(Message{"app.file.error.write", {{"path", path}}})
                      : std::nullopt;
}

} // namespace

ViewMove view_move(Navigation navigation, MouseButton button, HeldKeys keys) {
    if (button == MouseButton::right && !keys.shift && !keys.ctrl && !keys.alt) {
        return ViewMove::orbit;
    }
    if (navigation == Navigation::maya) {
        if (!keys.alt || keys.shift || keys.ctrl) {
            return ViewMove::none;
        }
        switch (button) {
        case MouseButton::left:
            return ViewMove::orbit;
        case MouseButton::middle:
            return ViewMove::pan;
        case MouseButton::right:
            return ViewMove::zoom;
        }
        return ViewMove::none;
    }
    if (button != MouseButton::middle || keys.alt || (keys.shift && keys.ctrl)) {
        return ViewMove::none;
    }
    return keys.shift ? ViewMove::pan : (keys.ctrl ? ViewMove::zoom : ViewMove::orbit);
}

double zoom_factor(double right, double up) {
    constexpr double per_line = 0.12;
    return std::exp(-per_line * (right + up));
}

int Turntable::frames() const {
    return std::max(1, static_cast<int>(std::lround(seconds * frames_per_second)));
}

double Turntable::angle(int i) const {
    return 2.0 * std::numbers::pi * i / frames();
}

std::string picture_name(int i) {
    std::array<char, 24> buffer{};
    std::snprintf(buffer.data(), buffer.size(), "%04d.png", i + 1);
    return buffer.data();
}

std::vector<std::string> ffmpeg_arguments(const std::string& folder, int frames_per_second,
                                          const std::string& video) {
    // FFmpeg reads % in the folder's own name as a pattern too, unless it is doubled.
    std::string pictures;
    for (const char c : folder) {
        pictures += c;
        if (c == '%') {
            pictures += c;
        }
    }
    // yuv420p: what every player can show.
    return {"-hide_banner",
            "-loglevel",
            "error",
            "-nostdin",
            "-y",
            "-framerate",
            std::to_string(frames_per_second),
            "-i",
            pictures + "/%04d.png",
            "-pix_fmt",
            "yuv420p",
            video};
}

std::optional<Message> save_glb(const Drape& drape, const Files& files, bool thick,
                                const std::string& path) {
    Message error;
    const std::optional<std::vector<std::uint8_t>> glb = cloth::export_glb(
        drape.built_from(), drape.model(), drape.positions(), files, thick, error);
    if (!glb) {
        return error;
    }
    return write_file(path, {reinterpret_cast<const char*>(glb->data()), glb->size()});
}

std::optional<Message> save_obj(const Drape& drape, bool thick, io::ObjUnits units,
                                const std::string& path) {
    const mesh::ProjectMesh* const mesh = drape.garment_mesh();
    if (mesh == nullptr) {
        return Message{"obj.error.empty", {}};
    }
    // Piece by piece, in millimetres, as the exporter takes them.
    constexpr double mm_per_m = 1e3;
    const std::vector<std::uint32_t>& offset = drape.model().mesh.piece_vertex_offset;
    std::vector<std::vector<mesh::Vec3>> positions(offset.empty() ? 0 : offset.size() - 1);
    for (std::size_t i = 0; i < positions.size(); ++i) {
        for (std::uint32_t v = offset[i]; v < offset[i + 1]; ++v) {
            const sim::Vec3f& p = drape.positions()[v];
            positions[i].push_back({mm_per_m * static_cast<double>(p.x),
                                    mm_per_m * static_cast<double>(p.y),
                                    mm_per_m * static_cast<double>(p.z)});
        }
    }
    Message error;
    const std::optional<std::string> obj =
        io::export_obj(drape.built_from(), *mesh, positions,
                       {.units = units, .thick = thick, .axes = io::ObjAxes::world}, error);
    return obj ? write_file(path, *obj) : std::optional(error);
}

} // namespace fuail::app::editor

// The fabrics' prints in the Pattern panel (FR-VIS-02): each piece cut from a fabric with a print
// is filled with it, placed by the same coordinates as in the 3D view (ADR 0011), so its scale in
// millimetres is the pattern's.
#pragma once

#include "cloth_look.hpp"
#include "editor/drape.hpp"
#include "editor/view.hpp"

#include <fuail/core/pattern.hpp>
#include <fuail/render/gpu.hpp>
#include <fuail/render/scene.hpp>
#include <fuail/render/target.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace fuail::app {

class PatternPrint {
public:
    // Draws the prints as `view` shows the pieces, on `paper`. A piece changed since the garment's
    // mesh was made, as while it is dragged with the drape running, is left plain. nullptr when
    // there is nothing to show; otherwise the canvas's picture, as large as the canvas.
    [[nodiscard]] const wgpu::TextureView* draw(const render::Gpu& gpu, const ClothLook& look,
                                                const editor::Drape& drape,
                                                const pattern::Project& shown,
                                                const editor::View& view, float pixels_per_unit,
                                                const render::Colour& paper);

private:
    render::SceneRenderer renderer_;
    render::RenderTarget target_;
    bool ready_ = false;
    bool failed_ = false;
    // What the renderer's mesh was made from.
    std::optional<std::uint32_t> look_revision_{};
    std::vector<bool> pieces_{};
};

} // namespace fuail::app

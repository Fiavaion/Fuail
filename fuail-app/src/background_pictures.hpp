// The pictures laid behind the pattern (FR-IMP-07), drawn on the Pattern panel's canvas.
#pragma once

#include "editor/editor.hpp"

#include <fuail/render/gpu.hpp>

#include <cstdint>
#include <imgui.h>
#include <map>
#include <string>

namespace fuail::app {

class BackgroundPictures {
public:
    // Draws the editor's visible pictures, the first at the bottom, each at its own strength.
    void draw(const render::Gpu& gpu, const editor::Editor& editor, ImDrawList& list);

private:
    // The project the textures belong to, and each picture's by its name in the container; an
    // empty one for a picture that cannot be read.
    std::uint32_t project_ = 0;
    std::map<std::string, wgpu::TextureView> textures_;
};

} // namespace fuail::app

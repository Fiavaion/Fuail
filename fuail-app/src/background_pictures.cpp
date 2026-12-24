#include "background_pictures.hpp"

#include <fuail/core/image.hpp>
#include <fuail/render/scene.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace fuail::app {

void BackgroundPictures::draw(const render::Gpu& gpu, const editor::Editor& editor,
                              ImDrawList& list) {
    const std::vector<pattern::Background>& backgrounds = editor.display().backgrounds;
    if (project_ != editor.project_number()) {
        project_ = editor.project_number();
        textures_.clear();
    }
    std::erase_if(textures_, [&](const auto& held) {
        return std::ranges::find(backgrounds, held.first, &pattern::Background::image) ==
               backgrounds.end();
    });
    for (const pattern::Background& b : backgrounds) {
        const std::optional<std::array<editor::Vec2, 4>> corners = editor.background_corners(b);
        if (!b.visible || !corners) {
            continue;
        }
        const auto [held, added] = textures_.try_emplace(b.image);
        if (added) {
            if (const std::optional<Image> image = io::decode_png(editor.files().at(b.image))) {
                held->second = render::image_view(gpu, *image, false);
            }
        }
        if (held->second == nullptr) {
            continue;
        }
        const auto at = [&](std::size_t i) {
            const editor::Vec2 p = editor.view().to_screen((*corners)[i]);
            return ImVec2(static_cast<float>(p.x), static_cast<float>(p.y));
        };
        const auto texture = reinterpret_cast<std::uintptr_t>(held->second.Get());
        const auto strength = static_cast<std::uint8_t>(std::lround(255.0 * b.opacity));
        list.AddImageQuad(ImTextureRef(static_cast<ImTextureID>(texture)), at(0), at(1), at(2),
                          at(3), {0.0F, 1.0F}, {1.0F, 1.0F}, {1.0F, 0.0F}, {0.0F, 0.0F},
                          IM_COL32(0xFF, 0xFF, 0xFF, strength));
    }
}

} // namespace fuail::app

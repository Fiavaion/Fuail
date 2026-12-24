// The Present panel (FR-VIS-04, FR-VIS-05, FR-EXP-01, FR-EXP-02): how the 3D view is lit and what
// is behind the garment, saving pictures and turntables of it, and exporting it for other programs.
#pragma once

#include "editor/camera.hpp"
#include "editor/editor.hpp"
#include "editor/turntable.hpp"
#include "garment_panel.hpp"

#include <fuail/core/i18n.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/obj.hpp>
#include <fuail/render/gpu.hpp>

#include <array>
#include <cstddef>
#include <optional>
#include <string>

namespace fuail::app {

class PresentPanel {
public:
    // Once a frame, whether or not the panel is in front: carries on with a turntable being saved.
    void update(const render::Gpu& gpu, GarmentPanel& garment);
    // Draws the panel's contents into the current window.
    void draw(const editor::Editor& editor, const i18n::Translator& tr, const render::Gpu& gpu,
              GarmentPanel& garment);

private:
    static constexpr std::size_t text_capacity = 1024;
    using TextBuffer = std::array<char, text_capacity>;

    static void lighting(const i18n::Translator& tr, ViewSettings& view);
    void size_choice(const i18n::Translator& tr);
    void picture(const i18n::Translator& tr, const render::Gpu& gpu, GarmentPanel& garment);
    void turntable(const i18n::Translator& tr, GarmentPanel& garment);
    void progress(const i18n::Translator& tr);
    void start_turn(GarmentPanel& garment, const editor::TurntableRequest& request);
    void exporting(const editor::Editor& editor, const i18n::Translator& tr,
                   const GarmentPanel& garment);
    // Records how saving went, shown beside `where`.
    void result(const std::optional<Message>& error, const std::string& path, const char* where);
    void show_result(const i18n::Translator& tr, const char* where) const;

    std::size_t size_ = 1; // in editor::picture_sizes
    bool transparent_ = false;
    TextBuffer picture_path_{};

    editor::Turntable turn_{};
    TextBuffer folder_path_{};
    TextBuffer video_path_{};
    TextBuffer ffmpeg_path_{};
    // FFmpeg on PATH, looked for once.
    std::optional<std::optional<std::string>> ffmpeg_found_{};
    editor::TurntableJob job_{};
    editor::OrbitCamera turn_camera_{}; // as when the turn began
    std::size_t turn_size_ = 0;
    bool turn_transparent_ = false;

    bool thick_ = true;
    io::ObjUnits obj_units_ = io::ObjUnits::mm;
    TextBuffer glb_path_{};
    TextBuffer obj_path_{};

    std::optional<Message> message_{};
    bool failed_ = false; // the message is a problem
    const char* message_at_ = "";
};

} // namespace fuail::app

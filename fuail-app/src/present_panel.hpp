// The Present panel (FR-VIS-04, FR-VIS-05, FR-EXP-01 to 03, FR-EXP-07): how the 3D view is lit and
// what is behind the garment, saving pictures of it, of a turn round it and of its walk, and
// exporting it for other programs.
#pragma once

#include "editor/camera.hpp"
#include "editor/editor.hpp"
#include "editor/pictures_job.hpp"
#include "editor/usd_job.hpp"
#include "garment_panel.hpp"

#include <fuail/core/i18n.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/obj.hpp>
#include <fuail/render/gpu.hpp>

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>

namespace fuail::app {

class PresentPanel {
public:
    // The machine's own FFmpeg (FR-APP-04), until another path is typed.
    void set_ffmpeg(const std::string& path);
    // Once a frame, whether or not the panel is in front: carries on with pictures being saved.
    void update(const editor::Editor& editor, const render::Gpu& gpu, GarmentPanel& garment);
    // Draws the panel's contents into the current window.
    void draw(const editor::Editor& editor, const i18n::Translator& tr, const render::Gpu& gpu,
              GarmentPanel& garment);

private:
    static constexpr std::size_t text_capacity = 1024;
    using TextBuffer = std::array<char, text_capacity>;

    static void lighting(const i18n::Translator& tr, ViewSettings& view);
    void size_choice(const i18n::Translator& tr);
    void picture(const i18n::Translator& tr, const render::Gpu& gpu, GarmentPanel& garment);
    void turn_length(const i18n::Translator& tr);
    void moving(const i18n::Translator& tr, GarmentPanel& garment);
    void progress(const i18n::Translator& tr);
    void start_moving(GarmentPanel& garment, editor::PicturesRequest request);
    void exporting(const editor::Editor& editor, const i18n::Translator& tr,
                   const GarmentPanel& garment);
    void program_choice(const i18n::Translator& tr);
    void usd(const editor::Editor& editor, const i18n::Translator& tr, const GarmentPanel& garment);
    // What the file is written in for the program chosen.
    [[nodiscard]] io::ExportFrame frame(bool usd) const;
    // Records how saving went, shown beside `where`.
    void result(const std::optional<Message>& error, const std::string& path, const char* where);
    void show_result(const i18n::Translator& tr, const char* where) const;

    std::size_t size_ = 1; // in editor::picture_sizes
    bool transparent_ = false;
    TextBuffer picture_path_{};

    editor::Turntable turn_{};
    TextBuffer folder_path_{};
    TextBuffer video_path_{};
    TextBuffer ffmpeg_path_{}; // the machine's own, until another is typed
    // FFmpeg on PATH, looked for once.
    std::optional<std::optional<std::string>> ffmpeg_found_{};
    bool of_walk_ = false; // what is chosen: the walk, or a turn
    editor::PicturesJob job_{};
    // As when it began: what of, the turn, its view, and how the pictures are drawn.
    bool job_of_walk_ = false;
    std::shared_ptr<const void> walk_in_use_{}; // while it is drawn from
    std::shared_ptr<const void> walk_in_use_{}; // while it is drawn from
    editor::Turntable job_turn_{};
    editor::OrbitCamera job_camera_{};
    std::size_t job_size_ = 0;
    bool job_transparent_ = false;

    bool thick_ = true;
    std::optional<io::ExportTarget> program_ = io::ExportTarget::blender; // nullopt: another one
    io::ObjUnits units_ = io::ObjUnits::m;                                // for another one
    bool usd_walk_ = false; // what is chosen: the walk, or the garment as it hangs
    bool usd_body_ = true;
    TextBuffer usd_path_{};
    editor::UsdJob usd_job_{};
    TextBuffer glb_path_{};
    TextBuffer obj_path_{};

    std::optional<Message> message_{};
    bool failed_ = false; // the message is a problem
    const char* message_at_ = "";
};

} // namespace fuail::app

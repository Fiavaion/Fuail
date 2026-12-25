// The Fabric panel's dialog for the bending stiffness of a swatch from a photo of its drape
// (FR-AI-01, ADR 0013).
#pragma once

#include "editor/editor.hpp"
#include "widgets.hpp"

#include <fuail/core/assist.hpp>
#include <fuail/core/digitise.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/uuid.hpp>
#include <fuail/render/gpu.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <future>
#include <optional>
#include <string>

namespace fuail::app {

class FabricPhotoDialog {
public:
    FabricPhotoDialog() = default;
    FabricPhotoDialog(const FabricPhotoDialog&) = delete;
    FabricPhotoDialog& operator=(const FabricPhotoDialog&) = delete;
    FabricPhotoDialog(FabricPhotoDialog&&) = delete;
    FabricPhotoDialog& operator=(FabricPhotoDialog&&) = delete;
    ~FabricPhotoDialog(); // stops the work

    // Opens the dialog for `fabric` when it is next drawn.
    void open(const pattern::ProjectFabric& fabric);
    void draw(const render::Gpu& gpu, editor::Editor& editor, const i18n::Translator& tr);

private:
    struct Read {
        std::optional<digitise::FlatPicture> flat;
        Message error;
    };
    struct Found {
        std::optional<assist::DrapedSwatch> swatch;
        std::optional<assist::BendingEstimate> bending;
        Message error;
    };

    void collect(const render::Gpu& gpu);
    void prepare(const editor::Editor& editor, const i18n::Translator& tr);
    void photo(const editor::Editor& editor, const i18n::Translator& tr);
    void mark(const i18n::Translator& tr);
    void estimate(const i18n::Translator& tr);
    bool results(editor::Editor& editor, const i18n::Translator& tr);
    void compare() const;
    // The answer, or the picture too, no longer fits what is entered; nor will that of a running
    // job.
    void forget_result();
    void forget_picture();
    [[nodiscard]] bool working() const { return reading_.valid() || finding_.valid(); }

    static constexpr std::size_t path_capacity = 1024;
    using Path = std::array<char, path_capacity>;

    bool open_ = false;
    bool focus_ = false;
    std::optional<Uuid> fabric_;
    fabric::Parameters cloth_; // as it was when the dialog opened
    Path template_path_{};
    std::optional<Message> template_saved_;
    std::optional<Message> template_error_;

    double weight_g_ = 0.0;
    double thickness_mm_ = 0.0;
    assist::Support support_;
    double line_mm_ = digitise::check_line_mm;
    Path path_{};
    std::string read_path_; // the file the picture came from
    std::optional<digitise::FlatPicture> flat_;
    wgpu::TextureView texture_;
    std::array<editor::Vec2, 2> ends_{};
    std::array<bool, 2> placed_{};
    std::size_t next_end_ = 0; // the one the next click places

    // The jobs use these, so they come first and go last.
    std::atomic<bool> stop_{false};
    std::atomic<int> percent_{0};
    std::future<Read> reading_;
    std::future<Found> finding_;
    bool stale_ = false; // what the running job brings is not wanted
    std::optional<Found> found_;
    std::optional<Message> error_;
    std::array<char, 256> swatch_{};
    std::array<char, 16> date_{};
};

} // namespace fuail::app

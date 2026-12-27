// The garment as a USD text file (.usda, FR-EXP-03, D20): one mesh per piece with its cloth, the
// body, and, for a walk, both moving. What the file holds: docs/formats/usd-export.md.
#pragma once

#include <fuail/core/cloth.hpp>
#include <fuail/core/export_frame.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/runway.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/stage.hpp>

#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::cloth {

struct UsdOptions {
    io::ExportFrame frame{};
    bool thick = false;       // as export_glb
    std::string image_path{}; // put before the name of each image file, "dress_images/" for one
};

// Where the garment and the body are, world, m. The positions of each frame are asked for more than
// once, in order.
struct UsdMotion {
    std::size_t frames = 1; // 1: a still, without time samples
    double frames_per_second = 30.0;
    std::function<bool(std::size_t, std::vector<sim::Vec3f>&)> garment{};
    // Empty: no body in the file. Its triangles must not change.
    std::function<bool(std::size_t, sim::BodyMesh&)> body{};
};

// The frames kept of a walk so far, from the drape pose on, in the room.
[[nodiscard]] UsdMotion walk_motion(const std::shared_ptr<const motion::Stage>& stage,
                                    const std::shared_ptr<const motion::FrameCache>& cache,
                                    bool with_body);

// Takes the text of the file bit by bit; false stops the export.
using TextSink = std::function<bool(std::string_view)>;
// Told how much is done, 0 to 1; false stops the export.
using ExportProgress = std::function<bool(double)>;

// Same input, same text. False with `error` set to a "usd.error.*" key: no garment, a frame that
// cannot be read or has a point that is not a number, or a sink or progress that said stop.
[[nodiscard]] bool export_usda(const pattern::Project& project, const sim::Model& model,
                               const UsdMotion& motion, const UsdOptions& options,
                               const Files& files, const TextSink& sink,
                               const ExportProgress& progress, Message& error);

struct UsdImage {
    std::string file; // its name in the project's files
    std::string name; // its name in the folder at image_path
};
// The images the file refers to, for the caller to write beside it.
[[nodiscard]] std::vector<UsdImage> usd_images(const pattern::Project& project,
                                               const sim::Model& model);

// Writes the file at `path`, over any there is, and its images in a folder beside it, named after
// it with "_images" (options.image_path is not used). A file that was not finished is removed.
[[nodiscard]] bool save_usda(const std::string& path, const pattern::Project& project,
                             const sim::Model& model, const UsdMotion& motion, UsdOptions options,
                             const Files& files, const ExportProgress& progress, Message& error);

} // namespace fuail::cloth

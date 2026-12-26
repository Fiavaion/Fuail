// fuail-cli: headless command-line runner (FR-APP-09). It opens and saves project files, lists
// the edit commands with their schemas and runs scripts of them (FR-APP-10), and lists and checks
// fabrics (FR-FAB-03, FR-FAB-06), exports the garment mesh as OBJ (FR-EXP-01), and drapes a project
// on the GPU solver or the CPU one (FR-SIM-02, FR-SIM-08, FR-SIM-11). Every message comes from the
// string tables (D17);
// --lang switches them (FR-APP-03).
#include <fuail/core/assist.hpp>
#include <fuail/core/cloth.hpp>
#include <fuail/core/commands.hpp>
#include <fuail/core/container.hpp>
#include <fuail/core/digitise.hpp>
#include <fuail/core/dxf.hpp>
#include <fuail/core/fabric.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/image.hpp>
#include <fuail/core/mesh.hpp>
#include <fuail/core/obj.hpp>
#include <fuail/core/paths.hpp>
#include <fuail/core/pattern_import.hpp>
#include <fuail/core/pattern_pdf.hpp>
#include <fuail/core/product.hpp>
#include <fuail/core/runway.hpp>
#include <fuail/core/sewing.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/svg.hpp>
#include <fuail/core/usd.hpp>
#include <fuail/core/uuid.hpp>
#include <fuail/render/gpu.hpp>
#include <fuail/sim/gpu_solver.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

using fuail::Message;
using fuail::path_text;
using fuail::to_path;
using fuail::i18n::Translator;
namespace pattern = fuail::pattern;

// A command-line mistake, reported once all arguments are read so --lang applies to it.
struct UsageError {
    std::string_view key;
    std::string_view placeholder;
    std::string_view value;
};

struct Options {
    bool help = false;
    bool version = false;
    bool force = false;
    bool weld = false;
    bool thick = false;
    std::vector<std::string_view> words; // the command and its positional arguments
    std::optional<std::string_view> in;
    std::optional<std::string_view> out;
    std::optional<std::string_view> distance;
    std::optional<std::string_view> scale;
    std::optional<std::string_view> kinds;
    std::optional<std::string_view> pages;
    std::optional<std::string_view> units;
    std::optional<std::string_view> frames;
    std::optional<std::string_view> quality;
    std::optional<std::string_view> solver;
    std::optional<std::string_view> export_obj;
    std::optional<std::string_view> export_usd;
    std::optional<std::string_view> target; // --for
    std::optional<std::string_view> export_glb;
    std::optional<std::string_view> walk;
    std::optional<std::string_view> paper;
    std::optional<std::string_view> line;
    std::optional<std::string_view> dpi;
};

// What --kinds and --pages choose from a PDF; kinds count from 1.
struct PdfOptions {
    std::vector<std::size_t> kinds; // empty: the usual ones
    std::optional<fuail::io::pdf::Pages> pages;
    fuail::io::pdf::Grid grid;
};

// simulate: frames of 1/30 s, 90 (3 s) unless --frames says otherwise.
constexpr int default_frames = 90;
constexpr int max_frames = 1'000'000;
constexpr float frame_s = 1.0F / 30.0F;

void print_help(const Translator& tr, std::string_view program) {
    const auto row = [&tr](std::string_view left, std::string_view key) {
        std::cout << "  " << left << std::string(left.size() < 34 ? 34 - left.size() : 1, ' ')
                  << tr.get(key) << '\n';
    };
    std::cout << tr.format("cli.description", {{"product", fuail::product::display_name}}) << "\n\n"
              << tr.format("cli.usage", {{"program", program}}) << "\n\n"
              << tr.get("cli.commands") << '\n';
    const std::string project(tr.get("cli.arg.project"));
    const std::string script(tr.get("cli.arg.script"));
    const std::string source(tr.get("cli.arg.pattern"));
    const std::string svg(tr.get("cli.arg.svg"));
    const std::string fabric(tr.get("cli.arg.fabric"));
    const std::string obj(tr.get("cli.arg.obj"));
    const std::string glb(tr.get("cli.arg.glb"));
    const std::string usd(tr.get("cli.arg.usd"));
    row("commands", "cli.command.commands");
    row("new " + project, "cli.command.new");
    row("info " + project, "cli.command.info");
    row("mesh " + project + " [--distance <mm>]", "cli.command.mesh");
    row("run " + script + " --out " + project + " [--in " + project + "]", "cli.command.run");
    row("import " + source + " --out " + project + " [--in " + project + "] [--scale <factor>]" +
            " [--kinds <N,...>] [--pages joined|apart|[down:]<columns>[,<first>[,<mm>[,<mm>]]]]",
        "cli.command.import");
    row("trace " + std::string(tr.get("cli.arg.photo")) + " --out " + project + " [--in " +
            project + "] [--line <mm> | --dpi <N>]",
        "cli.command.trace");
    row("photo-sheet a4|a3|corners --out " + std::string(tr.get("cli.arg.pdf")),
        "cli.command.photo_sheet");
    row("swatch-template --out " + std::string(tr.get("cli.arg.pdf")),
        "cli.command.swatch_template");
    row("drape-photo " + std::string(tr.get("cli.arg.setup")) + " --out " + fabric,
        "cli.command.drape_photo");
    row("export-svg " + project + " --out " + svg, "cli.command.export_svg");
    row("export-dxf " + project + " --out " + std::string(tr.get("cli.arg.dxf")),
        "cli.command.export_dxf");
    row("export-pdf " + project + " --out " + std::string(tr.get("cli.arg.pdf")) +
            " [--paper a4|a3|<mm>]",
        "cli.command.export_pdf");
    row("export-obj " + project + " --out " + obj +
            " [--distance <mm>] [--units mm|cm|m] [--weld] [--thick]",
        "cli.command.export_obj");
    row("simulate " + project +
            " [--frames <N>] [--quality draft|normal|fine] [--solver auto|cpu]" +
            " [--export-obj " + obj + " [--units mm|cm|m] [--weld]] [--export-glb " + glb +
            "] [--export-usd " + usd + "] [--for blender|maya|unreal|unity] [--thick] [--walk " +
            std::string(tr.get("cli.arg.walk")) + "]",
        "cli.command.simulate");
    row("fabrics", "cli.command.fabrics");
    row("fabric-check " + fabric, "cli.command.fabric_check");
    std::cout << '\n' << tr.get("cli.options") << '\n';
    row("--distance <mm>", "cli.option.distance");
    row("--export-obj " + obj, "cli.option.export_obj");
    row("--export-glb " + glb, "cli.option.export_glb");
    row("--export-usd " + usd, "cli.option.export_usd");
    row("--for blender|maya|unreal|unity", "cli.option.for");
    row("--walk " + std::string(tr.get("cli.arg.walk")), "cli.option.walk");
    std::cout << "  --frames <N>" << std::string(22, ' ')
              << tr.format("cli.option.frames", {{"default", std::to_string(default_frames)}})
              << '\n';
    row("--quality draft|normal|fine", "cli.option.quality");
    row("--solver auto|cpu", "cli.option.solver");
    row("--force", "cli.option.force");
    row("--line <mm>", "cli.option.line");
    row("--dpi <N>", "cli.option.dpi");
    row("--scale <factor>", "cli.option.scale");
    row("--kinds <N,...>", "cli.option.kinds");
    row("--pages <layout>", "cli.option.pages");
    row("--units mm|cm|m", "cli.option.units");
    row("--weld", "cli.option.weld");
    row("--thick", "cli.option.thick");
    row("--help", "cli.option.help");
    row("--version", "cli.option.version");
    std::cout << "  --lang en|ga" << std::string(22, ' ')
              << tr.format("cli.option.lang",
                           {{"english", tr.get("language.en")}, {"irish", tr.get("language.ga")}})
              << '\n';
}

std::optional<std::vector<std::uint8_t>> read_file(const std::string& path) {
    std::ifstream in(to_path(path), std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                                    std::istreambuf_iterator<char>());
    if (in.bad()) {
        return std::nullopt;
    }
    return bytes;
}

// Scripts nested deeper than this are refused before anything walks them recursively.
constexpr std::size_t max_script_depth = 64;

// The deepest nesting of arrays and objects in JSON text, skipping strings.
std::size_t json_depth(std::span<const std::uint8_t> text) {
    std::size_t depth = 0;
    std::size_t deepest = 0;
    bool in_string = false;
    bool escaped = false;
    for (const std::uint8_t c : text) {
        if (in_string) {
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                in_string = false;
            }
        } else if (c == '"') {
            in_string = true;
        } else if (c == '[' || c == '{') {
            deepest = std::max(deepest, ++depth);
        } else if ((c == ']' || c == '}') && depth > 0) {
            --depth;
        }
    }
    return deepest;
}

// Writes beside the target and renames over it, so a failure never leaves a half-written file.
bool write_file(const std::string& path, const std::vector<std::uint8_t>& bytes) {
    const std::filesystem::path target = to_path(path);
    std::filesystem::path partial = target;
    partial += ".partial";
    {
        std::ofstream out(partial, std::ios::binary); // out without app truncates
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
        if (!out.flush()) {
            std::error_code ignored;
            std::filesystem::remove(partial, ignored);
            return false;
        }
    }
    std::error_code error;
    std::filesystem::rename(partial, target, error);
    if (error) {
        std::filesystem::remove(partial, error);
        return false;
    }
    return true;
}

class Cli {
public:
    explicit Cli(const Translator& tr) : tr_(tr) {}

    int fail(std::string_view key, std::initializer_list<fuail::i18n::Arg> args) const {
        std::cerr << tr_.format(key, args) << '\n';
        return 1;
    }
    int fail(const Message& m) const {
        std::cerr << tr_.format(m) << '\n';
        return 1;
    }

    std::optional<pattern::ProjectFile> open(const std::string& path, int& status) const {
        const std::optional<std::vector<std::uint8_t>> bytes = read_file(path);
        if (!bytes) {
            status = fail("cli.error.read", {{"path", path}});
            return std::nullopt;
        }
        Message error;
        std::optional<pattern::ProjectFile> file = pattern::read_container(*bytes, error);
        if (!file) {
            status = fail("cli.error.file", {{"path", path}, {"reason", tr_.format(error)}});
        }
        return file;
    }

    // Refuses to replace an existing file unless --force was given or it is the input itself.
    [[nodiscard]] bool may_write(const std::string& path, const std::optional<std::string>& in,
                                 bool force) const {
        std::error_code error;
        const std::filesystem::path target = to_path(path);
        if (force || !std::filesystem::exists(target, error)) {
            return true;
        }
        if (in && std::filesystem::equivalent(to_path(*in), target, error)) {
            return true;
        }
        fail("cli.error.exists", {{"path", path}});
        return false;
    }

    // Writes the project; reports a failure but not success, which each command words itself.
    int save(const std::string& path, const pattern::ProjectFile& file) const {
        Message error;
        const std::optional<std::vector<std::uint8_t>> bytes =
            pattern::write_container(file, error);
        if (!bytes) {
            return fail(error);
        }
        if (!write_file(path, *bytes)) {
            return fail("cli.error.write", {{"path", path}});
        }
        return 0;
    }

    int create(const std::string& path, bool force) const {
        if (!may_write(path, std::nullopt, force)) {
            return 1;
        }
        return saved(path, save(path, {}), 0);
    }

    static int list_commands() {
        nlohmann::json list = nlohmann::json::array();
        for (const pattern::CommandInfo& c : pattern::list_commands()) {
            list.push_back({{"name", c.name}, {"arguments", nlohmann::json::parse(c.schema_json)}});
        }
        std::cout << list.dump(2) << '\n';
        return 0;
    }

    int info(const std::string& path) const {
        int status = 0;
        const std::optional<pattern::ProjectFile> file = open(path, status);
        if (!file) {
            return status;
        }
        const pattern::Project& p = file->project;
        std::cout << tr_.format("cli.info.project",
                                {{"path", path},
                                 {"pieces", std::to_string(p.pieces.size())},
                                 {"backgrounds", std::to_string(p.backgrounds.size())}})
                  << '\n';
        for (const pattern::Piece& piece : p.pieces) {
            std::cout << tr_.format("cli.info.piece",
                                    {{"name", piece.name},
                                     {"quantity", std::to_string(piece.quantity)},
                                     {"points", std::to_string(piece.outline.size())},
                                     {"area", fixed(pattern::signed_area(piece.outline))},
                                     {"length", fixed(pattern::loop_length(piece.outline))}})
                      << '\n';
        }
        // Each seam's sewn lengths, their difference and whether it is twisted (FR-SEW-04).
        for (const pattern::Seam& seam : p.seams) {
            const std::optional<pattern::SeamMeasure> m = pattern::measure_seam(p, seam);
            if (!m) {
                continue; // open() validated the project, so every seam measures
            }
            std::cout << tr_.format(m->twisted ? "cli.info.seam_twisted" : "cli.info.seam",
                                    {{"id", seam.id.to_string()},
                                     {"a", fixed(m->length_a)},
                                     {"b", fixed(m->length_b)},
                                     {"mismatch", fixed(m->mismatch)}})
                      << '\n';
            // Walked: where the notches of the two sides meet (FR-PAT-09).
            for (const pattern::WalkedNotch& w : pattern::walk_seam(p, seam)) {
                std::cout << tr_.format("cli.info.notch", {{"a", w.a ? fixed(*w.a) : "-"},
                                                           {"b", w.b ? fixed(*w.b) : "-"}})
                          << '\n';
            }
        }
        return 0;
    }

    // Meshes every piece along its seams and darts (FR-SIM-01) and reports each mesh's size and
    // triangle quality, and how many vertex pairs the seams and darts got.
    int mesh(const std::string& path, double distance) const {
        int status = 0;
        const std::optional<pattern::ProjectFile> file = open(path, status);
        if (!file) {
            return status;
        }
        fuail::mesh::MeshSettings settings;
        settings.particle_distance_mm = distance;
        Message error;
        const auto meshed = fuail::mesh::mesh_project(file->project, settings, error);
        if (!meshed) {
            return fail("cli.error.file", {{"path", path}, {"reason", tr_.format(error)}});
        }
        std::cout << tr_.format("cli.mesh.project", {{"path", path}, {"distance", fixed(distance)}})
                  << '\n';
        const auto pairs = [](const std::vector<fuail::mesh::SewnPairs>& list) {
            std::size_t n = 0;
            for (const fuail::mesh::SewnPairs& sewn : list) {
                n += sewn.pairs.size();
            }
            return std::to_string(n);
        };
        std::cout << tr_.format("cli.mesh.pairs", {{"seams", std::to_string(meshed->seams.size())},
                                                   {"pairs", pairs(meshed->seams)},
                                                   {"darts", std::to_string(meshed->darts.size())},
                                                   {"dart_pairs", pairs(meshed->darts)}})
                  << '\n';
        for (std::size_t i = 0; i < meshed->pieces.size(); ++i) {
            const fuail::mesh::PieceMesh& m = meshed->pieces[i];
            const std::string& name = file->project.pieces[i].name;
            double smallest = 180.0;
            std::size_t good = 0;
            for (const auto& t : m.triangles) {
                const double angle =
                    smallest_angle(m.positions[t[0]], m.positions[t[1]], m.positions[t[2]]);
                smallest = std::min(smallest, angle);
                good += angle >= 25.0 ? 1U : 0U;
            }
            const double share = m.triangles.empty() ? 100.0
                                                     : 100.0 * static_cast<double>(good) /
                                                           static_cast<double>(m.triangles.size());
            std::cout << tr_.format("cli.mesh.piece",
                                    {{"name", name},
                                     {"vertices", std::to_string(m.positions.size())},
                                     {"triangles", std::to_string(m.triangles.size())},
                                     {"angle", fixed(smallest)},
                                     {"share", fixed(share)}})
                      << '\n';
            for (const Message& w : m.warnings) {
                std::cout << tr_.format("cli.mesh.warning",
                                        {{"name", name}, {"warning", tr_.format(w)}})
                          << '\n';
            }
        }
        return 0;
    }

    int run_script(const std::string& script_path, const std::optional<std::string>& in,
                   const std::string& out, bool force) const {
        if (!may_write(out, in, force)) {
            return 1;
        }
        pattern::ProjectFile file;
        if (in) {
            int status = 0;
            std::optional<pattern::ProjectFile> opened = open(*in, status);
            if (!opened) {
                return status;
            }
            file = std::move(*opened);
        }
        const std::optional<std::vector<std::uint8_t>> text = read_file(script_path);
        if (!text) {
            return fail("cli.error.read", {{"path", script_path}});
        }
        if (json_depth(*text) > max_script_depth) {
            return fail("cli.error.nesting",
                        {{"path", script_path}, {"depth", std::to_string(max_script_depth)}});
        }
        const nlohmann::json script =
            nlohmann::json::parse(text->begin(), text->end(), nullptr, false);
        if (!script.is_array()) {
            return fail("cli.error.script", {{"path", script_path}});
        }
        pattern::Document doc(file.project);
        for (std::size_t i = 0; i < script.size(); ++i) {
            const nlohmann::json& step = script[i];
            if (!step.is_object() || !step.contains("command") || !step["command"].is_string() ||
                step.size() != (step.contains("args") ? 2U : 1U)) {
                return fail("cli.error.script", {{"path", script_path}});
            }
            const std::string name = step["command"].get<std::string>();
            const std::string args = step.contains("args") ? step["args"].dump() : "{}";
            if (const std::optional<Message> error = doc.run(name, args)) {
                return fail("cli.error.step", {{"step", std::to_string(i + 1)},
                                               {"command", name},
                                               {"reason", tr_.format(*error)}});
            }
        }
        file.project = doc.project();
        return saved(out, save(out, file), script.size());
    }

    // Reads a PDF pattern (FR-IMP-04) with the choices of --kinds and --pages, and lists the kinds
    // of line in it, so that one size can be chosen.
    std::optional<fuail::io::PatternImport> read_pdf(std::string_view bytes, const PdfOptions& pdf,
                                                     fuail::UuidSource& ids, Message& error) const {
        namespace io = fuail::io;
        const std::optional<io::pdf::Drawing> drawing = io::pdf::read(bytes, error);
        if (!drawing) {
            return std::nullopt;
        }
        io::pdf::Choice choice = io::pdf::usual_choice(*drawing);
        if (pdf.pages) {
            choice.pages = *pdf.pages;
            choice.grid = pdf.grid;
        }
        if (!pdf.kinds.empty()) {
            choice.kinds.assign(drawing->kinds.size(), false);
            for (const std::size_t kind : pdf.kinds) {
                if (kind > drawing->kinds.size()) {
                    error = {"cli.error.kinds", {{"value", std::to_string(kind)}}};
                    return std::nullopt;
                }
                choice.kinds[kind - 1] = true;
            }
        }
        for (std::size_t i = 0; i < drawing->kinds.size(); ++i) {
            std::cout << tr_.format(choice.kinds[i] ? "cli.import.kind_used" : "cli.import.kind",
                                    {{"number", std::to_string(i + 1)},
                                     {"kind", io::pdf::describe(drawing->kinds[i], tr_)}})
                      << '\n';
        }
        return io::import_pdf(*drawing, choice, ids, error, tr_.language());
    }

    // Imports a pattern file's pieces into a new or existing project (FR-IMP-01, 02, 04 and 06).
    // The scale used is reported; --scale multiplies it, which is the command-line form of the
    // scale confirmation step.
    int import_pattern(const std::string& source, const std::optional<std::string>& in,
                       const std::string& out, std::optional<double> scale, const PdfOptions& pdf,
                       bool force) const {
        if (!may_write(out, in, force)) {
            return 1;
        }
        pattern::ProjectFile file;
        if (in) {
            int status = 0;
            std::optional<pattern::ProjectFile> opened = open(*in, status);
            if (!opened) {
                return status;
            }
            file = std::move(*opened);
        }
        const std::optional<std::vector<std::uint8_t>> bytes = read_file(source);
        if (!bytes) {
            return fail("cli.error.read", {{"path", source}});
        }
        fuail::UuidSource ids;
        Message error;
        const std::string_view text{reinterpret_cast<const char*>(bytes->data()), bytes->size()};
        std::optional<fuail::io::PatternImport> read =
            fuail::io::is_pdf(source)
                ? read_pdf(text, pdf, ids, error)
                : fuail::io::import_pattern(source, text, ids, error, tr_.language());
        if (!read) {
            return fail("cli.error.file", {{"path", source}, {"reason", tr_.format(error)}});
        }
        std::vector<pattern::Piece>& pieces = read->pieces;
        if (scale) {
            fuail::io::rescale(pieces, *scale);
            read->mm_per_unit *= *scale;
        }
        const std::size_t count = pieces.size();
        file.project.pieces.insert(file.project.pieces.end(),
                                   std::make_move_iterator(pieces.begin()),
                                   std::make_move_iterator(pieces.end()));
        file.project.seams.insert(file.project.seams.end(),
                                  std::make_move_iterator(read->seams.begin()),
                                  std::make_move_iterator(read->seams.end()));
        if (const int status = save(out, file); status != 0) {
            return status;
        }
        for (const Message& w : read->warnings) {
            std::cout << tr_.format("cli.import.warning", {{"warning", tr_.format(w)}}) << '\n';
        }
        std::cout << tr_.format("cli.import.result",
                                {{"path", source}, {"out", out}, {"pieces", std::to_string(count)}})
                  << '\n'
                  << tr_.format(read->scale_from_file || scale ? "cli.import.scale"
                                                               : "cli.import.scale_assumed",
                                {{"scale", precise(read->mm_per_unit)}})
                  << '\n';
        return 0;
    }

    // Traces the paper in a photo beside a printed sheet, whose check line measures `line_mm`, or
    // in a flat scan of so many dots per inch (FR-IMP-03, FR-IMP-05).
    int trace(const std::string& photo, const std::optional<std::string>& in,
              const std::string& out, double line_mm, std::optional<double> dpi, bool force) const {
        if (!may_write(out, in, force)) {
            return 1;
        }
        pattern::ProjectFile file;
        if (in) {
            int status = 0;
            std::optional<pattern::ProjectFile> opened = open(*in, status);
            if (!opened) {
                return status;
            }
            file = std::move(*opened);
        }
        const std::optional<std::vector<std::uint8_t>> bytes = read_file(photo);
        if (!bytes) {
            return fail("cli.error.read", {{"path", photo}});
        }
        std::optional<fuail::Image> image = fuail::io::decode_png(*bytes);
        if (!image) {
            return fail("cli.error.picture", {{"path", photo}});
        }
        Message error;
        constexpr double mm_per_inch = 25.4;
        const std::optional<fuail::digitise::FlatPicture> flat =
            dpi ? fuail::digitise::flat_scan(std::move(*image), mm_per_inch / *dpi)
                : fuail::digitise::flatten_photo(*image, line_mm, error);
        fuail::UuidSource ids;
        fuail::digitise::PaperPieces paper;
        if (flat) {
            paper = fuail::digitise::paper_pieces(*flat, ids, error, tr_.language(),
                                                  file.project.pieces.size() + 1);
        }
        if (paper.pieces.empty()) {
            return fail("cli.error.file", {{"path", photo}, {"reason", tr_.format(error)}});
        }
        const std::size_t count = paper.pieces.size();
        file.project.pieces.insert(file.project.pieces.end(), paper.pieces.begin(),
                                   paper.pieces.end());
        if (const int status = save(out, file); status != 0) {
            return status;
        }
        std::cout << tr_.format("cli.import.result",
                                {{"path", photo}, {"out", out}, {"pieces", std::to_string(count)}})
                  << '\n';
        for (std::size_t i = 0; i < count; ++i) {
            std::cout << tr_.format("cli.trace.piece", {{"name", paper.pieces[i].name},
                                                        {"error", fixed(paper.error_mm[i])}})
                      << '\n';
        }
        for (const Message& w : paper.warnings) {
            std::cout << tr_.format("cli.import.warning", {{"warning", tr_.format(w)}}) << '\n';
        }
        return 0;
    }

    // Finds the bending stiffness of a swatch from a photo of its drape (FR-AI-01) and writes the
    // fabric. `path` is a JSON file that says what was measured by hand (docs/formats/fabric.md).
    int drape_photo(const std::string& path, const std::string& out, bool force) const {
        namespace assist = fuail::assist;
        using nlohmann::json;
        if (!may_write(out, std::nullopt, force)) {
            return 1;
        }
        const std::optional<std::vector<std::uint8_t>> bytes = read_file(path);
        if (!bytes) {
            return fail("cli.error.read", {{"path", path}});
        }
        std::string photo;
        std::string preset;
        std::string date;
        std::string swatch;
        double line_mm = fuail::digitise::check_line_mm;
        double weight_g = 0.0;
        double thickness_mm = 0.0;
        assist::Support support;
        std::array<fuail::pattern::Vec2, 2> mark;
        try {
            const json setup = json_depth(*bytes) > max_script_depth
                                   ? json()
                                   : json::parse(bytes->begin(), bytes->end());
            photo = setup.at("photo").get<std::string>();
            preset = setup.at("preset").get<std::string>();
            date = setup.at("date").get<std::string>();
            swatch = setup.at("swatch").get<std::string>();
            line_mm = setup.value("line_mm", line_mm);
            weight_g = setup.at("swatch_weight_g").get<double>();
            thickness_mm = setup.at("thickness_mm").get<double>();
            support.diameter_mm = setup.at("support_diameter_mm").get<double>();
            support.height_mm = setup.at("support_height_mm").get<double>();
            for (std::size_t i = 0; i < 2; ++i) {
                mark[i] = {setup.at("grain_mark").at(i).at(0).get<double>(),
                           setup.at("grain_mark").at(i).at(1).get<double>()};
            }
        } catch (const json::exception&) {
            return fail("cli.error.drape_setup", {{"path", path}});
        }
        const fuail::fabric::Preset* const base = fuail::fabric::find_preset(preset);
        if (base == nullptr) {
            return fail("cli.error.preset", {{"value", preset}});
        }
        // Beside the file that names it.
        const std::string photo_path = path_text(to_path(path).parent_path() / to_path(photo));
        const std::optional<std::vector<std::uint8_t>> png = read_file(photo_path);
        if (!png) {
            return fail("cli.error.read", {{"path", photo_path}});
        }
        const std::optional<fuail::Image> image = fuail::io::decode_png(*png);
        if (!image) {
            return fail("cli.error.picture", {{"path", photo_path}});
        }
        fuail::fabric::Fabric fabric = base->fabric;
        fabric.name = swatch;
        fabric.parameters.density_g_m2 = assist::density_of_swatch(weight_g);
        fabric.parameters.thickness_mm = thickness_mm;
        Message error;
        const auto refuse = [&] {
            return fail("cli.error.file", {{"path", photo_path}, {"reason", tr_.format(error)}});
        };
        const std::optional<fuail::digitise::FlatPicture> flat =
            fuail::digitise::flatten_photo(*image, line_mm, error);
        if (!flat) {
            return refuse();
        }
        for (fuail::pattern::Vec2& p : mark) { // from the photo's pixels to the table
            p = flat->camera ? flat->camera->table_point(p).value_or(fuail::pattern::Vec2{})
                             : fuail::pattern::Vec2{};
        }
        const std::optional<assist::DrapedSwatch> draped =
            assist::find_swatch(*flat, mark, support, error);
        const std::optional<assist::BendingEstimate> bending =
            draped ? assist::estimate_bending(*draped, fabric.parameters, error) : std::nullopt;
        if (!bending) {
            return refuse();
        }
        fabric.parameters.bending_bias_un_m.reset();
        fabric.measured["density_g_m2"] = {date, swatch, std::nullopt};
        fabric.measured["thickness_mm"] = {date, swatch, std::nullopt};
        for (const auto& [key, field, band] :
             {std::tuple{"bending_warp_un_m", &fuail::fabric::Parameters::bending_warp_un_m,
                         &bending->warp},
              std::tuple{"bending_weft_un_m", &fuail::fabric::Parameters::bending_weft_un_m,
                         &bending->weft}}) {
            fabric.parameters.*field = band->value;
            fabric.measured[key] = {date, swatch,
                                    fuail::fabric::PhotoEvidence{.image = {},
                                                                 .misfit_mm = bending->misfit_mm,
                                                                 .low = band->low,
                                                                 .high = band->high}};
        }
        if (const std::optional<Message> problem =
                fuail::fabric::validate(fabric, "fabric", "fabric")) {
            error = *problem;
            return fail("cli.error.file", {{"path", path}, {"reason", tr_.format(error)}});
        }
        const std::string text = fuail::fabric::to_fufab(fabric);
        if (!write_file(out, {text.begin(), text.end()})) {
            return fail("cli.error.write", {{"path", out}});
        }
        for (const auto& [key, band] : {std::pair{"app.fabric.photo.warp", &bending->warp},
                                        std::pair{"app.fabric.photo.weft", &bending->weft}}) {
            std::cout << tr_.format(key, {{"value", fixed(band->value)},
                                          {"low", fixed(band->low)},
                                          {"high", fixed(band->high)}})
                      << '\n';
        }
        std::cout << tr_.format("cli.wrote", {{"path", out}}) << '\n';
        return 0;
    }

    // The template to cut that swatch by.
    int swatch_template(const std::string& out, bool force) const {
        if (!may_write(out, std::nullopt, force)) {
            return 1;
        }
        const std::string name(tr_.get("assist.template.name"));
        Message error;
        const std::optional<fuail::io::PatternPdf> pdf =
            fuail::io::export_pattern_pdf(fuail::assist::swatch_template(name),
                                          {.title = name, .language = tr_.language()}, error);
        if (!pdf || !write_file(out, {pdf->bytes.begin(), pdf->bytes.end()})) {
            return fail("cli.error.write", {{"path", out}});
        }
        std::cout << tr_.format("cli.wrote", {{"path", out}}) << '\n';
        return 0;
    }

    // Writes the sheet that goes beside the paper in a photo (PRD 4.2.1).
    int photo_sheet(std::string_view name, const std::string& out, bool force) const {
        using fuail::digitise::Sheet;
        const std::optional<Sheet> sheet = name == "a4"        ? std::optional(Sheet::a4)
                                           : name == "a3"      ? std::optional(Sheet::a3)
                                           : name == "corners" ? std::optional(Sheet::corners)
                                                               : std::nullopt;
        if (!sheet) {
            return fail("cli.error.sheet", {{"value", name}});
        }
        if (!may_write(out, std::nullopt, force)) {
            return 1;
        }
        const std::string pdf = fuail::digitise::sheet_pdf(*sheet, tr_.language());
        if (!write_file(out, {pdf.begin(), pdf.end()})) {
            return fail("cli.error.write", {{"path", out}});
        }
        std::cout << tr_.format("cli.wrote", {{"path", out}}) << '\n';
        return 0;
    }

    // Writes a project's pieces as `format`: an SVG in millimetres (FR-EXP-05), DXF-AAMA
    // (FR-EXP-06), or the paper pattern as a PDF (FR-EXP-05).
    int export_pattern(std::string_view format, const std::string& path, const std::string& out,
                       fuail::io::PatternPdfOptions options, bool force) const {
        if (!may_write(out, std::nullopt, force)) {
            return 1;
        }
        int status = 0;
        const std::optional<pattern::ProjectFile> file = open(path, status);
        if (!file) {
            return status;
        }
        std::string text;
        std::size_t pages = 0;
        if (format == "export-pdf") {
            options.title = path_text(to_path(path).stem());
            options.language = tr_.language();
            Message error;
            std::optional<fuail::io::PatternPdf> pdf =
                fuail::io::export_pattern_pdf(file->project, options, error);
            if (!pdf) {
                return fail("cli.error.file", {{"path", path}, {"reason", tr_.format(error)}});
            }
            text = std::move(pdf->bytes);
            pages = pdf->pages;
        } else {
            text = format == "export-dxf" ? pattern::export_dxf(file->project)
                                          : fuail::io::export_svg(file->project);
        }
        if (!write_file(out, std::vector<std::uint8_t>(text.begin(), text.end()))) {
            return fail("cli.error.write", {{"path", out}});
        }
        std::cout << tr_.format(pages > 0 ? "cli.exported_pdf" : "cli.exported",
                                {{"path", out},
                                 {"pieces", std::to_string(file->project.pieces.size())},
                                 {"pages", std::to_string(pages)}})
                  << '\n';
        return 0;
    }

    // Meshes the project and writes it, laid flat as arranged, as an OBJ file (FR-EXP-01).
    int export_mesh(const std::string& path, const std::string& out, double distance,
                    const fuail::io::ObjOptions& options, bool force) const {
        if (!may_write(out, std::nullopt, force)) {
            return 1;
        }
        int status = 0;
        const std::optional<pattern::ProjectFile> file = open(path, status);
        if (!file) {
            return status;
        }
        fuail::mesh::MeshSettings settings;
        settings.particle_distance_mm = distance;
        Message error;
        const auto meshed = fuail::mesh::mesh_project(file->project, settings, error);
        if (!meshed) {
            return fail("cli.error.file", {{"path", path}, {"reason", tr_.format(error)}});
        }
        return write_obj(path, out, file->project, *meshed, fuail::io::flat_positions(*meshed),
                         options);
    }

    // Drapes the project (FR-APP-09): meshes it at its quality's particle distance, or the
    // project's override, builds it (ADR 0005) and steps `frames` frames of 1/30 s on the
    // project's body (FR-SIM-03), with its simulation settings (FR-SIM-02, FR-SIM-08), after
    // pulling the garment out of the body (FR-SIM-05); `quality` and `solver_choice` replace the
    // project's own. Reports how many points the pull-out moved, progress once per simulated
    // second, a summary and the garment's least distance to the body, and writes the draped
    // garment as OBJ in world axes (FR-EXP-01) as .glb (FR-EXP-02) and as .usda (FR-EXP-03) to the
    // paths given. Then, with a `walk_path`, takes it through the project's walk (FR-MOT-06) into
    // that file.
    int simulate(const std::string& path, int frames, std::optional<pattern::Quality> quality,
                 std::optional<pattern::SolverChoice> solver_choice,
                 const std::optional<std::string>& obj_path, fuail::io::ObjOptions options,
                 const std::optional<std::string>& glb_path,
                 const std::optional<std::string>& usd_path, const fuail::cloth::UsdOptions& usd,
                 const std::optional<std::string>& walk_path, bool force) const {
        for (const std::optional<std::string>* out :
             {&obj_path, &glb_path, &usd_path, &walk_path}) {
            if (*out && !may_write(**out, std::nullopt, force)) {
                return 1;
            }
        }
        int status = 0;
        const std::optional<pattern::ProjectFile> file = open(path, status);
        if (!file) {
            return status;
        }
        const pattern::Project& project = file->project;
        pattern::Simulation settings = project.scene.simulation;
        if (quality) {
            settings.quality = *quality;
        }
        if (solver_choice) {
            settings.solver = *solver_choice;
        }
        const fuail::sim::QualityPreset preset = fuail::sim::simulation_settings(settings);
        fuail::mesh::MeshSettings mesh_settings;
        mesh_settings.particle_distance_mm = preset.particle_distance_mm;
        Message error;
        const auto meshed = fuail::mesh::mesh_project(project, mesh_settings, error);
        if (!meshed) {
            return fail("cli.error.file", {{"path", path}, {"reason", tr_.format(error)}});
        }
        const auto model = fuail::sim::build_simulation(project, *meshed, error);
        if (!model) {
            return fail("cli.error.file", {{"path", path}, {"reason", tr_.format(error)}});
        }
        // The body to drape on (FR-SIM-03): the built-in one or the project's mesh.
        const auto body = fuail::sim::scene_colliders(project.scene.body, file->files, error);
        if (!body) {
            return fail("cli.error.file", {{"path", path}, {"reason", tr_.format(error)}});
        }
        // auto drapes on a hardware adapter's GPU solver when one starts, otherwise on the CPU
        // solver with the reason (FR-SIM-11). The device outlives the solver.
        fuail::render::Gpu gpu;
        wgpu::Device device;
        if (settings.solver == pattern::SolverChoice::automatic) {
            std::string unused;
            fuail::render::GpuOptions gpu_options;
            gpu_options.shader_cache = fuail::render::user_shader_cache();
            if (gpu.init(gpu_options, unused) == fuail::render::GpuStatus::ok) {
                device = gpu.solver_device();
            }
        }
        const fuail::sim::SolverSelection selection =
            fuail::sim::select_solver(settings.solver, device, *model);
        const std::unique_ptr<fuail::sim::ISolver>& solver = selection.solver;
        if (!selection.notice.empty()) {
            std::cout << tr_.format(selection.notice) << '\n';
        }
        solver->setColliders(*body);
        const std::string quality_name(
            tr_.get(std::string("cli.simulate.quality.") +
                    (settings.quality == pattern::Quality::draft
                         ? "draft"
                         : (settings.quality == pattern::Quality::fine ? "fine" : "normal"))));
        std::cout << tr_.format(selection.gpu ? "cli.simulate.start_gpu" : "cli.simulate.start",
                                {{"path", path},
                                 {"pieces", std::to_string(meshed->pieces.size())},
                                 {"vertices", std::to_string(model->mesh.positions.size())},
                                 {"distance", fixed(preset.particle_distance_mm)},
                                 {"quality", quality_name},
                                 {"threads", std::to_string(solver->stats().threads)},
                                 {"adapter", gpu.adapter_name()}})
                  << '\n';
        // A fresh start (FR-SIM-05, ADR 0008): the garment is first pulled out of the body, in
        // order, layer over layer.
        const fuail::sim::BodyDistance distance(*body->body);
        std::vector<fuail::sim::Vec3f> x(model->mesh.positions.size());
        solver->readPositions(x);
        const std::size_t pulled =
            fuail::sim::pull_out_of_body(distance, *model, preset.step.min_contact_distance, x);
        if (pulled > 0) {
            solver->writePositions(x);
        }
        std::cout << tr_.format("cli.simulate.pulled", {{"vertices", std::to_string(pulled)}})
                  << '\n';
        const auto started = std::chrono::steady_clock::now();
        for (int f = 1; f <= frames; ++f) {
            solver->step(frame_s, preset.step);
            if (f % 30 == 0 || f == frames) {
                const fuail::sim::SolverStats stats = solver->stats();
                std::cout << tr_.format("cli.simulate.progress",
                                        {{"frame", std::to_string(f)},
                                         {"frames", std::to_string(frames)},
                                         {"seconds", fixed(stats.simulated_s, 2)},
                                         {"speed", fixed(stats.max_speed_m_s * 1e3)}})
                          << '\n';
            }
        }
        const std::chrono::duration<double> wall = std::chrono::steady_clock::now() - started;
        const fuail::sim::SolverStats stats = solver->stats();
        std::cout << tr_.format("cli.simulate.summary",
                                {{"frames", std::to_string(frames)},
                                 {"seconds", fixed(stats.simulated_s, 2)},
                                 {"wall", fixed(wall.count(), 2)},
                                 {"speed", fixed(stats.max_speed_m_s * 1e3)}})
                  << '\n';
        // The draped positions, world metres, and how close they come to the body: below 0, a
        // point is inside it.
        solver->readPositions(x);
        double clearance = std::numeric_limits<double>::infinity();
        for (const fuail::sim::Vec3f& p : x) {
            clearance = std::min(clearance, distance.signed_distance({p.x, p.y, p.z}));
        }
        std::cout << tr_.format("cli.simulate.clearance", {{"distance", fixed(clearance * 1e3, 2)}})
                  << '\n';
        if (glb_path) {
            const auto glb =
                fuail::cloth::export_glb(project, *model, x, file->files, options.thick, error);
            if (!glb) {
                return fail("cli.error.file", {{"path", path}, {"reason", tr_.format(error)}});
            }
            if (!write_file(*glb_path, *glb)) {
                return fail("cli.error.write", {{"path", *glb_path}});
            }
            std::cout << tr_.format("cli.simulate.exported_glb",
                                    {{"path", *glb_path},
                                     {"pieces", std::to_string(meshed->pieces.size())}})
                      << '\n';
        }
        if (obj_path) {
            options.axes = fuail::io::ObjAxes::world;
            if (const int failed =
                    write_draped(path, *obj_path, project, *meshed, *model, x, options);
                failed != 0) {
                return failed;
            }
        }
        if (walk_path) {
            return walk(path, *walk_path, *file, *model, *solver, preset.step, usd_path, usd);
        }
        if (!usd_path) {
            return 0;
        }
        fuail::cloth::UsdMotion still;
        still.garment = [&x](std::size_t, std::vector<fuail::sim::Vec3f>& points) {
            points = x;
            return true;
        };
        still.body = [&body](std::size_t, fuail::sim::BodyMesh& mesh) {
            mesh = *body->body;
            return true;
        };
        return write_usd(path, *usd_path, *file, *model, still, usd);
    }

    // The garment and the body as USD: as they hang, or through a walk.
    int write_usd(const std::string& path, const std::string& usd_path,
                  const pattern::ProjectFile& file, const fuail::sim::Model& model,
                  const fuail::cloth::UsdMotion& motion,
                  const fuail::cloth::UsdOptions& options) const {
        Message error;
        if (!fuail::cloth::save_usda(usd_path, file.project, model, motion, options, file.files, {},
                                     error)) {
            return fail("cli.error.file", {{"path", path}, {"reason", tr_.format(error)}});
        }
        std::cout << tr_.format("cli.simulate.exported_usd",
                                {{"path", usd_path},
                                 {"pieces", std::to_string(model.mesh.pieces.size())},
                                 {"frames", std::to_string(motion.frames)}})
                  << '\n';
        return 0;
    }

    // Takes the draped garment through the project's walk, with progress once a second of it and
    // how near its points come to the body, and at the end how near they ever did.
    int walk(const std::string& path, const std::string& walk_path,
             const pattern::ProjectFile& file, const fuail::sim::Model& model,
             fuail::sim::ISolver& solver, const fuail::sim::StepSettings& step,
             const std::optional<std::string>& usd_path,
             const fuail::cloth::UsdOptions& usd) const {
        namespace motion = fuail::motion;
        Message error;
        std::optional<motion::Stage> made = motion::project_stage(file.project, file.files, error);
        if (!made) {
            return fail("cli.error.file", {{"path", path}, {"reason", tr_.format(error)}});
        }
        const auto stage = std::make_shared<const motion::Stage>(*std::move(made));
        const std::shared_ptr<motion::FrameCache> cache = motion::FrameCache::create(
            walk_path, motion::cache_info(*stage, solver, model, file.project, file.files), error);
        if (!cache) {
            return fail("cli.error.write", {{"path", walk_path}});
        }
        const auto started = std::chrono::steady_clock::now();
        motion::Run run(*stage, solver, model, step, *cache);
        std::vector<fuail::sim::Vec3f> x(model.mesh.positions.size());
        const auto second = static_cast<std::size_t>(std::lround(1.0 / stage->frame_time()));
        double nearest = std::numeric_limits<double>::infinity();
        double ever = nearest;
        for (bool going = run.begin(error); !run.done(); going = run.step(error)) {
            if (!going) {
                return fail(error);
            }
            const std::size_t frame = cache->recorded() - 1;
            solver.readPositions(x);
            const fuail::sim::BodyDistance distance(stage->body(frame));
            for (const fuail::sim::Vec3f& p : x) {
                nearest = std::min(nearest, distance.signed_distance({p.x, p.y, p.z}));
            }
            ever = std::min(ever, nearest);
            if (cache->recorded() % second == 0) {
                std::cout << tr_.format("cli.walk.progress",
                                        {{"frame", std::to_string(cache->recorded())},
                                         {"frames", std::to_string(stage->frames())},
                                         {"distance", fixed(nearest * 1e3, 2)}})
                          << '\n'
                          << std::flush; // a long run: seen as it goes
                nearest = std::numeric_limits<double>::infinity();
            }
        }
        const std::chrono::duration<double> wall = std::chrono::steady_clock::now() - started;
        std::cout << tr_.format("cli.walk.summary", {{"path", walk_path},
                                                     {"frames", std::to_string(stage->frames())},
                                                     {"wall", fixed(wall.count(), 0)},
                                                     {"distance", fixed(ever * 1e3, 2)}})
                  << '\n';
        return usd_path ? write_usd(path, *usd_path, file, model,
                                    fuail::cloth::walk_motion(stage, cache, true), usd)
                        : 0;
    }

    // The draped garment as OBJ.
    int write_draped(const std::string& path, const std::string& obj_path,
                     const pattern::Project& project, const fuail::mesh::ProjectMesh& meshed,
                     const fuail::sim::Model& model, const std::vector<fuail::sim::Vec3f>& x,
                     const fuail::io::ObjOptions& options) const {
        // Piece by piece, to millimetres for the exporter.
        std::vector<std::vector<fuail::mesh::Vec3>> draped(meshed.pieces.size());
        for (std::size_t i = 0; i < draped.size(); ++i) {
            for (auto v = model.mesh.piece_vertex_offset[i];
                 v < model.mesh.piece_vertex_offset[i + 1]; ++v) {
                draped[i].push_back({1e3 * static_cast<double>(x[v].x),
                                     1e3 * static_cast<double>(x[v].y),
                                     1e3 * static_cast<double>(x[v].z)});
            }
        }
        return write_obj(path, obj_path, project, meshed, draped, options);
    }

    // The built-in fabrics (FR-FAB-03).
    int list_fabrics() const {
        for (const fuail::fabric::Preset& p : fuail::fabric::presets()) {
            std::cout << tr_.format("cli.fabrics.preset",
                                    {{"id", p.id},
                                     {"name", tr_.get(std::string("fabric.preset.").append(p.id))},
                                     {"weight", precise(p.fabric.parameters.density_g_m2)},
                                     {"thickness", precise(p.fabric.parameters.thickness_mm)}})
                      << '\n';
        }
        return 0;
    }

    // Checks one .fufab file, or every one in a library folder (FR-FAB-06). Fails if any has a
    // problem.
    int check_fabrics(const std::string& path) const {
        const std::filesystem::path target = to_path(path);
        std::error_code ec;
        if (!std::filesystem::is_directory(target, ec)) {
            Message error;
            const std::optional<fuail::fabric::Fabric> f = fuail::fabric::read_fufab(target, error);
            if (!f) {
                return fail("cli.error.file", {{"path", path}, {"reason", tr_.format(error)}});
            }
            std::cout << tr_.format("cli.fabric_check.ok", {{"path", path}, {"name", f->name}})
                      << '\n';
            return 0;
        }
        Message error;
        const auto entries = fuail::fabric::read_library(target, error);
        if (!entries) {
            return fail(error);
        }
        std::size_t bad = 0;
        for (const fuail::fabric::LibraryEntry& e : *entries) {
            const std::string file = path_text(e.path);
            if (e.fabric) {
                std::cout << tr_.format("cli.fabric_check.ok",
                                        {{"path", file}, {"name", e.fabric->name}})
                          << '\n';
            } else {
                ++bad;
                fail("cli.error.file", {{"path", file}, {"reason", tr_.format(e.error)}});
            }
        }
        std::cout << tr_.format("cli.fabric_check.summary",
                                {{"good", std::to_string(entries->size() - bad)},
                                 {"bad", std::to_string(bad)}})
                  << '\n';
        return bad == 0 ? 0 : 1;
    }

private:
    const Translator& tr_;

    // Writes the garment at `positions` (mm, piece by piece) to `out` as OBJ and reports it.
    int write_obj(const std::string& path, const std::string& out, const pattern::Project& project,
                  const fuail::mesh::ProjectMesh& meshed,
                  std::span<const std::vector<fuail::mesh::Vec3>> positions,
                  const fuail::io::ObjOptions& options) const {
        Message error;
        const std::optional<std::string> obj =
            fuail::io::export_obj(project, meshed, positions, options, error);
        if (!obj) {
            return fail("cli.error.file", {{"path", path}, {"reason", tr_.format(error)}});
        }
        if (!write_file(out, std::vector<std::uint8_t>(obj->begin(), obj->end()))) {
            return fail("cli.error.write", {{"path", out}});
        }
        const auto lines = [&obj](std::string_view tag) {
            std::size_t n = 0;
            for (std::size_t at = obj->find(tag); at != std::string::npos;
                 at = obj->find(tag, at + 1)) {
                ++n;
            }
            return std::to_string(n);
        };
        std::cout << tr_.format("cli.exported_obj",
                                {{"path", out},
                                 {"pieces", std::to_string(meshed.pieces.size())},
                                 {"vertices", lines("\nv ")},
                                 {"faces", lines("\nf ")}})
                  << '\n';
        return 0;
    }

    int saved(const std::string& path, int status, std::size_t commands) const {
        if (status == 0) {
            std::cout << tr_.format("cli.saved",
                                    {{"path", path}, {"commands", std::to_string(commands)}})
                      << '\n';
        }
        return status;
    }

    static std::string precise(double value) {
        std::array<char, 64> buffer{};
        std::snprintf(buffer.data(), buffer.size(), "%.6g", value);
        return buffer.data();
    }

    // The smallest interior angle of a triangle, in degrees.
    static double smallest_angle(pattern::Vec2 a, pattern::Vec2 b, pattern::Vec2 c) {
        const auto angle = [](pattern::Vec2 at, pattern::Vec2 p, pattern::Vec2 q) {
            const pattern::Vec2 u = p - at;
            const pattern::Vec2 v = q - at;
            return std::atan2(std::abs(pattern::cross(u, v)), pattern::dot(u, v)) * 180.0 /
                   std::numbers::pi;
        };
        return std::min({angle(a, b, c), angle(b, c, a), angle(c, a, b)});
    }

    static std::string fixed(double value, int places = 1) {
        std::array<char, 64> buffer{};
        std::snprintf(buffer.data(), buffer.size(), "%.*f", places, value);
        return buffer.data();
    }
};

// The --distance value, 10 mm when absent; nullopt when it is not a number in the mesher's range.
std::optional<double> parse_distance(std::optional<std::string_view> text) {
    if (!text) {
        return 10.0;
    }
    const std::string s(*text);
    char* end = nullptr;
    const double value = std::strtod(s.c_str(), &end);
    if (s.empty() || end != s.c_str() + s.size() ||
        !(value >= fuail::mesh::min_particle_distance_mm &&
          value <= fuail::mesh::max_particle_distance_mm)) {
        return std::nullopt;
    }
    return value;
}

// The --units value as an OBJ unit; nullopt when it is not mm, cm or m.
std::optional<fuail::io::ObjUnits> parse_units(std::optional<std::string_view> text) {
    if (!text || *text == "mm") {
        return fuail::io::ObjUnits::mm;
    }
    if (*text == "cm") {
        return fuail::io::ObjUnits::cm;
    }
    if (*text == "m") {
        return fuail::io::ObjUnits::m;
    }
    return std::nullopt;
}

// The --for value; nullopt when it is no program it knows.
std::optional<fuail::io::ExportTarget> parse_target(std::string_view text) {
    using fuail::io::ExportTarget;
    for (const auto& [name, target] :
         {std::pair{"blender", ExportTarget::blender}, std::pair{"maya", ExportTarget::maya},
          std::pair{"unreal", ExportTarget::unreal}, std::pair{"unity", ExportTarget::unity}}) {
        if (text == name) {
            return target;
        }
    }
    return std::nullopt;
}

// The --paper value: a4 (the default), a3, or the width of a plotter roll in mm; nullopt when it is
// none of them.
std::optional<fuail::io::PatternPdfOptions> parse_paper(std::optional<std::string_view> text) {
    fuail::io::PatternPdfOptions options;
    if (!text || *text == "a4") {
        return options;
    }
    if (*text == "a3") {
        options.paper = fuail::io::Paper::a3;
        return options;
    }
    const std::string s(*text);
    char* end = nullptr;
    options.paper = fuail::io::Paper::roll;
    options.roll_width_mm = std::strtod(s.c_str(), &end);
    if (s.empty() || end != s.c_str() + s.size() ||
        !(options.roll_width_mm >= fuail::io::min_roll_width_mm &&
          options.roll_width_mm <= fuail::io::max_roll_width_mm)) {
        return std::nullopt;
    }
    return options;
}

// The --frames value: a whole number from 1 to max_frames, default_frames when absent; nullopt
// otherwise.
std::optional<int> parse_frames(std::optional<std::string_view> text) {
    if (!text) {
        return default_frames;
    }
    const std::string s(*text);
    char* end = nullptr;
    const long value = std::strtol(s.c_str(), &end, 10);
    if (s.empty() || end != s.c_str() + s.size() || value < 1 || value > max_frames) {
        return std::nullopt;
    }
    return static_cast<int>(value);
}

// The --quality value (FR-SIM-08); nullopt when it is not draft, normal or fine.
std::optional<pattern::Quality> parse_quality(std::string_view text) {
    if (text == "draft") {
        return pattern::Quality::draft;
    }
    if (text == "normal") {
        return pattern::Quality::normal;
    }
    if (text == "fine") {
        return pattern::Quality::fine;
    }
    return std::nullopt;
}

// The --scale factor: a positive finite number; nullopt otherwise.
std::optional<double> parse_positive(std::string_view text) {
    const std::string s(text);
    char* end = nullptr;
    const double value = std::strtod(s.c_str(), &end);
    if (s.empty() || end != s.c_str() + s.size() || !(value > 0.0) || !std::isfinite(value)) {
        return std::nullopt;
    }
    return value;
}

// Whole numbers from 1, between commas; nullopt otherwise.
std::optional<std::vector<std::size_t>> parse_numbers(std::string_view text) {
    std::vector<std::size_t> out;
    while (true) {
        const std::string_view part = text.substr(0, text.find(','));
        std::size_t value = 0;
        const auto [end, code] = std::from_chars(part.data(), part.data() + part.size(), value);
        if (code != std::errc{} || end != part.data() + part.size() || value == 0) {
            return std::nullopt;
        }
        out.push_back(value);
        if (part.size() == text.size()) {
            return out;
        }
        text.remove_prefix(part.size() + 1);
    }
}

// The --pages value: joined, apart, or pages set out by hand as
// [down:]<columns>[,<first page>[,<overlap across>[,<overlap up>]]].
bool parse_pages(std::string_view text, PdfOptions& pdf) {
    using fuail::io::pdf::Pages;
    if (text == "joined" || text == "apart") {
        pdf.pages = text == "joined" ? Pages::joined : Pages::apart;
        return true;
    }
    constexpr std::string_view down = "down:";
    pdf.pages = Pages::by_hand;
    pdf.grid.down_first = text.starts_with(down);
    if (pdf.grid.down_first) {
        text.remove_prefix(down.size());
    }
    const std::optional<std::vector<std::size_t>> n = parse_numbers(text);
    if (!n || n->size() > 4) {
        return false;
    }
    pdf.grid.columns = (*n)[0];
    pdf.grid.first_page = n->size() > 1 ? (*n)[1] - 1 : 0;
    if (n->size() > 2) {
        pdf.grid.overlap = {static_cast<double>((*n)[2]), static_cast<double>(n->back())};
    }
    return true;
}

int run(Translator& tr, const std::vector<std::string>& argv) {
    const std::vector<std::string_view> args(argv.begin(), argv.end());
    const std::string program = std::string(fuail::product::identifier) + "-cli";
    Options options;
    std::optional<UsageError> error;
    const auto fail = [&error](const UsageError& found) {
        if (!error) {
            error = found;
        }
    };
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        const bool takes_value =
            arg == "--lang" || arg == "--in" || arg == "--out" || arg == "--distance" ||
            arg == "--scale" || arg == "--units" || arg == "--frames" || arg == "--quality" ||
            arg == "--solver" || arg == "--export-obj" || arg == "--export-glb" ||
            arg == "--export-usd" || arg == "--for" || arg == "--kinds" || arg == "--pages" ||
            arg == "--paper" || arg == "--line" || arg == "--dpi" || arg == "--walk";
        if (takes_value && i + 1 == args.size()) {
            fail({"cli.error.missing_value", "option", arg});
        } else if (arg == "--help") {
            options.help = true;
        } else if (arg == "--version") {
            options.version = true;
        } else if (arg == "--force") {
            options.force = true;
        } else if (arg == "--weld") {
            options.weld = true;
        } else if (arg == "--thick") {
            options.thick = true;
        } else if (arg == "--lang") {
            const std::string_view code = args[++i];
            if (const auto language = fuail::i18n::parse_language(code)) {
                tr.set_language(*language);
            } else {
                fail({"cli.error.unknown_language", "language", code});
            }
        } else if (arg == "--in") {
            options.in = args[++i];
        } else if (arg == "--out") {
            options.out = args[++i];
        } else if (arg == "--distance") {
            options.distance = args[++i];
        } else if (arg == "--scale") {
            options.scale = args[++i];
        } else if (arg == "--kinds") {
            options.kinds = args[++i];
        } else if (arg == "--pages") {
            options.pages = args[++i];
        } else if (arg == "--units") {
            options.units = args[++i];
        } else if (arg == "--frames") {
            options.frames = args[++i];
        } else if (arg == "--quality") {
            options.quality = args[++i];
        } else if (arg == "--solver") {
            options.solver = args[++i];
        } else if (arg == "--export-obj") {
            options.export_obj = args[++i];
        } else if (arg == "--export-glb") {
            options.export_glb = args[++i];
        } else if (arg == "--export-usd") {
            options.export_usd = args[++i];
        } else if (arg == "--for") {
            options.target = args[++i];
        } else if (arg == "--walk") {
            options.walk = args[++i];
        } else if (arg == "--paper") {
            options.paper = args[++i];
        } else if (arg == "--line") {
            options.line = args[++i];
        } else if (arg == "--dpi") {
            options.dpi = args[++i];
        } else if (arg.starts_with("--")) {
            fail({"cli.error.unknown_option", "option", arg});
        } else {
            options.words.push_back(arg);
        }
    }

    // Each command and the number of positional arguments it takes.
    const std::string_view command = options.words.empty() ? "" : options.words[0];
    const std::size_t positional = options.words.empty() ? 0 : options.words.size() - 1;
    const bool writes = command == "run" || command == "import" || command == "export-svg" ||
                        command == "export-dxf" || command == "export-pdf" ||
                        command == "export-obj" || command == "trace" || command == "photo-sheet" ||
                        command == "drape-photo" || command == "swatch-template";
    const bool listing = command == "commands" || command == "fabrics";
    const bool simulate = command == "simulate";
    const bool known = writes || listing || simulate || command == "new" || command == "info" ||
                       command == "mesh" || command == "fabric-check";
    const bool obj_options = options.units.has_value() || options.weld;
    if (!error && !options.help && !options.version) {
        if (command.empty()) {
            options.help = true;
        } else if (!known) {
            fail({"cli.error.unknown_command", "command", command});
        } else if (positional != (listing || command == "swatch-template" ? 0U : 1U) ||
                   writes != options.out.has_value() ||
                   (command != "run" && command != "import" && command != "trace" &&
                    options.in.has_value()) ||
                   (command != "trace" && (options.line || options.dpi)) ||
                   (options.line && options.dpi) ||
                   (!writes && command != "new" && !simulate && options.force) ||
                   (command != "mesh" && command != "export-obj" && options.distance.has_value()) ||
                   (command != "import" && (options.scale || options.kinds || options.pages)) ||
                   (command != "export-pdf" && options.paper.has_value()) ||
                   (!simulate &&
                    (options.frames || options.quality || options.solver || options.export_obj ||
                     options.export_glb || options.export_usd || options.walk)) ||
                   (obj_options && command != "export-obj" && !options.export_obj) ||
                   (options.target &&
                    (options.units || (!options.export_obj && !options.export_usd))) ||
                   (options.thick && command != "export-obj" && !options.export_obj &&
                    !options.export_glb && !options.export_usd)) {
            fail({"cli.error.arguments", "command", command});
        }
    }
    if (error) {
        std::cerr << tr.format(error->key, {{error->placeholder, error->value}}) << '\n'
                  << tr.format("cli.error.hint", {{"program", program}}) << '\n';
        return 2;
    }
    if (options.version) {
        std::cout << fuail::product::display_name << ' ' << fuail::product::version << '\n';
        return 0;
    }
    if (options.help) {
        print_help(tr, program);
        return 0;
    }

    const Cli cli(tr);
    if (command == "commands") {
        return Cli::list_commands();
    }
    if (command == "fabrics") {
        return cli.list_fabrics();
    }
    // Only swatch-template has no other argument.
    const std::string target(options.words.size() > 1 ? options.words[1] : std::string_view());
    if (command == "new") {
        return cli.create(target, options.force);
    }
    if (command == "info") {
        return cli.info(target);
    }
    if (command == "fabric-check") {
        return cli.check_fabrics(target);
    }
    const std::optional<fuail::io::ObjUnits> units = parse_units(options.units);
    if (!units) {
        return cli.fail("cli.error.units", {{"value", *options.units}});
    }
    fuail::io::ObjOptions obj;
    obj.units = *units;
    obj.welded = options.weld;
    obj.thick = options.thick;
    fuail::cloth::UsdOptions usd{.thick = options.thick};
    if (options.target) {
        const std::optional<fuail::io::ExportTarget> made_for = parse_target(*options.target);
        if (!made_for) {
            return cli.fail("cli.error.target", {{"value", *options.target}});
        }
        obj.units = fuail::io::obj_frame(*made_for).units;
        obj.up = fuail::io::obj_frame(*made_for).up;
        usd.frame = fuail::io::usd_frame(*made_for);
    }
    if (simulate) {
        const std::optional<int> frames = parse_frames(options.frames);
        if (!frames) {
            return cli.fail("cli.error.frames", {{"max", std::to_string(max_frames)},
                                                 {"value", options.frames.value_or("")}});
        }
        std::optional<pattern::Quality> quality;
        if (options.quality) {
            quality = parse_quality(*options.quality);
            if (!quality) {
                return cli.fail("cli.error.quality", {{"value", *options.quality}});
            }
        }
        std::optional<pattern::SolverChoice> solver;
        if (options.solver) {
            if (*options.solver == "auto") {
                solver = pattern::SolverChoice::automatic;
            } else if (*options.solver == "cpu") {
                solver = pattern::SolverChoice::cpu;
            } else {
                return cli.fail("cli.error.solver", {{"value", *options.solver}});
            }
        }
        const auto path = [](std::optional<std::string_view> given) {
            return given ? std::optional(std::string(*given)) : std::nullopt;
        };
        return cli.simulate(target, *frames, quality, solver, path(options.export_obj), obj,
                            path(options.export_glb), path(options.export_usd), usd,
                            path(options.walk), options.force);
    }
    const std::optional<double> distance = parse_distance(options.distance);
    if (!distance) {
        return cli.fail(
            "cli.error.distance",
            {{"min", std::to_string(static_cast<int>(fuail::mesh::min_particle_distance_mm))},
             {"max", std::to_string(static_cast<int>(fuail::mesh::max_particle_distance_mm))}});
    }
    if (command == "mesh") {
        return cli.mesh(target, *distance);
    }
    // run, import and the exports always have --out: checked with the other arguments above.
    const std::string out(options.out.value_or(""));
    if (command == "export-svg" || command == "export-dxf" || command == "export-pdf") {
        const std::optional<fuail::io::PatternPdfOptions> paper = parse_paper(options.paper);
        if (!paper) {
            return cli.fail(
                "cli.error.paper",
                {{"value", *options.paper},
                 {"min", std::to_string(static_cast<int>(fuail::io::min_roll_width_mm))},
                 {"max", std::to_string(static_cast<int>(fuail::io::max_roll_width_mm))}});
        }
        return cli.export_pattern(command, target, out, *paper, options.force);
    }
    if (command == "photo-sheet") {
        return cli.photo_sheet(target, out, options.force);
    }
    if (command == "drape-photo") {
        return cli.drape_photo(target, out, options.force);
    }
    if (command == "swatch-template") {
        return cli.swatch_template(out, options.force);
    }
    if (command == "export-obj") {
        return cli.export_mesh(target, out, *distance, obj, options.force);
    }
    std::optional<std::string> in;
    if (options.in) {
        in = std::string(*options.in);
    }
    if (command == "import") {
        std::optional<double> scale;
        if (options.scale) {
            scale = parse_positive(*options.scale);
            if (!scale) {
                return cli.fail("cli.error.scale", {{"value", *options.scale}});
            }
        }
        if ((options.kinds || options.pages) && !fuail::io::is_pdf(target)) {
            return cli.fail("cli.error.not_pdf", {{"path", target}});
        }
        PdfOptions pdf;
        if (options.kinds) {
            const std::optional<std::vector<std::size_t>> kinds = parse_numbers(*options.kinds);
            if (!kinds) {
                return cli.fail("cli.error.kinds", {{"value", *options.kinds}});
            }
            pdf.kinds = *kinds;
        }
        if (options.pages && !parse_pages(*options.pages, pdf)) {
            return cli.fail("cli.error.pages", {{"value", *options.pages}});
        }
        return cli.import_pattern(target, in, out, scale, pdf, options.force);
    }
    if (command == "trace") {
        const std::optional<double> line_mm =
            options.line ? parse_positive(*options.line) : fuail::digitise::check_line_mm;
        if (!line_mm) {
            return cli.fail("cli.error.positive", {{"value", *options.line}});
        }
        const std::optional<double> dpi = options.dpi ? parse_positive(*options.dpi) : std::nullopt;
        if (options.dpi && !dpi) {
            return cli.fail("cli.error.positive", {{"value", *options.dpi}});
        }
        return cli.trace(target, in, out, *line_mm, dpi, options.force);
    }
    return cli.run_script(target, in, out, options.force);
}

} // namespace

// NOLINTNEXTLINE(misc-const-correctness): the standard fixes main's signature.
int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    try {
        Translator tr;
        if (!tr.error().empty()) {
            std::cerr << tr.error();
            return 1;
        }
        try {
            return run(tr, fuail::utf8_arguments(argc, argv));
        } catch (const std::bad_alloc&) {
            std::cerr << tr.get("cli.error.memory") << '\n';
        } catch (const std::exception&) {
            std::cerr << tr.get("cli.error.internal") << '\n';
        }
    } catch (...) {
        // Not even the string tables could be loaded or printed; the exit code is all there is.
        return 1;
    }
    return 1;
}

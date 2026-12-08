// fuail-cli: headless command-line runner (FR-APP-09). It opens and saves project files, lists
// the edit commands with their schemas and runs scripts of them (FR-APP-10), and lists and checks
// fabrics (FR-FAB-03, FR-FAB-06), and exports the garment mesh as OBJ (FR-EXP-01). Every message
// comes from the string tables (D17); --lang switches them (FR-APP-03).
#include <fuail/core/commands.hpp>
#include <fuail/core/container.hpp>
#include <fuail/core/dxf.hpp>
#include <fuail/core/fabric.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/mesh.hpp>
#include <fuail/core/obj.hpp>
#include <fuail/core/product.hpp>
#include <fuail/core/sewing.hpp>
#include <fuail/core/svg.hpp>
#include <fuail/core/uuid.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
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
// After windows.h, which it needs.
#include <shellapi.h>
#endif

namespace {

using fuail::Message;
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
    std::optional<std::string_view> units;
};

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
    row("commands", "cli.command.commands");
    row("new " + project, "cli.command.new");
    row("info " + project, "cli.command.info");
    row("mesh " + project + " [--distance <mm>]", "cli.command.mesh");
    row("run " + script + " --out " + project + " [--in " + project + "]", "cli.command.run");
    row("import " + source + " --out " + project + " [--in " + project + "] [--scale <factor>]",
        "cli.command.import");
    row("export-svg " + project + " --out " + svg, "cli.command.export_svg");
    row("export-obj " + project + " --out " + obj +
            " [--distance <mm>] [--units mm|cm|m] [--weld] [--thick]",
        "cli.command.export_obj");
    row("fabrics", "cli.command.fabrics");
    row("fabric-check " + fabric, "cli.command.fabric_check");
    std::cout << '\n' << tr.get("cli.options") << '\n';
    row("--distance <mm>", "cli.option.distance");
    row("--force", "cli.option.force");
    row("--scale <factor>", "cli.option.scale");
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

// Paths arrive as UTF-8 on every platform (see main).
std::filesystem::path to_path(const std::string& utf8) {
    return {std::u8string(utf8.begin(), utf8.end())};
}

std::string from_path(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return {text.begin(), text.end()};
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

    // Imports an SVG or DXF-AAMA file's pieces into a new or existing project (FR-IMP-01,
    // FR-IMP-02). The scale used is reported; --scale multiplies it, which is the command-line
    // form of the scale confirmation step.
    int import_pattern(const std::string& source, const std::optional<std::string>& in,
                       const std::string& out, std::optional<double> scale, bool force) const {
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
        const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
        std::string extension = to_path(source).extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        fuail::UuidSource ids;
        Message error;
        std::vector<pattern::Piece> pieces;
        std::vector<Message> warnings;
        double mm_per_unit = 1.0;
        bool from_file = false;
        if (extension == ".svg") {
            std::optional<fuail::io::SvgImport> r =
                fuail::io::import_svg(text, ids, error, tr_.language());
            if (r) {
                pieces = std::move(r->pieces);
                warnings = std::move(r->warnings);
                mm_per_unit = r->mm_per_user_unit;
                from_file = r->scale_from_file;
            }
        } else if (extension == ".dxf") {
            std::optional<pattern::DxfImport> r =
                pattern::import_dxf(text, ids, error, tr_.language());
            if (r) {
                pieces = std::move(r->pieces);
                warnings = std::move(r->warnings);
                mm_per_unit = r->mm_per_unit;
                from_file = r->units_from_file;
            }
        } else {
            return fail("cli.error.format", {{"path", source}});
        }
        if (!error.key.empty()) {
            return fail("cli.error.file", {{"path", source}, {"reason", tr_.format(error)}});
        }
        if (scale) {
            fuail::io::rescale(pieces, *scale);
            mm_per_unit *= *scale;
        }
        const std::size_t count = pieces.size();
        file.project.pieces.insert(file.project.pieces.end(),
                                   std::make_move_iterator(pieces.begin()),
                                   std::make_move_iterator(pieces.end()));
        if (const int status = save(out, file); status != 0) {
            return status;
        }
        for (const Message& w : warnings) {
            std::cout << tr_.format("cli.import.warning", {{"warning", tr_.format(w)}}) << '\n';
        }
        std::cout << tr_.format("cli.import.result",
                                {{"path", source}, {"out", out}, {"pieces", std::to_string(count)}})
                  << '\n'
                  << tr_.format(from_file || scale ? "cli.import.scale"
                                                   : "cli.import.scale_assumed",
                                {{"scale", precise(mm_per_unit)}})
                  << '\n';
        return 0;
    }

    // Writes a project's pieces as an SVG in millimetres (FR-EXP-05).
    int export_pattern(const std::string& path, const std::string& out, bool force) const {
        if (!may_write(out, std::nullopt, force)) {
            return 1;
        }
        int status = 0;
        const std::optional<pattern::ProjectFile> file = open(path, status);
        if (!file) {
            return status;
        }
        const std::string svg = fuail::io::export_svg(file->project);
        if (!write_file(out, std::vector<std::uint8_t>(svg.begin(), svg.end()))) {
            return fail("cli.error.write", {{"path", out}});
        }
        std::cout << tr_.format(
                         "cli.exported",
                         {{"path", out}, {"pieces", std::to_string(file->project.pieces.size())}})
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
        const std::optional<std::string> obj = fuail::io::export_obj(
            file->project, *meshed, fuail::io::flat_positions(*meshed), options, error);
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
                                 {"pieces", std::to_string(meshed->pieces.size())},
                                 {"vertices", lines("\nv ")},
                                 {"faces", lines("\nf ")}})
                  << '\n';
        return 0;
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
            const std::string file = from_path(e.path);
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

    static std::string fixed(double value) {
        std::array<char, 64> buffer{};
        std::snprintf(buffer.data(), buffer.size(), "%.1f", value);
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

// The --scale factor: a positive finite number; nullopt otherwise.
std::optional<double> parse_scale(std::string_view text) {
    const std::string s(text);
    char* end = nullptr;
    const double value = std::strtod(s.c_str(), &end);
    if (s.empty() || end != s.c_str() + s.size() || !(value > 0.0) || !std::isfinite(value)) {
        return std::nullopt;
    }
    return value;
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
        const bool takes_value = arg == "--lang" || arg == "--in" || arg == "--out" ||
                                 arg == "--distance" || arg == "--scale" || arg == "--units";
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
        } else if (arg == "--units") {
            options.units = args[++i];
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
                        command == "export-obj";
    const bool listing = command == "commands" || command == "fabrics";
    const bool known = writes || listing || command == "new" || command == "info" ||
                       command == "mesh" || command == "fabric-check";
    if (!error && !options.help && !options.version) {
        if (command.empty()) {
            options.help = true;
        } else if (!known) {
            fail({"cli.error.unknown_command", "command", command});
        } else if (positional != (listing ? 0U : 1U) || writes != options.out.has_value() ||
                   (command != "run" && command != "import" && options.in.has_value()) ||
                   (!writes && command != "new" && options.force) ||
                   (command != "mesh" && command != "export-obj" && options.distance.has_value()) ||
                   (command != "import" && options.scale.has_value()) ||
                   (command != "export-obj" &&
                    (options.units.has_value() || options.weld || options.thick))) {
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
    const std::string target(options.words[1]);
    if (command == "new") {
        return cli.create(target, options.force);
    }
    if (command == "info") {
        return cli.info(target);
    }
    if (command == "fabric-check") {
        return cli.check_fabrics(target);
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
    if (command == "export-svg") {
        return cli.export_pattern(target, out, options.force);
    }
    if (command == "export-obj") {
        const std::optional<fuail::io::ObjUnits> units = parse_units(options.units);
        if (!units) {
            return cli.fail("cli.error.units", {{"value", *options.units}});
        }
        fuail::io::ObjOptions obj;
        obj.units = *units;
        obj.welded = options.weld;
        obj.thick = options.thick;
        return cli.export_mesh(target, out, *distance, obj, options.force);
    }
    std::optional<std::string> in;
    if (options.in) {
        in = std::string(*options.in);
    }
    if (command == "import") {
        std::optional<double> scale;
        if (options.scale) {
            scale = parse_scale(*options.scale);
            if (!scale) {
                return cli.fail("cli.error.scale", {{"value", *options.scale}});
            }
        }
        return cli.import_pattern(target, in, out, scale, options.force);
    }
    return cli.run_script(target, in, out, options.force);
}

// The arguments after the program name, as UTF-8. Windows passes argv in the ANSI code page, so
// there they come from the UTF-16 command line instead; elsewhere argv is already UTF-8.
std::vector<std::string> utf8_arguments(int argc, const char* const* argv) {
    std::vector<std::string> out;
#ifdef _WIN32
    (void)argc;
    (void)argv;
    int count = 0;
    LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &count);
    for (int i = 1; wide != nullptr && i < count; ++i) {
        const int bytes =
            WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
        std::string arg(bytes > 0 ? static_cast<std::size_t>(bytes - 1) : 0, '\0');
        if (bytes > 1) {
            WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, arg.data(), bytes, nullptr, nullptr);
        }
        out.push_back(std::move(arg));
    }
    LocalFree(static_cast<HLOCAL>(wide));
#else
    for (int i = 1; i < argc; ++i) {
        out.emplace_back(argv[i]);
    }
#endif
    return out;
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
            return run(tr, utf8_arguments(argc, argv));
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

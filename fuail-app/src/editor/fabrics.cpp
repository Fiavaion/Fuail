#include "fabrics.hpp"

#include "editor.hpp"

#include <fuail/core/image.hpp>
#include <fuail/core/paths.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <ios>

namespace fuail::app::editor {

using nlohmann::json;

const pattern::ProjectFabric* find_fabric(const pattern::Project& project, const Uuid& id) {
    const auto it = std::find_if(project.fabrics.begin(), project.fabrics.end(),
                                 [&id](const pattern::ProjectFabric& f) { return f.id == id; });
    return it == project.fabrics.end() ? nullptr : &*it;
}

const pattern::ProjectFabric* piece_fabric(const pattern::Project& project, const Uuid& piece) {
    const auto it = project.assignments.find(piece);
    return it == project.assignments.end() ? nullptr : find_fabric(project, it->second);
}

std::size_t pieces_cut_from(const pattern::Project& project, const std::optional<Uuid>& fabric) {
    return static_cast<std::size_t>(
        std::count_if(project.pieces.begin(), project.pieces.end(), [&](const pattern::Piece& p) {
            const pattern::ProjectFabric* f = piece_fabric(project, p.id);
            return fabric ? f != nullptr && f->id == *fabric : f == nullptr;
        }));
}

std::vector<FabricField> fabric_fields() {
    std::vector<FabricField> out;
    const char* bending_unit = "";
    for (const fabric::ParameterInfo& p : fabric::parameter_table()) {
        out.push_back({.key = p.key,
                       .unit = p.unit,
                       .minimum = p.minimum,
                       .maximum = p.maximum,
                       .optional = false});
        if (std::string_view(p.key) == "bending_warp_un_m") {
            bending_unit = p.unit;
        }
    }
    // The bias is a bending stiffness: the same unit and range as the warp and weft values.
    out.push_back({.key = fabric::bias_key,
                   .unit = bending_unit,
                   .minimum = fabric::min_bending_un_m,
                   .maximum = fabric::max_bending_un_m,
                   .optional = true});
    return out;
}

const FabricField* find_field(std::string_view key) {
    static const std::vector<FabricField> all = fabric_fields();
    const auto it =
        std::find_if(all.begin(), all.end(), [key](const FabricField& f) { return key == f.key; });
    return it == all.end() ? nullptr : &*it;
}

std::optional<double> field_value(const fabric::Parameters& parameters, const FabricField& field) {
    if (field.optional) {
        return parameters.bending_bias_un_m;
    }
    for (const fabric::ParameterInfo& p : fabric::parameter_table()) {
        if (std::string_view(p.key) == field.key) {
            return parameters.*p.value;
        }
    }
    return std::nullopt;
}

std::string label_key(const FabricField& field) {
    return std::string("fabric.param.").append(field.key);
}

std::string tip_key(const FabricField& field) {
    return label_key(field).append(".tip");
}

std::string format_value(double value) {
    std::string text = std::format("{:.6f}", value);
    text.erase(text.find_last_not_of('0') + 1);
    if (text.back() == '.') {
        text.pop_back();
    }
    return text == "-0" ? "0" : text;
}

std::string three_figures(double value) {
    const double unit = value > 0.0 ? std::pow(10.0, std::floor(std::log10(value)) - 2.0) : 1.0;
    return format_value(std::round(value / unit) * unit);
}

std::optional<Message> check_value(const FabricField& field, double value) {
    if (value >= field.minimum && value <= field.maximum) { // NaN fails
        return std::nullopt;
    }
    Message m{"app.fabric.out_of_range",
              {{"min", format_value(field.minimum)}, {"max", format_value(field.maximum)}}};
    if (*field.unit == '\0') {
        m.key = "app.fabric.out_of_range_plain";
    } else {
        m.args.emplace_back("unit", field.unit);
    }
    return m;
}

std::optional<fabric::Fabric> import_fufab(const std::string& path, Message& error) {
    return fabric::read_fufab(to_path(path), error);
}

std::optional<std::vector<fabric::LibraryEntry>> read_library(const std::string& folder,
                                                              Message& error) {
    return fabric::read_library(to_path(folder), error);
}

std::string file_name(const fabric::LibraryEntry& entry) {
    return path_text(entry.path.filename());
}

std::optional<Message> export_fufab(const fabric::Fabric& fabric, const std::string& path) {
    const std::string text = fabric::to_fufab(fabric);
    std::ofstream out(to_path(path), std::ios::binary); // output mode truncates
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    if (!out) {
        return Message{"app.file.error.write", {{"path", path}}};
    }
    return std::nullopt;
}

// --- Editor's fabric commands ----------------------------------------------------------------

std::optional<Uuid> Editor::add_preset_fabric(std::string_view preset, const std::string& name) {
    const Uuid id = ids_.next();
    json args{{"id", id.to_string()}, {"preset", preset}};
    if (!name.empty()) {
        args["name"] = name;
    }
    return run("fabric.add_preset", args.dump()) ? std::optional(id) : std::nullopt;
}

std::optional<Uuid> Editor::add_fabric(const fabric::Fabric& fabric) {
    // The command takes the fabric as in a .fufab file, without its schema number.
    json body = json::parse(fabric::to_fufab(fabric));
    body.erase("schema");
    const Uuid id = ids_.next();
    return run("fabric.add", json{{"id", id.to_string()}, {"fabric", std::move(body)}}.dump())
               ? std::optional(id)
               : std::nullopt;
}

Editor::FabricEdit Editor::edit_fabric(const Uuid& fabric, std::string_view key,
                                       std::string_view name, const std::string& args_json) {
    const pattern::ProjectFabric* before = find_fabric(project(), fabric);
    const bool measured = before != nullptr && before->fabric.measured.contains(key);
    if (!run(name, args_json)) {
        return {};
    }
    const pattern::ProjectFabric* after = find_fabric(project(), fabric);
    return {.done = true,
            .now_provisional =
                measured && after != nullptr && !after->fabric.measured.contains(key)};
}

Editor::FabricEdit Editor::set_fabric_parameter(const Uuid& fabric, std::string_view key,
                                                double value) {
    const FabricField* field = find_field(key);
    if (field == nullptr) {
        status_ = Message{"app.refusal.other", {}};
        return {};
    }
    if (std::optional<Message> problem = check_value(*field, value)) {
        status_ = std::move(problem);
        return {};
    }
    return edit_fabric(
        fabric, key, "fabric.set",
        json{{"fabric", fabric.to_string()}, {"parameter", key}, {"value", value}}.dump());
}

Editor::FabricEdit Editor::clear_fabric_bias(const Uuid& fabric) {
    return edit_fabric(fabric, fabric::bias_key, "fabric.clear_bias",
                       json{{"fabric", fabric.to_string()}}.dump());
}

bool Editor::measure_fabric(const Uuid& fabric, const std::string& date, const std::string& swatch,
                            const fabric::Readings& readings) {
    json given = json::object();
    for (const fabric::ReadingInfo& r : fabric::reading_table()) {
        if (const std::optional<double>& value = readings.*r.value) {
            given[r.key] = *value;
        }
    }
    return run("fabric.measure", json{{"fabric", fabric.to_string()},
                                      {"date", date},
                                      {"swatch", swatch},
                                      {"readings", std::move(given)}}
                                     .dump());
}

bool Editor::measure_by_photo(const Uuid& fabric, const std::string& date,
                              const std::string& swatch, const std::string& name,
                              const Image& photo, const assist::BendingEstimate& bending,
                              double weight_g, double thickness_mm) {
    // Kept as evidence, no finer than the eye needs.
    Image kept = photo;
    while (std::max(kept.width, kept.height) > most_kept_side) {
        kept = halved(kept, true);
    }
    const auto [entry, added] = keep_image(name, kept);
    if (!run("fabric.measure_by_photo", json{{"fabric", fabric.to_string()},
                                             {"date", date},
                                             {"swatch", swatch},
                                             {"image", entry},
                                             {"estimate",
                                              {{"warp", bending.warp.value},
                                               {"warp_low", bending.warp.low},
                                               {"warp_high", bending.warp.high},
                                               {"weft", bending.weft.value},
                                               {"weft_low", bending.weft.low},
                                               {"weft_high", bending.weft.high},
                                               {"misfit_mm", bending.misfit_mm},
                                               {"swatch_weight_g", weight_g},
                                               {"thickness_mm", thickness_mm}}}}
                                            .dump())) {
        if (added) {
            files_.erase(entry);
        }
        return false;
    }
    return true;
}

bool Editor::rename_fabric(const Uuid& fabric, const std::string& name) {
    if (name.empty()) {
        status_ = Message{"app.fabric.error.empty_name", {}};
        return false;
    }
    return run("fabric.rename", json{{"fabric", fabric.to_string()}, {"name", name}}.dump());
}

bool Editor::delete_fabric(const Uuid& fabric) {
    return run("fabric.delete", json{{"fabric", fabric.to_string()}}.dump());
}

bool Editor::assign_fabric(const Uuid& fabric) {
    const pattern::Piece* p = selected_piece();
    if (p == nullptr) {
        status_ = Message{"app.error.need_piece", {}};
        return false;
    }
    return run(
        "fabric.assign",
        json{{"pieces", json::array({p->id.to_string()})}, {"fabric", fabric.to_string()}}.dump());
}

bool Editor::unassign_fabric() {
    const pattern::Piece* p = selected_piece();
    if (p == nullptr) {
        status_ = Message{"app.error.need_piece", {}};
        return false;
    }
    return run("fabric.unassign", json{{"pieces", json::array({p->id.to_string()})}}.dump());
}

// --- how the cloth looks ---------------------------------------------------------------------

bool Editor::set_look(const Uuid& fabric, std::string_view key, double value) {
    for (const fabric::AppearanceNumber& n : fabric::appearance_numbers()) {
        if (n.key != key) {
            continue;
        }
        if (!(value >= n.minimum && value <= n.maximum)) { // NaN fails
            status_ = Message{"app.fabric.out_of_range_plain",
                              {{"min", format_value(n.minimum)}, {"max", format_value(n.maximum)}}};
            return false;
        }
        return run("fabric.set_appearance",
                   json{{"fabric", fabric.to_string()}, {n.key, value}}.dump());
    }
    status_ = Message{"app.refusal.other", {}};
    return false;
}

bool Editor::set_look(const Uuid& fabric, std::string_view key, const fabric::Rgb& colour) {
    return run("fabric.set_appearance", json{{"fabric", fabric.to_string()},
                                             {key, json::array({colour[0], colour[1], colour[2]})}}
                                            .dump());
}

std::pair<std::string, bool> Editor::keep_image(const std::string& name, const Image& image) {
    std::vector<std::uint8_t> png = io::encode_png(image.width, image.height, image.rgba);
    // Named after the file it came from, and numbered when another picture has the name.
    std::string stem = path_text(to_path(name).stem());
    std::erase_if(stem, [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return u < 0x20 || u == 0x7f || c == '\\' || c == ':' || c == '/';
    });
    std::string entry = std::format("images/{}.png", stem);
    for (int n = 2; files_.contains(entry) && files_.at(entry) != png; ++n) {
        entry = std::format("images/{}-{}.png", stem, n);
    }
    const bool added = files_.try_emplace(entry, std::move(png)).second;
    return {std::move(entry), added};
}

bool Editor::add_fabric_image(const Uuid& fabric, std::string_view slot, const std::string& name,
                              const Image& image) {
    const auto [entry, added] = keep_image(name, image);
    if (!run("fabric.set_appearance", json{{"fabric", fabric.to_string()}, {slot, entry}}.dump())) {
        if (added) {
            files_.erase(entry);
        }
        return false;
    }
    return true;
}

bool Editor::remove_fabric_image(const Uuid& fabric, std::string_view slot) {
    return run("fabric.set_appearance", json{{"fabric", fabric.to_string()}, {slot, ""}}.dump());
}

bool Editor::set_print(const pattern::Print& print) {
    if (!(print.scale >= pattern::min_print_scale && print.scale <= pattern::max_print_scale)) {
        status_ = Message{"app.fabric.out_of_range_plain",
                          {{"min", format_value(pattern::min_print_scale)},
                           {"max", format_value(pattern::max_print_scale)}}};
        return false;
    }
    return run("print.set", json{{"piece", print.piece.to_string()},
                                 {"offset_mm", json::array({print.offset_mm.x, print.offset_mm.y})},
                                 {"rotation_degrees", print.rotation_degrees},
                                 {"scale", print.scale}}
                                .dump());
}

bool Editor::reset_print(const Uuid& piece) {
    return run("print.reset", json{{"piece", piece.to_string()}}.dump());
}

} // namespace fuail::app::editor

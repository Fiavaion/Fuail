#include "fabric_json.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/pattern.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>

namespace fuail::fabric {

namespace {

using nlohmann::json;

constexpr std::array<ParameterInfo, 14> table{{
    {"density_g_m2", "g/m\xC2\xB2", 5.0, 2000.0, &Parameters::density_g_m2},
    {"thickness_mm", "mm", 0.01, 20.0, &Parameters::thickness_mm},
    {"stretch_warp_n_m", "N/m", 1.0, 1e6, &Parameters::stretch_warp_n_m},
    {"stretch_weft_n_m", "N/m", 1.0, 1e6, &Parameters::stretch_weft_n_m},
    {"shear_n_m", "N/m", 0.1, 1e6, &Parameters::shear_n_m},
    {"compression_ratio", "", 0.0, 1.0, &Parameters::compression_ratio},
    {"bending_warp_un_m", "\xC2\xB5N\xC2\xB7m", min_bending_un_m, max_bending_un_m,
     &Parameters::bending_warp_un_m},
    {"bending_weft_un_m", "\xC2\xB5N\xC2\xB7m", min_bending_un_m, max_bending_un_m,
     &Parameters::bending_weft_un_m},
    {"bend_stiffening", "", 0.0, 1.0, &Parameters::bend_stiffening},
    {"strain_limit_percent", "%", 0.5, 1000.0, &Parameters::strain_limit_percent},
    {"damping", "", 0.0, 1.0, &Parameters::damping},
    {"friction_body", "\xC2\xB5", 0.0, 2.0, &Parameters::friction_body},
    {"friction_cloth", "\xC2\xB5", 0.0, 2.0, &Parameters::friction_cloth},
    {"air_drag", "", 0.0, 1.0, &Parameters::air_drag},
}};

// `path` followed by ".name".
std::string child(const std::string& path, std::string_view name) {
    return std::string(path).append(".").append(name);
}

std::string key(std::string_view prefix, const char* problem) {
    return std::string(prefix).append(".error.").append(problem);
}

// YYYY-MM-DD with a month 01 to 12 and a day 01 to 31.
bool iso_date(const std::string& text) {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') {
        return false;
    }
    for (const std::size_t i : {0U, 1U, 2U, 3U, 5U, 6U, 8U, 9U}) {
        if (std::isdigit(static_cast<unsigned char>(text[i])) == 0) {
            return false;
        }
    }
    const int month = std::stoi(text.substr(5, 2));
    const int day = std::stoi(text.substr(8, 2));
    return month >= 1 && month <= 12 && day >= 1 && day <= 31;
}

// Type-checked reads; the first problem is kept and later reads return defaults.
class Reader {
public:
    Reader(std::string_view prefix, Message& error) : prefix_(prefix), error_(error) {}

    [[nodiscard]] bool ok() const { return error_.empty(); }
    void fail(const char* problem, const std::string& path) {
        if (ok()) {
            error_ = Message{key(prefix_, problem), {{"path", path}}};
        }
    }
    bool keys(const json& j, const std::string& path, std::initializer_list<const char*> required,
              std::initializer_list<const char*> optional = {}) {
        if (!j.is_object()) {
            fail("wrong_type", path);
            return false;
        }
        for (const char* k : required) {
            if (!j.contains(k)) {
                fail("missing", child(path, k));
                return false;
            }
        }
        for (const auto& [k, value] : j.items()) {
            const auto listed = [&k](std::initializer_list<const char*> list) {
                return std::any_of(list.begin(), list.end(),
                                   [&k](const char* name) { return k == name; });
            };
            if (!listed(required) && !listed(optional)) {
                fail("unknown_field", child(path, k));
                return false;
            }
        }
        return true;
    }
    double number(const json& j, const std::string& path) {
        if (!j.is_number()) {
            fail("wrong_type", path);
            return 0.0;
        }
        return j.get<double>();
    }
    std::string text(const json& j, const std::string& path) {
        if (!j.is_string()) {
            fail("wrong_type", path);
            return {};
        }
        return j.get<std::string>();
    }

private:
    std::string_view prefix_;
    Message& error_;
};

constexpr std::array<AppearanceNumber, 4> look_numbers{
    {{"opacity", 0.05, 1.0, &Appearance::opacity},
     {"print_width_mm", 1.0, 10000.0, &Appearance::print_width_mm},
     {"roughness", 0.0, 1.0, &Appearance::roughness},
     {"sheen_roughness", 0.0, 1.0, &Appearance::sheen_roughness}}};
struct LookColour {
    const char* key;
    Rgb Appearance::* value;
};
constexpr std::array<LookColour, 3> look_colours{
    {{"back", &Appearance::back}, {"front", &Appearance::front}, {"sheen", &Appearance::sheen}}};
struct LookImage {
    const char* key;
    std::string Appearance::* value;
};
constexpr double max_misfit_mm = 1000.0;
constexpr std::array<LookImage, 2> look_images{
    {{"normal_map", &Appearance::normal_map}, {"texture", &Appearance::texture}}};

json appearance_json(const Appearance& a, bool images) {
    json j = json::object();
    for (const LookColour& c : look_colours) {
        j[c.key] = a.*c.value;
    }
    for (const AppearanceNumber& n : look_numbers) {
        j[n.key] = a.*n.value;
    }
    for (const LookImage& i : look_images) {
        if (images && !(a.*i.value).empty()) {
            j[i.key] = a.*i.value;
        }
    }
    return j;
}

Appearance read_appearance(Reader& read, const json& j, const std::string& path, bool images) {
    Appearance a;
    if (!read.keys(
            j, path,
            {"back", "front", "sheen", "opacity", "print_width_mm", "roughness", "sheen_roughness"},
            {"normal_map", "texture"})) {
        return a;
    }
    for (const LookColour& c : look_colours) {
        const json& parts = j[c.key];
        const std::string at = child(path, c.key);
        if (!parts.is_array() || parts.size() != 3) {
            read.fail("wrong_type", at);
            return a;
        }
        for (std::size_t i = 0; i < 3; ++i) {
            (a.*c.value)[i] = read.number(parts[i], at);
        }
    }
    for (const AppearanceNumber& n : look_numbers) {
        a.*n.value = read.number(j[n.key], child(path, n.key));
    }
    for (const LookImage& i : look_images) {
        if (!j.contains(i.key)) {
            continue;
        }
        a.*i.value = read.text(j[i.key], child(path, i.key));
        if (!images || (a.*i.value).empty()) {
            read.fail("bad_value", child(path, i.key));
        }
    }
    return a;
}

PhotoEvidence read_photo(Reader& read, const json& j, const std::string& path, bool images) {
    PhotoEvidence out;
    if (!read.keys(j, path, {"high", "low", "misfit_mm"}, {"image"})) {
        return out;
    }
    out.misfit_mm = read.number(j["misfit_mm"], path + ".misfit_mm");
    out.low = read.number(j["low"], path + ".low");
    out.high = read.number(j["high"], path + ".high");
    if (j.contains("image")) {
        out.image = read.text(j["image"], path + ".image");
        if (!images || out.image.empty()) {
            read.fail("bad_value", path + ".image");
        }
    }
    return out;
}

// The older form's one provenance: {"status": "provisional"}, or "measured" with the date and the
// swatch of every value.
void read_provenance(Reader& read, const json& j, const std::string& path, Fabric& fabric) {
    if (!read.keys(j, path, {"status"}, {"date", "swatch"})) {
        return;
    }
    const std::string status = read.text(j["status"], path + ".status");
    if (status == "measured") {
        if (read.keys(j, path, {"status", "date", "swatch"})) {
            const Measurement test{read.text(j["date"], path + ".date"),
                                   read.text(j["swatch"], path + ".swatch"), std::nullopt};
            for (const ParameterInfo& p : table) {
                fabric.measured[p.key] = test;
            }
        }
    } else if (status == "provisional") {
        read.keys(j, path, {"status"});
    } else {
        read.fail("bad_value", path + ".status");
    }
}

} // namespace

std::span<const ParameterInfo> parameter_table() {
    return table;
}

std::span<const AppearanceNumber> appearance_numbers() {
    return look_numbers;
}

std::vector<std::string> images_of(const Fabric& fabric) {
    std::vector<std::string> out;
    const auto add = [&out](const std::string& name) {
        if (!name.empty() && std::ranges::find(out, name) == out.end()) {
            out.push_back(name);
        }
    };
    for (const LookImage& i : look_images) {
        add(fabric.appearance.*i.value);
    }
    for (const auto& [k, test] : fabric.measured) {
        if (test.photo) {
            add(test.photo->image);
        }
    }
    return out;
}

std::optional<Message> validate(const Fabric& fabric, std::string_view prefix,
                                const std::string& path) {
    const auto bad = [&](const std::string& at) {
        return Message{key(prefix, "bad_value"), {{"path", at}}};
    };
    if (fabric.name.empty() || !pattern::is_utf8(fabric.name)) {
        return bad(path + ".name");
    }
    for (const auto& [k, test] : fabric.measured) {
        const std::string at = std::string(path).append(".measured.").append(k);
        std::optional<double> value;
        if (k == bias_key) {
            value = fabric.parameters.bending_bias_un_m;
        }
        for (const ParameterInfo& p : table) {
            if (k == p.key) {
                value = fabric.parameters.*p.value;
            }
        }
        if (!value) {
            return bad(at);
        }
        if (!iso_date(test.date)) {
            return bad(at + ".date");
        }
        if (test.swatch.empty() || !pattern::is_utf8(test.swatch)) {
            return bad(at + ".swatch");
        }
        if (test.photo) {
            const PhotoEvidence& e = *test.photo;
            if (!pattern::is_utf8(e.image)) {
                return bad(at + ".photo.image");
            }
            if (!(e.misfit_mm >= 0.0 && e.misfit_mm <= max_misfit_mm)) {
                return bad(at + ".photo.misfit_mm");
            }
            if (!(e.low > 0.0 && e.low <= *value && *value <= e.high &&
                  e.high <= max_bending_un_m * 10.0)) {
                return bad(at + ".photo.low");
            }
        }
    }
    for (const ParameterInfo& p : table) {
        const double v = fabric.parameters.*p.value;
        if (!(v >= p.minimum && v <= p.maximum)) { // NaN fails too
            return bad(path + ".parameters." + p.key);
        }
    }
    if (const std::optional<double>& bias = fabric.parameters.bending_bias_un_m;
        bias && !(*bias >= min_bending_un_m && *bias <= max_bending_un_m)) {
        return bad(path + ".parameters." + bias_key);
    }
    for (const LookColour& c : look_colours) {
        for (const double part : fabric.appearance.*c.value) {
            if (!(part >= 0.0 && part <= 1.0)) {
                return bad(path + ".appearance." + c.key);
            }
        }
    }
    for (const AppearanceNumber& n : look_numbers) {
        const double v = fabric.appearance.*n.value;
        if (!(v >= n.minimum && v <= n.maximum)) {
            return bad(path + ".appearance." + n.key);
        }
    }
    for (const LookImage& i : look_images) {
        if (!pattern::is_utf8(fabric.appearance.*i.value)) {
            return bad(path + ".appearance." + i.key);
        }
    }
    return std::nullopt;
}

namespace detail {

json to_json(const Fabric& fabric, bool images) {
    json parameters = json::object();
    for (const ParameterInfo& p : table) {
        parameters[p.key] = fabric.parameters.*p.value;
    }
    if (fabric.parameters.bending_bias_un_m) {
        parameters[bias_key] = *fabric.parameters.bending_bias_un_m;
    }
    json measured = json::object();
    for (const auto& [k, test] : fabric.measured) {
        measured[k] = {{"date", test.date}, {"swatch", test.swatch}};
        if (test.photo) {
            json& photo = measured[k]["photo"];
            photo = {{"misfit_mm", test.photo->misfit_mm},
                     {"low", test.photo->low},
                     {"high", test.photo->high}};
            if (images && !test.photo->image.empty()) {
                photo["image"] = test.photo->image;
            }
        }
    }
    json out{{"name", fabric.name},
             {"measured", std::move(measured)},
             {"parameters", std::move(parameters)}};
    if (json look = appearance_json(fabric.appearance, images);
        look != appearance_json(Appearance{}, images)) {
        out["appearance"] = std::move(look);
    }
    return out;
}

std::optional<Fabric> from_json(const json& j, std::string_view prefix, const std::string& path,
                                std::initializer_list<const char*> extra, bool one_provenance,
                                bool images, Message& error) {
    Reader read(prefix, error);
    const char* const origin = one_provenance ? "provenance" : "measured";
    if (!j.is_object()) {
        read.fail("wrong_type", path);
        return std::nullopt;
    }
    for (const char* k : {"name", "parameters", origin}) {
        if (!j.contains(k)) {
            read.fail("missing", child(path, k));
            return std::nullopt;
        }
    }
    for (const auto& [k, value] : j.items()) {
        const bool known =
            k == "name" || k == "parameters" || k == origin ||
            (k == "appearance" && !one_provenance) ||
            std::any_of(extra.begin(), extra.end(), [&k](const char* name) { return k == name; });
        if (!known) {
            read.fail("unknown_field", child(path, k));
            return std::nullopt;
        }
    }
    Fabric fabric;
    fabric.name = read.text(j["name"], path + ".name");

    if (one_provenance) {
        read_provenance(read, j["provenance"], path + ".provenance", fabric);
    } else {
        const json& measured = j["measured"];
        const std::string at = path + ".measured";
        if (!measured.is_object()) {
            read.fail("wrong_type", at);
        } else {
            for (const auto& [k, value] : measured.items()) {
                const std::string entry = child(at, k);
                if (!read.keys(value, entry, {"date", "swatch"}, {"photo"})) {
                    break;
                }
                fabric.measured[k] = {
                    read.text(value["date"], entry + ".date"),
                    read.text(value["swatch"], entry + ".swatch"),
                    value.contains("photo")
                        ? std::optional(read_photo(read, value["photo"], entry + ".photo", images))
                        : std::nullopt};
            }
        }
    }

    const json& params = j["parameters"];
    const std::string params_path = path + ".parameters";
    if (read.ok() && !params.is_object()) {
        read.fail("wrong_type", params_path);
    }
    if (read.ok()) {
        for (const ParameterInfo& p : table) {
            if (!params.contains(p.key)) {
                read.fail("missing", child(params_path, p.key));
                break;
            }
            fabric.parameters.*p.value = read.number(params[p.key], child(params_path, p.key));
        }
    }
    if (read.ok()) {
        for (const auto& [k, value] : params.items()) {
            const bool known =
                k == bias_key || std::any_of(table.begin(), table.end(),
                                             [&k](const ParameterInfo& p) { return k == p.key; });
            if (!known) {
                read.fail("unknown_field", child(params_path, k));
                break;
            }
        }
        if (params.contains(bias_key)) {
            fabric.parameters.bending_bias_un_m =
                read.number(params[bias_key], child(params_path, bias_key));
        }
    }
    if (read.ok() && j.contains("appearance")) {
        fabric.appearance = read_appearance(read, j["appearance"], path + ".appearance", images);
    }
    if (!read.ok()) {
        return std::nullopt;
    }
    return fabric;
}

} // namespace detail

std::string to_fufab(const Fabric& fabric) {
    json root = detail::to_json(fabric, false);
    root["schema"] = fabric_schema;
    return root.dump(2) + "\n";
}

std::optional<Fabric> from_fufab(std::string_view text, Message& error) {
    const json root = json::parse(text.begin(), text.end(), nullptr, false);
    if (root.is_discarded()) {
        error = Message{"fabric.error.not_json", {}};
        return std::nullopt;
    }
    bool one_provenance = false; // schema 1
    if (root.is_object() && root.contains("schema")) {
        const json& schema = root["schema"];
        if (!schema.is_number_integer()) {
            error = Message{"fabric.error.wrong_type", {{"path", "fabric.schema"}}};
            return std::nullopt;
        }
        if (schema < 1 || schema > fabric_schema) {
            error = Message{"fabric.error.schema", {{"version", schema.dump()}}};
            return std::nullopt;
        }
        one_provenance = schema == 1;
    } else if (root.is_object()) {
        error = Message{"fabric.error.missing", {{"path", "fabric.schema"}}};
        return std::nullopt;
    }
    std::optional<Fabric> fabric =
        detail::from_json(root, "fabric", "fabric", {"schema"}, one_provenance, false, error);
    if (!fabric) {
        return std::nullopt;
    }
    if (std::optional<Message> invalid = validate(*fabric, "fabric", "fabric")) {
        error = *invalid;
        return std::nullopt;
    }
    return fabric;
}

} // namespace fuail::fabric

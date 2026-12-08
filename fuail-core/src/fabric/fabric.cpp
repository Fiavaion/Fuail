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

constexpr const char* provisional_name = "provisional";
constexpr const char* measured_name = "measured";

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

} // namespace

std::span<const ParameterInfo> parameter_table() {
    return table;
}

std::optional<Message> validate(const Fabric& fabric, std::string_view prefix,
                                const std::string& path) {
    const auto bad = [&](const std::string& at) {
        return Message{key(prefix, "bad_value"), {{"path", at}}};
    };
    if (fabric.name.empty() || !pattern::is_utf8(fabric.name)) {
        return bad(path + ".name");
    }
    if (fabric.provenance == Provenance::measured) {
        if (!iso_date(fabric.measured_on)) {
            return bad(path + ".provenance.date");
        }
        if (fabric.swatch.empty() || !pattern::is_utf8(fabric.swatch)) {
            return bad(path + ".provenance.swatch");
        }
    } else if (!fabric.measured_on.empty() || !fabric.swatch.empty()) {
        return bad(path + ".provenance");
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
    return std::nullopt;
}

namespace detail {

json to_json(const Fabric& fabric) {
    json parameters = json::object();
    for (const ParameterInfo& p : table) {
        parameters[p.key] = fabric.parameters.*p.value;
    }
    if (fabric.parameters.bending_bias_un_m) {
        parameters[bias_key] = *fabric.parameters.bending_bias_un_m;
    }
    json provenance{
        {"status", fabric.provenance == Provenance::measured ? measured_name : provisional_name}};
    if (fabric.provenance == Provenance::measured) {
        provenance["date"] = fabric.measured_on;
        provenance["swatch"] = fabric.swatch;
    }
    return {{"name", fabric.name},
            {"parameters", std::move(parameters)},
            {"provenance", std::move(provenance)}};
}

std::optional<Fabric> from_json(const json& j, std::string_view prefix, const std::string& path,
                                std::initializer_list<const char*> extra, Message& error) {
    Reader read(prefix, error);
    if (!j.is_object()) {
        read.fail("wrong_type", path);
        return std::nullopt;
    }
    for (const char* k : {"name", "parameters", "provenance"}) {
        if (!j.contains(k)) {
            read.fail("missing", child(path, k));
            return std::nullopt;
        }
    }
    for (const auto& [k, value] : j.items()) {
        const bool known =
            k == "name" || k == "parameters" || k == "provenance" ||
            std::any_of(extra.begin(), extra.end(), [&k](const char* name) { return k == name; });
        if (!known) {
            read.fail("unknown_field", child(path, k));
            return std::nullopt;
        }
    }
    Fabric fabric;
    fabric.name = read.text(j["name"], path + ".name");

    const json& prov = j["provenance"];
    const std::string prov_path = path + ".provenance";
    if (read.keys(prov, prov_path, {"status"}, {"date", "swatch"})) {
        const std::string status = read.text(prov["status"], prov_path + ".status");
        if (status == measured_name) {
            fabric.provenance = Provenance::measured;
            if (!read.keys(prov, prov_path, {"status", "date", "swatch"})) {
                return std::nullopt;
            }
            fabric.measured_on = read.text(prov["date"], prov_path + ".date");
            fabric.swatch = read.text(prov["swatch"], prov_path + ".swatch");
        } else if (status == provisional_name) {
            if (!read.keys(prov, prov_path, {"status"})) {
                return std::nullopt;
            }
        } else if (read.ok()) {
            read.fail("bad_value", prov_path + ".status");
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
    if (!read.ok()) {
        return std::nullopt;
    }
    return fabric;
}

} // namespace detail

std::string to_fufab(const Fabric& fabric) {
    json root = detail::to_json(fabric);
    root["schema"] = fabric_schema;
    return root.dump(2) + "\n";
}

std::optional<Fabric> from_fufab(std::string_view text, Message& error) {
    const json root = json::parse(text.begin(), text.end(), nullptr, false);
    if (root.is_discarded()) {
        error = Message{"fabric.error.not_json", {}};
        return std::nullopt;
    }
    if (root.is_object() && root.contains("schema")) {
        const json& schema = root["schema"];
        if (!schema.is_number_integer()) {
            error = Message{"fabric.error.wrong_type", {{"path", "fabric.schema"}}};
            return std::nullopt;
        }
        if (schema.get<std::int64_t>() != fabric_schema) {
            error = Message{"fabric.error.schema", {{"version", schema.dump()}}};
            return std::nullopt;
        }
    } else if (root.is_object()) {
        error = Message{"fabric.error.missing", {{"path", "fabric.schema"}}};
        return std::nullopt;
    }
    std::optional<Fabric> fabric = detail::from_json(root, "fabric", "fabric", {"schema"}, error);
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

#include <fuail/core/body_file.hpp>
#include <fuail/core/measure.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <set>
#include <string>
#include <system_error>
#include <utility>

namespace fuail::pattern {

namespace {

using nlohmann::json;

constexpr std::array<std::pair<Pose, const char*>, 3> pose_names{
    {{Pose::a, "a"}, {Pose::t, "t"}, {Pose::relaxed, "relaxed"}}};

Message at(const char* key, const std::string& path) {
    return Message{key, {{"path", path}}};
}

json numbers_json(const std::map<std::string, double>& values) {
    json out = json::object();
    for (const auto& [name, value] : values) {
        out[name] = value;
    }
    return out;
}

// Reads {name: number}; false after a problem.
bool read_numbers(const json& j, const std::string& path, std::map<std::string, double>& out,
                  Message& error) {
    if (!j.is_object()) {
        error = at("body.error.wrong_type", path);
        return false;
    }
    for (const auto& [name, value] : j.items()) {
        if (!value.is_number()) {
            error = at("body.error.wrong_type", std::string(path).append(".").append(name));
            return false;
        }
        out[name] = value.get<double>();
    }
    return true;
}

// --- CSV ----------------------------------------------------------------------------------------

using Record = std::vector<std::string>;

// RFC 4180 records: quoted cells may hold separators, line breaks and "" for a quote. Line ends
// are LF or CRLF.
std::vector<Record> csv_records(std::string_view text, char separator) {
    std::vector<Record> records;
    Record record;
    std::string cell;
    bool quoted = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        if (quoted) {
            if (ch == '"' && i + 1 < text.size() && text[i + 1] == '"') {
                cell += '"';
                ++i;
            } else if (ch == '"') {
                quoted = false;
            } else {
                cell += ch;
            }
        } else if (ch == '"') {
            quoted = true;
        } else if (ch == separator) {
            record.push_back(std::move(cell));
            cell.clear();
        } else if (ch == '\n' || ch == '\r') {
            if (ch == '\r' && i + 1 < text.size() && text[i + 1] == '\n') {
                ++i;
            }
            record.push_back(std::move(cell));
            cell.clear();
            records.push_back(std::move(record));
            record.clear();
        } else {
            cell += ch;
        }
    }
    if (!cell.empty() || !record.empty()) {
        record.push_back(std::move(cell));
        records.push_back(std::move(record));
    }
    return records;
}

// The separator: a semicolon when the header line has more of them than commas, outside quotes.
char guess_separator(std::string_view text) {
    std::size_t commas = 0;
    std::size_t semicolons = 0;
    bool quoted = false;
    for (const char ch : text) {
        if (ch == '"') {
            quoted = !quoted;
        } else if (!quoted && (ch == '\n' || ch == '\r')) {
            break;
        } else if (!quoted && ch == ',') {
            ++commas;
        } else if (!quoted && ch == ';') {
            ++semicolons;
        }
    }
    return semicolons > commas ? ';' : ',';
}

std::string trimmed(std::string_view s) {
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!s.empty() && space(s.front())) {
        s.remove_prefix(1);
    }
    while (!s.empty() && space(s.back())) {
        s.remove_suffix(1);
    }
    return std::string(s);
}

std::string lower(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

// A measurement column: its name and millimetres per unit.
struct Column {
    std::string name;
    double mm_per_unit = 1.0;
};

void report(SizeChart& chart, const char* key, std::size_t row, std::size_t column,
            const std::string& value) {
    Message m{key, {{"row", std::to_string(row)}, {"column", std::to_string(column)}}};
    if (is_utf8(value)) {
        m.args.emplace_back("value", value);
    }
    chart.problems.push_back({row, column, std::move(m)});
}

// Reads a header cell such as "High hip (cm)": a measurement name, spaces read as underscores,
// and a unit in brackets at the end. Reports the problem and returns nullopt on failure.
std::optional<Column> header_column(SizeChart& chart, const std::string& cell, std::size_t column) {
    const std::string text = trimmed(cell);
    const std::size_t open = text.rfind('(');
    if (open == std::string::npos || text.empty() || text.back() != ')') {
        report(chart, "size_chart.error.unknown_unit", 1, column, text);
        return std::nullopt;
    }
    std::string name = lower(trimmed(std::string_view(text).substr(0, open)));
    std::replace(name.begin(), name.end(), ' ', '_');
    if (std::find(measurement_names.begin(), measurement_names.end(), name) ==
        measurement_names.end()) {
        report(chart, "size_chart.error.unknown_column", 1, column, text);
        return std::nullopt;
    }
    const std::string unit =
        lower(trimmed(std::string_view(text).substr(open + 1, text.size() - open - 2)));
    constexpr std::array<std::pair<const char*, double>, 3> units{
        {{"mm", 1.0}, {"cm", 10.0}, {"in", 25.4}}};
    const auto found = std::find_if(units.begin(), units.end(),
                                    [&unit](const auto& u) { return unit == u.first; });
    if (found == units.end()) {
        report(chart, "size_chart.error.unknown_unit", 1, column, text);
        return std::nullopt;
    }
    return Column{name, found->second};
}

std::optional<double> parse_number(std::string text, bool decimal_comma) {
    if (decimal_comma) {
        std::replace(text.begin(), text.end(), ',', '.');
    }
    double value = 0.0;
    const char* end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    if (ec != std::errc{} || ptr != end || text.empty()) {
        return std::nullopt;
    }
    return value;
}

} // namespace

std::string to_fubody(const BodyPreset& preset) {
    json root{{"schema", body_file_schema},
              {"name", preset.name},
              {"parameters", numbers_json(preset.parameters)},
              {"pose", ""}};
    for (const auto& [pose, name] : pose_names) {
        if (pose == preset.pose) {
            root["pose"] = name;
        }
    }
    if (!preset.measurements.empty()) {
        root["measurements"] = numbers_json(preset.measurements);
    }
    return root.dump(2) + "\n";
}

std::optional<BodyPreset> from_fubody(std::string_view text, Message& error) {
    const json root = json::parse(text.begin(), text.end(), nullptr, false);
    if (root.is_discarded()) {
        error = Message{"body.error.not_json", {}};
        return std::nullopt;
    }
    if (!root.is_object()) {
        error = at("body.error.wrong_type", "body");
        return std::nullopt;
    }
    for (const char* key : {"schema", "name", "parameters", "pose"}) {
        if (!root.contains(key)) {
            error = at("body.error.missing", std::string("body.").append(key));
            return std::nullopt;
        }
    }
    const json& schema = root["schema"];
    if (!schema.is_number_integer()) {
        error = at("body.error.wrong_type", "body.schema");
        return std::nullopt;
    }
    if (schema.get<std::int64_t>() != body_file_schema) {
        error = Message{"body.error.schema", {{"version", schema.dump()}}};
        return std::nullopt;
    }
    for (const auto& [key, value] : root.items()) {
        if (key != "schema" && key != "name" && key != "parameters" && key != "pose" &&
            key != "measurements") {
            error = at("body.error.unknown_field", "body." + key);
            return std::nullopt;
        }
    }
    BodyPreset preset;
    if (!root["name"].is_string()) {
        error = at("body.error.wrong_type", "body.name");
        return std::nullopt;
    }
    preset.name = root["name"].get<std::string>();
    if (preset.name.empty() || !is_utf8(preset.name)) {
        error = at("body.error.bad_value", "body.name");
        return std::nullopt;
    }
    if (!read_numbers(root["parameters"], "body.parameters", preset.parameters, error) ||
        (root.contains("measurements") &&
         !read_numbers(root["measurements"], "body.measurements", preset.measurements, error))) {
        return std::nullopt;
    }
    if (!root["pose"].is_string()) {
        error = at("body.error.wrong_type", "body.pose");
        return std::nullopt;
    }
    const auto pose = std::find_if(pose_names.begin(), pose_names.end(), [&root](const auto& p) {
        return root["pose"].get<std::string>() == p.second;
    });
    if (pose == pose_names.end()) {
        error = at("body.error.bad_value", "body.pose");
        return std::nullopt;
    }
    preset.pose = pose->first;
    Body body;
    body.parameters = preset.parameters;
    body.measurements = preset.measurements;
    body.pose = preset.pose;
    if (std::optional<Message> invalid = validate_body_shape(body, "body", "body")) {
        error = *invalid;
        return std::nullopt;
    }
    return preset;
}

SizeChart read_size_chart(std::string_view text) {
    SizeChart chart;
    constexpr std::string_view bom = "\xEF\xBB\xBF";
    if (text.starts_with(bom)) {
        text.remove_prefix(bom.size());
    }
    if (!is_utf8(text)) {
        chart.problems.push_back({0, 0, Message{"size_chart.error.encoding", {}}});
        return chart;
    }
    const char separator = guess_separator(text);
    const std::vector<Record> records = csv_records(text, separator);
    if (records.empty()) {
        chart.problems.push_back({0, 0, Message{"size_chart.error.empty", {}}});
        return chart;
    }
    // Header: column index to measurement column, for the columns that can be read.
    std::map<std::size_t, Column> columns;
    std::set<std::string> seen;
    for (std::size_t k = 1; k < records[0].size(); ++k) {
        std::optional<Column> column = header_column(chart, records[0][k], k + 1);
        if (!column) {
            continue;
        }
        if (!seen.insert(column->name).second) {
            report(chart, "size_chart.error.duplicate_column", 1, k + 1, trimmed(records[0][k]));
            continue;
        }
        columns.emplace(k, std::move(*column));
    }
    for (std::size_t r = 1; r < records.size(); ++r) {
        const Record& record = records[r];
        const std::size_t row = r + 1;
        if (std::all_of(record.begin(), record.end(),
                        [](const std::string& cell) { return trimmed(cell).empty(); })) {
            continue;
        }
        SizeChartRow size;
        size.name = trimmed(record[0]);
        if (size.name.empty()) {
            report(chart, "size_chart.error.bad_cell", row, 1, size.name);
        }
        for (std::size_t k = 1; k < record.size(); ++k) {
            const std::string cell = trimmed(record[k]);
            if (cell.empty()) {
                continue;
            }
            const auto column = columns.find(k);
            if (column == columns.end()) {
                // Under a skipped header (already reported) or past the last one.
                if (k >= records[0].size()) {
                    report(chart, "size_chart.error.bad_cell", row, k + 1, cell);
                }
                continue;
            }
            const std::optional<double> value = parse_number(cell, separator == ';');
            if (!value) {
                report(chart, "size_chart.error.bad_cell", row, k + 1, cell);
                continue;
            }
            const double mm = *value * column->second.mm_per_unit;
            if (!(mm >= min_measurement_mm && mm <= max_measurement_mm)) {
                report(chart, "size_chart.error.out_of_range", row, k + 1, cell);
                continue;
            }
            size.measurements[column->second.name] = mm;
        }
        chart.rows.push_back(std::move(size));
    }
    return chart;
}

std::optional<BodyFit> fit_builtin_body(const std::map<std::string, double>& measurements,
                                        const std::map<std::string, double>& fixed) {
    static const std::optional<avatar::BodyModel> model = [] {
        std::string ignored;
        return avatar::BodyModel::builtin(ignored);
    }();
    if (!model) {
        return std::nullopt;
    }
    const std::optional<avatar::FitResult> result = avatar::fit(*model, measurements, fixed);
    if (!result) {
        return std::nullopt;
    }
    BodyFit out;
    for (std::size_t p = 0; p < result->values.size(); ++p) {
        // The fit keeps 1e-4; rounding again drops the float's tail from the stored number.
        out.parameters[model->parameters()[p].name] =
            std::round(static_cast<double>(result->values[p]) * 1e4) / 1e4;
    }
    out.unmet = result->unmet;
    return out;
}

} // namespace fuail::pattern

// Body presets (.fubody) and size charts (CSV) (FR-AVA-04, ADR 0007). Formats:
// docs/formats/body.md. Measurements are millimetres (D10), named as in
// docs/formats/measurements.md.
#pragma once

#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::pattern {

inline constexpr int body_file_schema = 1;

// A saved body: the built-in body's shape and pose with a name. The same values as a default
// scene.body, and checked by the same rules.
struct BodyPreset {
    std::string name;
    std::map<std::string, double> parameters;
    std::map<std::string, double> measurements; // the fit's targets, mm; may be empty
    Pose pose = Pose::a;

    friend bool operator==(const BodyPreset&, const BodyPreset&) = default;
};

// The .fubody text: sorted keys, shortest exact numbers, a final newline. The same preset always
// gives the same bytes.
[[nodiscard]] std::string to_fubody(const BodyPreset& preset);

// Reads a .fubody file. On any problem returns nullopt and sets `error` (a "body.error.*" key with
// its values); never throws.
[[nodiscard]] std::optional<BodyPreset> from_fubody(std::string_view text, Message& error);

// One size of a size chart: its name and the measurements given for it, converted to mm.
struct SizeChartRow {
    std::string name;
    std::map<std::string, double> measurements;

    friend bool operator==(const SizeChartRow&, const SizeChartRow&) = default;
};

// A problem in a size chart, at a 1-based row (the header is row 1) and column. `message` is a
// "size_chart.error.*" key with {row}, {column} and, where there is one, {value}.
struct SizeChartProblem {
    std::size_t row = 0;
    std::size_t column = 0;
    Message message;
};

struct SizeChart {
    std::vector<SizeChartRow> rows; // one per non-empty data row, in file order
    std::vector<SizeChartProblem> problems;
};

// Reads a size-chart CSV: UTF-8 with or without a byte order mark; cells separated by commas or,
// when the header has more semicolons than commas, semicolons (and then a decimal comma is
// accepted); cells may be quoted, with "" for a quote. The first column holds the size names. Each
// other header cell names a measurement and its unit, such as "waist (cm)", in mm, cm or in.
// A column with a bad header is skipped; a bad cell is skipped; empty cells and empty rows are
// skipped silently. Every problem is listed; nothing throws.
[[nodiscard]] SizeChart read_size_chart(std::string_view text);

// The built-in body fitted to measurements (FR-AVA-02; avatar::fit), as a scene body or a preset
// holds it: every parameter by name, rounded to 1e-4. `fixed` parameters are held at their
// values. `unmet` has a "body.fit.unmet.<measurement>" message for each measurement missed by
// more than its tolerance. This is how body.fit and each size-chart row get their parameters.
struct BodyFit {
    std::map<std::string, double> parameters;
    std::vector<Message> unmet;
};
// Nullopt if the built-in body cannot be read or a name is unknown.
[[nodiscard]] std::optional<BodyFit>
fit_builtin_body(const std::map<std::string, double>& measurements,
                 const std::map<std::string, double>& fixed = {});

} // namespace fuail::pattern

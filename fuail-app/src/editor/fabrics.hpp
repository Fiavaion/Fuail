// The Fabric panel's logic (FR-FAB-01, FR-FAB-02, FR-FAB-06): which fabric a piece is cut from,
// the editor's rows of parameters, values as shown and typed, and writing .fufab files. The edits
// themselves are Editor members, so they share its undo history. No UI library here.
#pragma once

#include <fuail/core/fabric.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/uuid.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::app::editor {

// The project fabric with this UUID; nullptr if there is none.
[[nodiscard]] const pattern::ProjectFabric* find_fabric(const pattern::Project& project,
                                                        const Uuid& id);

// The project fabric a piece is cut from; nullptr when it has none of its own and is cut from the
// default fabric (fabric::default_fabric(), ADR 0003).
[[nodiscard]] const pattern::ProjectFabric* piece_fabric(const pattern::Project& project,
                                                         const Uuid& piece);

// How many pieces are cut from the fabric; with nullopt, how many are cut from the default.
[[nodiscard]] std::size_t pieces_cut_from(const pattern::Project& project,
                                          const std::optional<Uuid>& fabric);

// One row of the fabric editor: a parameter of fabric::parameter_table(), or the optional bias
// bending stiffness, which the table leaves out.
struct FabricField {
    const char* key = "";  // its label is "fabric.param.<key>", its tooltip "<...>.tip"
    const char* unit = ""; // "" when dimensionless
    double minimum = 0.0;
    double maximum = 0.0;
    bool optional = false; // the bias: may be absent, and then the bias is interpolated
};

// Every row, in the order the editor shows them: the table, then the bias.
[[nodiscard]] std::vector<FabricField> fabric_fields();
// The row for a key; nullptr if there is none.
[[nodiscard]] const FabricField* find_field(std::string_view key);
// The fabric's value for the row; nullopt for an absent bias.
[[nodiscard]] std::optional<double> field_value(const fabric::Parameters& parameters,
                                                const FabricField& field);
// The string-table keys of the row's label and tooltip.
[[nodiscard]] std::string label_key(const FabricField& field);
[[nodiscard]] std::string tip_key(const FabricField& field);

// A value as shown in ranges and messages: plain decimal, no exponent, no trailing zeros, at most
// six decimal places ("1000000", "0.01", "2.5").
[[nodiscard]] std::string format_value(double value);
// The same to three significant figures: no table-top test gives more.
[[nodiscard]] std::string three_figures(double value);

// Why the value cannot be used for the row, or nullopt: "app.fabric.out_of_range" with {min},
// {max} and {unit}, or "app.fabric.out_of_range_plain" without {unit} for a dimensionless row.
// Not-a-number is out of range too.
[[nodiscard]] std::optional<Message> check_value(const FabricField& field, double value);

// Paths here are UTF-8 text, as typed (fuail/core/paths.hpp).

// Reads a .fufab file; on failure sets `error` as fabric::read_fufab does.
[[nodiscard]] std::optional<fabric::Fabric> import_fufab(const std::string& path, Message& error);

// Reads a fabric library folder, as fabric::read_library does.
[[nodiscard]] std::optional<std::vector<fabric::LibraryEntry>>
read_library(const std::string& folder, Message& error);

// A library entry's file name as UTF-8 text for showing.
[[nodiscard]] std::string file_name(const fabric::LibraryEntry& entry);

// Writes the fabric as a .fufab file (docs/formats/fabric.md). On failure returns
// "app.file.error.write" with the {path}.
[[nodiscard]] std::optional<Message> export_fufab(const fabric::Fabric& fabric,
                                                  const std::string& path);

} // namespace fuail::app::editor

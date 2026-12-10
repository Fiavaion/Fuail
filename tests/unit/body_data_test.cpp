// Body presets, size charts and the scene's body as a mesh (FR-AVA-01, FR-AVA-04, FR-AVA-07,
// ADR 0007).
#include <fuail/core/body_file.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <vector>

using fuail::Message;
using namespace fuail::pattern;
using nlohmann::json;

namespace {

BodyPreset sample_preset() {
    BodyPreset preset;
    preset.name = "Taille 38, Gúna";
    preset.parameters = {{"height", 0.3}, {"weight", -0.125}, {"gender", 0.0}};
    preset.measurements = {{"bust", 880.0}, {"waist", 700.5}, {"hip", 960.0}, {"height", 1680.0}};
    preset.pose = Pose::relaxed;
    return preset;
}

// The problems of a chart as (row, column, key).
struct Seen {
    std::size_t row;
    std::size_t column;
    std::string key;

    friend bool operator==(const Seen&, const Seen&) = default;
};

std::vector<Seen> problems_of(const SizeChart& chart) {
    std::vector<Seen> out;
    for (const SizeChartProblem& p : chart.problems) {
        out.push_back({p.row, p.column, p.message.key});
    }
    return out;
}

} // namespace

TEST_CASE("FR-AVA-04: a .fubody file round-trips to the same bytes") {
    const BodyPreset preset = sample_preset();
    const std::string text = to_fubody(preset);
    Message error;
    const std::optional<BodyPreset> read = from_fubody(text, error);
    REQUIRE_MESSAGE(read.has_value(), error.key);
    CHECK(*read == preset);
    CHECK(to_fubody(*read) == text);
    CHECK(text.back() == '\n');
    const json file = json::parse(text);
    CHECK(file["schema"] == 1);
    CHECK(file["pose"] == "relaxed");

    // Measurements are optional; without them the key is left out.
    BodyPreset bare = preset;
    bare.measurements.clear();
    const std::string bare_text = to_fubody(bare);
    CHECK(bare_text.find("measurements") == std::string::npos);
    const std::optional<BodyPreset> bare_read = from_fubody(bare_text, error);
    REQUIRE(bare_read.has_value());
    CHECK(*bare_read == bare);
    CHECK(to_fubody(*bare_read) == bare_text);
}

TEST_CASE("FR-AVA-04, NFR-QUAL-05: the .fubody reader refuses bad files with a string-table key") {
    const json good = json::parse(to_fubody(sample_preset()));
    const auto rejects = [](const std::string& text, const std::string& key) {
        Message error;
        CHECK_FALSE(from_fubody(text, error).has_value());
        CHECK(error.key == key);
    };
    const auto changed = [&good](auto set) {
        json file = good;
        set(file);
        return file.dump();
    };
    using J = json&;
    rejects("", "body.error.not_json");
    rejects("{", "body.error.not_json");
    rejects("[]", "body.error.wrong_type");
    rejects(changed([](J f) { f["schema"] = 2; }), "body.error.schema");
    rejects(changed([](J f) { f["schema"] = "1"; }), "body.error.wrong_type");
    for (const char* key : {"schema", "name", "parameters", "pose"}) {
        CAPTURE(key);
        rejects(changed([key](J f) { f.erase(key); }), "body.error.missing");
    }
    rejects(changed([](J f) { f["colour"] = "pink"; }), "body.error.unknown_field");
    rejects(changed([](J f) { f["name"] = 3; }), "body.error.wrong_type");
    rejects(changed([](J f) { f["name"] = ""; }), "body.error.bad_value");
    rejects(changed([](J f) { f["parameters"] = json::array(); }), "body.error.wrong_type");
    rejects(changed([](J f) { f["parameters"]["height"] = "tall"; }), "body.error.wrong_type");
    rejects(changed([](J f) { f["parameters"]["wingspan"] = 0.1; }), "body.error.bad_value");
    rejects(changed([](J f) { f["parameters"]["height"] = 1.5; }), "body.error.bad_value");
    rejects(changed([](J f) { f["measurements"] = 3; }), "body.error.wrong_type");
    rejects(changed([](J f) { f["measurements"]["chest"] = 900; }), "body.error.bad_value");
    rejects(changed([](J f) { f["measurements"]["waist"] = 0.5; }), "body.error.bad_value");
    rejects(changed([](J f) { f["measurements"]["waist"] = 3500; }), "body.error.bad_value");
    rejects(changed([](J f) { f["pose"] = "sitting"; }), "body.error.bad_value");
    rejects(changed([](J f) { f["pose"] = 0; }), "body.error.wrong_type");
    Message error;
    CHECK_FALSE(from_fubody(changed([](J f) { f["parameters"]["wingspan"] = 0.1; }), error));
    CHECK(error.args.at(0).second == "body.parameters.wingspan");
}

TEST_CASE("FR-AVA-04: a size chart reads one size per row, in millimetres") {
    // A byte order mark, CRLF line ends, mixed units and cases, a quoted name with a comma, an
    // empty cell and an empty line.
    const std::string csv = "\xEF\xBB\xBFSize,Waist (cm),HIP (in), high hip (mm),height (cm)\r\n"
                            "\"8, petite\",66,36,880,160\r\n"
                            "10,70.5,,900,165\r\n"
                            "\r\n"
                            "12,75,40,950,170\r\n";
    const SizeChart chart = read_size_chart(csv);
    CHECK(chart.problems.empty());
    REQUIRE(chart.rows.size() == 3);
    CHECK(chart.rows[0].name == "8, petite");
    CHECK(chart.rows[0].measurements.at("waist") == doctest::Approx(660.0));
    CHECK(chart.rows[0].measurements.at("hip") == doctest::Approx(914.4));
    CHECK(chart.rows[0].measurements.at("high_hip") == doctest::Approx(880.0));
    CHECK(chart.rows[0].measurements.at("height") == doctest::Approx(1600.0));
    CHECK(chart.rows[1].name == "10");
    CHECK(chart.rows[1].measurements.at("waist") == doctest::Approx(705.0));
    CHECK_FALSE(chart.rows[1].measurements.contains("hip")); // left empty
    CHECK(chart.rows[2].measurements.size() == 4);

    // Semicolons, with decimal commas, as some spreadsheets write; a quoted "" in a name.
    const SizeChart semicolons =
        read_size_chart("Gr\xC3\xB6\xC3\x9F"
                        "e;Bust (cm);Neck (cm)\n\"S \"\"slim\"\"\";86,5;35\nM;92;37");
    CHECK(semicolons.problems.empty());
    REQUIRE(semicolons.rows.size() == 2);
    CHECK(semicolons.rows[0].name == "S \"slim\"");
    CHECK(semicolons.rows[0].measurements.at("bust") == doctest::Approx(865.0));
    CHECK(semicolons.rows[1].measurements.at("neck") == doctest::Approx(370.0));
}

TEST_CASE("FR-AVA-04: size chart problems are reported by row and column") {
    const SizeChart chart = read_size_chart("Size,Waist (cm),Chest (cm),Hip (furlong),Hip,"
                                            "waist (mm),Calf (in)\n"
                                            "S,70,80,90,95,700,abc\n"
                                            "M,0.05,80,90,95,700,14\n"
                                            ",72,,,,,\n"
                                            "L,74,,,,,13,99\n");
    const std::vector<Seen> expected{
        {1, 3, "size_chart.error.unknown_column"},   // Chest
        {1, 4, "size_chart.error.unknown_unit"},     // furlong
        {1, 5, "size_chart.error.unknown_unit"},     // no unit
        {1, 6, "size_chart.error.duplicate_column"}, // waist again
        {2, 7, "size_chart.error.bad_cell"},         // abc
        {3, 2, "size_chart.error.out_of_range"},     // 0.5 mm
        {4, 1, "size_chart.error.bad_cell"},         // no size name
        {5, 8, "size_chart.error.bad_cell"},         // past the last column
    };
    CHECK(problems_of(chart) == expected);
    // The readable cells are still read.
    REQUIRE(chart.rows.size() == 4);
    CHECK(chart.rows[0].measurements == std::map<std::string, double>{{"waist", 700.0}});
    CHECK(chart.rows[1].measurements.at("calf") == doctest::Approx(355.6));
    CHECK_FALSE(chart.rows[1].measurements.contains("waist"));
    // Messages carry their place and the cell's text.
    const Message& first = chart.problems[0].message;
    CHECK(first.args == std::vector<std::pair<std::string, std::string>>{
                            {"row", "1"}, {"column", "3"}, {"value", "Chest (cm)"}});

    CHECK(problems_of(read_size_chart("")) == std::vector<Seen>{{0, 0, "size_chart.error.empty"}});
    CHECK(problems_of(read_size_chart("Size,Waist (cm)\nS,7\xFF\n")) ==
          std::vector<Seen>{{0, 0, "size_chart.error.encoding"}});
    // A quote left open runs to the end of the file, as RFC 4180 reads it.
    const SizeChart open_quote = read_size_chart("Size,Waist (cm)\n\"S,70\n");
    REQUIRE(open_quote.rows.size() == 1);
    CHECK(open_quote.rows[0].name == "S,70");
}

TEST_CASE("FR-AVA-01, FR-AVA-07, ADR 0007: the scene's body is shaped by its parameters and an "
          "imported body placed by its transform") {
    std::map<std::string, std::vector<std::uint8_t>> files;
    Message error;
    const auto height = [](const fuail::sim::BodyMesh& mesh) {
        const auto [lo, hi] = std::minmax_element(
            mesh.positions.begin(), mesh.positions.end(),
            [](const fuail::sim::Vec3f& a, const fuail::sim::Vec3f& b) { return a.y < b.y; });
        return hi->y - lo->y;
    };
    const auto rest = fuail::sim::scene_body_mesh(Body{}, files, error);
    REQUIRE_MESSAGE(rest.has_value(), error.key);
    Body tall;
    tall.parameters["height"] = 1.0;
    const auto taller = fuail::sim::scene_body_mesh(tall, files, error);
    REQUIRE_MESSAGE(taller.has_value(), error.key);
    CHECK(height(*taller) > height(*rest) + 0.05F);

    // One triangle in millimetres, scaled by 2, turned a quarter about Y, moved by (100, 200, 300)
    // mm: (1000, 0, 0) mm becomes (0, 0, -2) m, then (0.1, 0.2, -1.7) m.
    const std::string obj = "v 1000 0 0\nv 0 1000 0\nv 0 0 1000\nf 1 2 3\n";
    files["bodies/tri.obj"] = std::vector<std::uint8_t>(obj.begin(), obj.end());
    Body mesh;
    mesh.source = BodySource::mesh;
    mesh.file = "bodies/tri.obj";
    mesh.transform = BodyTransform{{100, 200, 300}, {0, 90, 0}, 2.0};
    const auto placed = fuail::sim::scene_body_mesh(mesh, files, error);
    REQUIRE_MESSAGE(placed.has_value(), error.key);
    const fuail::sim::Vec3f p = placed->positions[0];
    CHECK(p.x == doctest::Approx(0.1).epsilon(1e-6));
    CHECK(p.y == doctest::Approx(0.2).epsilon(1e-6));
    CHECK(p.z == doctest::Approx(-1.7).epsilon(1e-6));

    // glTF and FBX bodies are valid project data but cannot be read yet.
    files["bodies/avatar.glb"] = {0x67, 0x6C, 0x54, 0x46};
    mesh.file = "bodies/avatar.glb";
    CHECK_FALSE(fuail::sim::scene_body_mesh(mesh, files, error).has_value());
    CHECK(error.key == "sim.error.body_format");
    CHECK(error.args.at(0).second == "bodies/avatar.glb");
}

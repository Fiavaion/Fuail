// Fabric parameters and the .fufab format (D7, FR-FAB-01, FR-FAB-06, ADR 0003).
#include <fuail/core/fabric.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/paths.hpp>

#include <doctest/doctest.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

using fuail::Message;
using namespace fuail::fabric;

namespace {

Fabric denim() {
    Fabric f;
    f.name = "Denim (12 oz twill)";
    f.parameters = {.density_g_m2 = 400,
                    .thickness_mm = 0.8,
                    .stretch_warp_n_m = 5000,
                    .stretch_weft_n_m = 4000,
                    .shear_n_m = 60,
                    .compression_ratio = 0.1,
                    .bending_warp_un_m = 120,
                    .bending_weft_un_m = 70,
                    .bending_bias_un_m = 80.5,
                    .bend_stiffening = 0.25,
                    .strain_limit_percent = 10,
                    .damping = 0.1,
                    .friction_body = 0.45,
                    .friction_cloth = 0.35,
                    .air_drag = 0.02};
    return f;
}

std::string read_text(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void write_text(const std::filesystem::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    out << text;
}

// A fresh, empty folder under the system temporary folder, removed when it goes out of scope.
class TempFolder {
public:
    explicit TempFolder(std::string_view name)
        : path_(std::filesystem::temp_directory_path() / name) {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }
    TempFolder(const TempFolder&) = delete;
    TempFolder& operator=(const TempFolder&) = delete;
    ~TempFolder() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    [[nodiscard]] const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

std::string replaced(std::string text, const std::string& from, const std::string& to) {
    const std::size_t at = text.find(from);
    REQUIRE(at != std::string::npos);
    return text.replace(at, from.size(), to);
}

} // namespace

TEST_CASE("D7, FR-FAB-01: every parameter has a unique key, a unit and a range") {
    std::set<std::string> keys;
    for (const ParameterInfo& p : parameter_table()) {
        CHECK(keys.insert(p.key).second);
        CHECK(p.minimum < p.maximum);
    }
    CHECK(keys.size() == 14);
    CHECK_FALSE(keys.contains(bias_key));
}

TEST_CASE("FR-FAB-06: a .fufab file round-trips to the same bytes") {
    for (Fabric f : {denim(), Fabric{}}) {
        if (f.name.empty()) { // a measured fabric with no bias value
            f = denim();
            f.parameters.bending_bias_un_m.reset();
            f.measured["density_g_m2"] = {"2026-12-08", "Swatch 4, lab stock"};
        }
        REQUIRE_FALSE(validate(f, "fabric", "fabric").has_value());
        const std::string text = to_fufab(f);
        CHECK(text.find("\"schema\": 2") != std::string::npos);
        CHECK(text.back() == '\n');
        Message error;
        const std::optional<Fabric> read = from_fufab(text, error);
        REQUIRE_MESSAGE(read.has_value(), error.key);
        CHECK(*read == f);
        CHECK(to_fufab(*read) == text);
    }
}

TEST_CASE("FR-FAB-06: the .fufab reader rejects bad files with a string-table key") {
    const std::string good = to_fufab(denim());
    const auto rejects = [](const std::string& text, const std::string& key) {
        Message error;
        CHECK_FALSE(from_fufab(text, error).has_value());
        CHECK(error.key == key);
    };
    rejects("", "fabric.error.not_json");
    rejects("[]", "fabric.error.wrong_type");
    rejects("{}", "fabric.error.missing");
    rejects(replaced(good, "\"schema\": 2", "\"schema\": 3"), "fabric.error.schema");
    rejects(replaced(good, "\"schema\": 2", "\"schema\": \"2\""), "fabric.error.wrong_type");
    rejects(replaced(good, "\"damping\": 0.1", "\"damping\": 2"), "fabric.error.bad_value");
    rejects(replaced(good, "\"damping\": 0.1", "\"damping\": \"0.1\""), "fabric.error.wrong_type");
    rejects(replaced(good, "\"damping\": 0.1,", ""), "fabric.error.missing");
    rejects(replaced(good, "\"damping\": 0.1", "\"damping\": 0.1, \"colour\": 1"),
            "fabric.error.unknown_field");
    rejects(replaced(good, "\"bending_bias_un_m\": 80.5", "\"bending_bias_un_m\": 0"),
            "fabric.error.bad_value");
    rejects(replaced(good, "\"name\": \"Denim (12 oz twill)\"", "\"name\": \"\""),
            "fabric.error.bad_value");
    // Each entry of `measured` names a value the fabric has, with a date and a swatch.
    const auto measured = [&good](const std::string& entry) {
        return replaced(good, "\"measured\": {}", "\"measured\": {" + entry + "}");
    };
    rejects(measured(R"("damping": {"date": "2026-12-08"})"), "fabric.error.missing");
    rejects(measured(R"("damping": {"date": "2026-12-08", "swatch": "A", "by": "B"})"),
            "fabric.error.unknown_field");
    rejects(measured(R"("damping": {"date": "2026-13-08", "swatch": "A"})"),
            "fabric.error.bad_value");
    rejects(measured(R"("damping": {"date": "2026-12-08", "swatch": ""})"),
            "fabric.error.bad_value");
    rejects(measured(R"("colour": {"date": "2026-12-08", "swatch": "A"})"),
            "fabric.error.bad_value");
    rejects(measured(R"("damping": 3)"), "fabric.error.wrong_type");
}

TEST_CASE("FR-FAB-03, FR-FAB-06: a schema 1 file, with one provenance for the whole fabric, still "
          "reads") {
    const auto older = [](const std::string& provenance) {
        return replaced(
            replaced(to_fufab(denim()), "\"measured\": {}", "\"provenance\": " + provenance),
            "\"schema\": 2", "\"schema\": 1");
    };
    Message error;
    const std::optional<Fabric> plain = from_fufab(older(R"({"status": "provisional"})"), error);
    REQUIRE_MESSAGE(plain.has_value(), error.key);
    CHECK(*plain == denim());
    const std::optional<Fabric> tested = from_fufab(
        older(R"({"status": "measured", "date": "2026-12-08", "swatch": "S-3"})"), error);
    REQUIRE_MESSAGE(tested.has_value(), error.key);
    CHECK(tested->measured.size() == parameter_table().size());
    CHECK(tested->measured.at("damping") == Measurement{"2026-12-08", "S-3"});
    for (const char* bad : {R"({"status": "guessed"})", R"({"status": "measured"})",
                            R"({"status": "provisional", "date": "2026-12-08"})"}) {
        CHECK_FALSE(from_fufab(older(bad), error).has_value());
    }
    // The two forms do not mix.
    CHECK_FALSE(from_fufab(replaced(to_fufab(denim()), "\"schema\": 2", "\"schema\": 1"), error)
                    .has_value());
}

namespace {

// PRD §4.5.1 (weight, thickness, bending), the class defaults of docs/milestones/m2-prep.md and
// the per-class compression ratios of docs/formats/fabric.md.
struct Expected {
    const char* id;
    Parameters parameters;
};

Parameters preset_values(double weight, double thickness, double warp, double weft,
                         std::array<double, 5> stretch_shear_limit, double friction_body,
                         double friction_cloth) {
    return {.density_g_m2 = weight,
            .thickness_mm = thickness,
            .stretch_warp_n_m = stretch_shear_limit[0],
            .stretch_weft_n_m = stretch_shear_limit[1],
            .shear_n_m = stretch_shear_limit[2],
            .compression_ratio = stretch_shear_limit[4],
            .bending_warp_un_m = warp,
            .bending_weft_un_m = weft,
            .bending_bias_un_m = std::nullopt,
            .bend_stiffening = 0.0,
            .strain_limit_percent = stretch_shear_limit[3],
            .damping = 0.1,
            .friction_body = friction_body,
            .friction_cloth = friction_cloth,
            .air_drag = 0.02};
}

} // namespace

TEST_CASE("FR-FAB-03: the twelve presets carry the PRD values, provisional, in PRD order") {
    // Stretch warp and weft, shear, strain limit, compression ratio.
    constexpr std::array<double, 5> firm{5000, 4000, 60, 10, 0.01};
    constexpr std::array<double, 5> slight_give{2500, 2000, 40, 15, 0.015};
    constexpr std::array<double, 5> mobile_bias{4000, 3500, 15, 10, 0.01};
    constexpr std::array<double, 5> sheer{2000, 1500, 20, 15, 0.01};
    constexpr std::array<double, 5> knit{600, 150, 20, 60, 0.03};
    constexpr std::array<double, 5> double_knit{500, 400, 50, 40, 0.1};
    const std::array<Expected, 12> expected{{
        {"calico", preset_values(150, 0.35, 15, 12, firm, 0.4, 0.3)},
        {"poplin", preset_values(115, 0.20, 6, 4, firm, 0.4, 0.3)},
        {"linen", preset_values(190, 0.40, 25, 20, firm, 0.4, 0.3)},
        {"denim", preset_values(400, 0.80, 120, 70, firm, 0.4, 0.3)},
        {"wool_suiting", preset_values(260, 0.45, 12, 10, slight_give, 0.4, 0.3)},
        {"wool_coating", preset_values(500, 1.8, 150, 130, slight_give, 0.4, 0.3)},
        {"satin", preset_values(90, 0.15, 2, 1.5, mobile_bias, 0.2, 0.15)},
        {"chiffon", preset_values(35, 0.08, 0.6, 0.5, sheer, 0.3, 0.2)},
        {"organza", preset_values(45, 0.10, 10, 8, firm, 0.3, 0.2)},
        {"viscose_lining", preset_values(80, 0.10, 2, 1.5, firm, 0.2, 0.15)},
        {"cotton_jersey", preset_values(160, 0.50, 2, 3, knit, 0.4, 0.3)},
        {"scuba", preset_values(300, 1.3, 50, 50, double_knit, 0.4, 0.3)},
    }};
    const fuail::i18n::Translator tr;
    REQUIRE(presets().size() == expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const Preset& p = presets()[i];
        CAPTURE(p.id);
        CHECK(std::string_view(p.id) == expected[i].id);
        CHECK(p.fabric.parameters == expected[i].parameters);
        CHECK(p.fabric.measured.empty());
        CHECK_FALSE(validate(p.fabric, "fabric", "fabric").has_value());
        CHECK(find_preset(p.id) == &p);
        const std::string name_key = std::string("fabric.preset.").append(p.id);
        for (const auto language : {fuail::i18n::Language::en, fuail::i18n::Language::ga}) {
            CHECK(tr.table(language).contains(name_key));
        }
        CHECK(tr.table(fuail::i18n::Language::en).get(name_key) == p.fabric.name);
        // The source file is exactly what to_fufab writes, so it round-trips byte for byte.
        const std::filesystem::path file =
            std::filesystem::path(FUAIL_FABRIC_DIR) / (std::string(p.id) + ".fufab");
        CHECK(read_text(file) == to_fufab(p.fabric));
    }
    CHECK(find_preset("tweed") == nullptr);
    CHECK(default_fabric() == find_preset("calico")->fabric);
}

TEST_CASE("FR-FAB-01: every parameter has a label and a tip in en and ga") {
    const fuail::i18n::Translator tr;
    std::vector<std::string> keys;
    for (const ParameterInfo& p : parameter_table()) {
        keys.emplace_back(p.key);
    }
    keys.emplace_back(bias_key);
    for (const std::string& key : keys) {
        for (const auto language : {fuail::i18n::Language::en, fuail::i18n::Language::ga}) {
            const std::string label = std::string("fabric.param.").append(key);
            CHECK_MESSAGE(tr.table(language).contains(label), label);
            CHECK_MESSAGE(tr.table(language).contains(label + ".tip"), label);
        }
    }
}

TEST_CASE("FR-FAB-06: paths convert to and from UTF-8 text") {
    const std::string irish = "Se\xC3\xA1n/S\xC3\xADoda.fufab"; // Seán/Síoda.fufab in UTF-8
    CHECK(fuail::path_text(fuail::to_path(irish)) == irish);
    CHECK(fuail::to_path(irish).filename().u8string() == u8"Síoda.fufab");
}

TEST_CASE("FR-FAB-06: command-line arguments arrive as UTF-8, non-ASCII paths included") {
#ifdef _WIN32
    // Split as Windows splits a command line; the program's own name is left out.
    const std::vector<std::string> args =
        fuail::utf8_arguments(L"fuail-app.exe --open \"C:\\Se\u00E1n\\S\u00EDoda 1.fuail\" "
                              L"--fabric-library \u00C9ire");
    REQUIRE(args.size() == 4);
    CHECK(args[0] == "--open");
    CHECK(args[1] == "C:\\Se\xC3\xA1n\\S\xC3\xADoda 1.fuail");
    CHECK(args[3] == "\xC3\x89ire"); // Éire
    CHECK(fuail::to_path(args[1]).filename().u8string() == u8"Síoda 1.fuail");
#else
    // Elsewhere argv is already UTF-8 and passes through unchanged.
    const std::array<const char*, 3> argv{"fuail-app", "--open", "Se\xC3\xA1n/S\xC3\xADoda.fuail"};
    const std::vector<std::string> args = fuail::utf8_arguments(3, argv.data());
    REQUIRE(args.size() == 2);
    CHECK(args[0] == "--open");
    CHECK(args[1] == "Se\xC3\xA1n/S\xC3\xADoda.fuail");
#endif
}

TEST_CASE("FR-FAB-06: a library folder lists its fabric files and reports bad ones") {
    const TempFolder folder("fuail-fabric-library-test");
    const std::filesystem::path& dir = folder.path();
    write_text(dir / "good.fufab", to_fufab(denim()));
    write_text(dir / "Upper.FUFAB", to_fufab(denim()));
    write_text(dir / "bad.fufab",
               replaced(to_fufab(denim()), "\"damping\": 0.1", "\"damping\": 9"));
    write_text(dir / "big.fufab", std::string(max_fufab_bytes + 1, ' '));
    write_text(dir / "notes.txt", "not a fabric");
    std::filesystem::create_directory(dir / "folder.fufab");
    std::filesystem::create_directory(dir / "sub");
    write_text(dir / "sub" / "nested.fufab", to_fufab(denim()));

    Message error;
    const auto entries = read_library(dir, error);
    REQUIRE_MESSAGE(entries.has_value(), error.key);
    REQUIRE(entries->size() == 4);
    // Sorted by the bytes of the file name: capitals first.
    CHECK((*entries)[0].path.filename() == "Upper.FUFAB");
    CHECK((*entries)[1].path.filename() == "bad.fufab");
    CHECK((*entries)[2].path.filename() == "big.fufab");
    CHECK((*entries)[3].path.filename() == "good.fufab");
    CHECK((*entries)[0].fabric == denim());
    CHECK((*entries)[1].error.key == "fabric.error.bad_value");
    CHECK_FALSE((*entries)[1].fabric.has_value());
    CHECK((*entries)[2].error.key == "fabric.library.error.too_large");
    CHECK((*entries)[3].fabric == denim());
    CHECK((*entries)[3].error.empty());

    CHECK(read_fufab(dir / "good.fufab", error) == denim());
    CHECK_FALSE(read_fufab(dir / "absent.fufab", error).has_value());
    CHECK(error.key == "fabric.library.error.read");

    CHECK_FALSE(read_library(dir / "absent", error).has_value());
    CHECK(error.key == "fabric.library.error.missing");
    CHECK_FALSE(read_library(dir / "notes.txt", error).has_value());
    CHECK(error.key == "fabric.library.error.not_folder");

    // A name that is not valid Unicode (a lone surrogate, possible only on Windows) is listed
    // and read like any other file, with U+FFFD where the bad unit was.
    if constexpr (std::is_same_v<std::filesystem::path::value_type, wchar_t>) {
        const TempFolder odd("fuail-fabric-library-odd-name");
        const std::filesystem::path name(
            std::wstring{L'x', wchar_t{0xDC80}, L'.', L'f', L'u', L'f', L'a', L'b'});
        write_text(odd.path() / name, to_fufab(denim()));
        const auto listed = read_library(odd.path(), error);
        REQUIRE_MESSAGE(listed.has_value(), error.key);
        REQUIRE(listed->size() == 1);
        CHECK((*listed)[0].fabric == denim());
        CHECK(fuail::path_text((*listed)[0].path.filename()) == "x\xEF\xBF\xBD.fufab");
    }

    // The shipped presets form a valid library too.
    const auto shipped = read_library(FUAIL_FABRIC_DIR, error);
    REQUIRE(shipped.has_value());
    CHECK(shipped->size() == presets().size());
    for (const LibraryEntry& e : *shipped) {
        CHECK(e.fabric.has_value());
    }
}

TEST_CASE("FR-FAB-07: a fabric's look is saved with it, and its images only in a project") {
    Fabric f = find_preset("denim")->fabric;
    CHECK(f.appearance != Appearance{});
    f.appearance.texture = "images/twill.png";
    fuail::Message error;
    std::optional<Fabric> read = from_fufab(to_fufab(f), error);
    REQUIRE_MESSAGE(read, error.key);
    CHECK(read->appearance.texture.empty());
    f.appearance.texture.clear();
    CHECK(*read == f);

    // The default look is not written, and a file without one reads as it.
    f.appearance = {};
    CHECK(to_fufab(f).find("appearance") == std::string::npos);
    read = from_fufab(to_fufab(f), error);
    REQUIRE(read);
    CHECK(read->appearance == Appearance{});

    f.appearance.opacity = 0.0;
    CHECK_FALSE(from_fufab(to_fufab(f), error));
    CHECK(error.key == "fabric.error.bad_value");
    CHECK(error.args[0].second == "fabric.appearance.opacity");
}

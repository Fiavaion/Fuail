// The Fabric panel's logic, driven as the panel drives it (FR-FAB-01, FR-FAB-02, FR-FAB-06;
// M2 prep criterion P7): which fabric a piece is cut from, adding, editing with range checks,
// the measured-to-provisional rule, assignment, undo, and .fufab export.
#include "editor/editor.hpp"
#include "editor/fabrics.hpp"
#include "editor/swatches.hpp"

#include <fuail/core/assist.hpp>
#include <fuail/core/fabric.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/paths.hpp>

#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <limits>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <thread>
#include <vector>

using namespace fuail;
using namespace fuail::app::editor;

namespace {

// An editor with one rectangle piece, selected.
Editor editor_with_piece() {
    Editor e;
    e.set_piece_name_format("Piece {number}");
    e.view().set_canvas({0.0, 0.0}, {800.0, 600.0});
    e.view().reset({250.0, 250.0}, 1.0);
    REQUIRE(e.key_press(Key::letter, {}, 'R'));
    e.click({100.0, 100.0});
    REQUIRE(e.project().pieces.size() == 1);
    e.select({.kind = SelectionKind::piece, .piece = e.project().pieces[0].id, .item = {}});
    REQUIRE(e.selected_piece() != nullptr);
    return e;
}

std::string status_key(const Editor& e) {
    return e.status() ? e.status()->key : std::string();
}

std::string arg(const Message& m, const std::string& name) {
    for (const auto& [n, v] : m.args) {
        if (n == name) {
            return v;
        }
    }
    return {};
}

} // namespace

TEST_CASE("FR-FAB-02: a piece with no fabric is cut from the default, calico") {
    Editor e = editor_with_piece();
    const Uuid piece = e.project().pieces[0].id;
    CHECK(piece_fabric(e.project(), piece) == nullptr);
    CHECK(pieces_cut_from(e.project(), std::nullopt) == 1);
    CHECK(fabric::default_fabric().name == fabric::find_preset("calico")->fabric.name);
}

TEST_CASE("FR-FAB-02: add a preset in the user's language, assign it, unassign it, undo") {
    Editor e = editor_with_piece();
    const Uuid piece = e.project().pieces[0].id;

    const std::optional<Uuid> denim = e.add_preset_fabric("denim", "Deinim");
    REQUIRE(denim);
    const pattern::ProjectFabric* f = find_fabric(e.project(), *denim);
    REQUIRE(f != nullptr);
    CHECK(f->fabric.name == "Deinim");
    CHECK(f->fabric.parameters == fabric::find_preset("denim")->fabric.parameters);
    CHECK(pieces_cut_from(e.project(), *denim) == 0);

    REQUIRE(e.assign_fabric(*denim));
    CHECK(piece_fabric(e.project(), piece) == find_fabric(e.project(), *denim));
    CHECK(pieces_cut_from(e.project(), *denim) == 1);
    CHECK(pieces_cut_from(e.project(), std::nullopt) == 0);

    REQUIRE(e.unassign_fabric());
    CHECK(piece_fabric(e.project(), piece) == nullptr);

    REQUIRE(e.undo()); // the unassign
    CHECK(pieces_cut_from(e.project(), *denim) == 1);
    REQUIRE(e.undo()); // the assign
    REQUIRE(e.undo()); // the add
    CHECK(e.project().fabrics.empty());
    REQUIRE(e.redo());
    CHECK(find_fabric(e.project(), *denim) != nullptr);

    // An unknown preset is refused and changes nothing.
    CHECK_FALSE(e.add_preset_fabric("no_such_cloth", ""));
    CHECK(e.project().fabrics.size() == 1);
}

TEST_CASE("FR-FAB-02: assigning needs a selected piece") {
    Editor e = editor_with_piece();
    const std::optional<Uuid> satin = e.add_preset_fabric("satin", "");
    REQUIRE(satin);
    e.select({});
    CHECK_FALSE(e.assign_fabric(*satin));
    CHECK(status_key(e) == "app.error.need_piece");
    CHECK_FALSE(e.unassign_fabric());
    CHECK(e.project().assignments.empty());
}

TEST_CASE("FR-FAB-01: every parameter is a row, then the optional bias, each with its strings") {
    const std::vector<FabricField> fields = fabric_fields();
    REQUIRE(fields.size() == fabric::parameter_table().size() + 1);
    CHECK(std::string(fields.back().key) == fabric::bias_key);
    CHECK(fields.back().optional);
    CHECK(std::string(fields.back().unit) == find_field("bending_warp_un_m")->unit);
    CHECK(find_field("no_such_parameter") == nullptr);

    const i18n::Translator tr;
    for (const FabricField& field : fields) {
        INFO(field.key);
        CHECK(field.minimum < field.maximum);
        for (const i18n::Language language : {i18n::Language::en, i18n::Language::ga}) {
            CHECK(tr.table(language).contains(label_key(field)));
            CHECK(tr.table(language).contains(tip_key(field)));
        }
    }

    const fabric::Parameters& calico = fabric::default_fabric().parameters;
    CHECK(field_value(calico, *find_field("density_g_m2")) == calico.density_g_m2);
    CHECK_FALSE(field_value(calico, *find_field(fabric::bias_key)));
}

TEST_CASE("FR-FAB-01: values are shown as plain decimals") {
    CHECK(format_value(1e6) == "1000000");
    CHECK(format_value(0.01) == "0.01");
    CHECK(format_value(2.5) == "2.5");
    CHECK(format_value(150.0) == "150");
    CHECK(format_value(0.0) == "0");
}

TEST_CASE("FR-FAB-01: an edit inside the range is a command; outside it is refused") {
    Editor e = editor_with_piece();
    const std::optional<Uuid> id = e.add_preset_fabric("calico", "Calico");
    REQUIRE(id);

    const Editor::FabricEdit done = e.set_fabric_parameter(*id, "density_g_m2", 180.0);
    CHECK(done.done);
    CHECK_FALSE(done.now_provisional);
    CHECK(find_fabric(e.project(), *id)->fabric.parameters.density_g_m2 == 180.0);

    // Above the range: refused before it reaches the core, with the range in the message.
    CHECK_FALSE(e.set_fabric_parameter(*id, "density_g_m2", 5000.0).done);
    REQUIRE(e.status());
    CHECK(e.status()->key == "app.fabric.out_of_range");
    CHECK(arg(*e.status(), "min") == "5");
    CHECK(arg(*e.status(), "max") == "2000");
    CHECK(arg(*e.status(), "unit") == "g/m\xC2\xB2");
    CHECK(find_fabric(e.project(), *id)->fabric.parameters.density_g_m2 == 180.0);

    // A dimensionless value says so without a unit; not-a-number is refused too.
    CHECK_FALSE(e.set_fabric_parameter(*id, "damping", 1.5).done);
    CHECK(status_key(e) == "app.fabric.out_of_range_plain");
    CHECK_FALSE(
        e.set_fabric_parameter(*id, "damping", std::numeric_limits<double>::quiet_NaN()).done);

    // The refusals added no step: one undo goes back to before the accepted edit.
    REQUIRE(e.undo());
    CHECK(find_fabric(e.project(), *id)->fabric.parameters.density_g_m2 == 150.0);
}

TEST_CASE("FR-FAB-01: the bias is set, then cleared so it is interpolated again") {
    Editor e = editor_with_piece();
    const std::optional<Uuid> id = e.add_preset_fabric("satin", "");
    REQUIRE(id);
    REQUIRE(e.set_fabric_parameter(*id, fabric::bias_key, 1.8).done);
    CHECK(find_fabric(e.project(), *id)->fabric.parameters.bending_bias_un_m == 1.8);
    REQUIRE(e.clear_fabric_bias(*id).done);
    CHECK_FALSE(find_fabric(e.project(), *id)->fabric.parameters.bending_bias_un_m);
    CHECK_FALSE(e.set_fabric_parameter(*id, fabric::bias_key, 0.0).done);
    CHECK(status_key(e) == "app.fabric.out_of_range");
}

TEST_CASE("FR-FAB-03: editing a measured value by hand makes it provisional, visibly") {
    Editor e = editor_with_piece();
    fabric::Fabric measured = fabric::default_fabric();
    measured.measured["density_g_m2"] = {"2026-12-01", "S-14"};
    const std::optional<Uuid> id = e.add_fabric(measured);
    REQUIRE(id);
    CHECK(find_fabric(e.project(), *id)->fabric == measured);

    // The same value again, and a rename, keep the tag.
    const double weight = measured.parameters.density_g_m2;
    const Editor::FabricEdit same = e.set_fabric_parameter(*id, "density_g_m2", weight);
    CHECK_FALSE(same.now_provisional);
    REQUIRE(e.rename_fabric(*id, "Lab calico"));
    CHECK(find_fabric(e.project(), *id)->fabric.measured.size() == 1);
    // A value that was provisional already says nothing.
    CHECK_FALSE(e.set_fabric_parameter(*id, "thickness_mm", 0.4).now_provisional);

    const Editor::FabricEdit changed = e.set_fabric_parameter(*id, "density_g_m2", weight + 10.0);
    CHECK(changed.done);
    CHECK(changed.now_provisional);
    const fabric::Fabric& now = find_fabric(e.project(), *id)->fabric;
    CHECK(now.measured.empty());

    REQUIRE(e.undo());
    CHECK(find_fabric(e.project(), *id)->fabric.measured.contains("density_g_m2"));
}

TEST_CASE("FR-FAB-02: rename, and delete returns its pieces to the default") {
    Editor e = editor_with_piece();
    const Uuid piece = e.project().pieces[0].id;
    const std::optional<Uuid> id = e.add_preset_fabric("poplin", "Poplin");
    REQUIRE(id);
    REQUIRE(e.assign_fabric(*id));

    CHECK_FALSE(e.rename_fabric(*id, ""));
    CHECK(status_key(e) == "app.fabric.error.empty_name");
    REQUIRE(e.rename_fabric(*id, "Shirting"));
    CHECK(find_fabric(e.project(), *id)->fabric.name == "Shirting");

    REQUIRE(e.delete_fabric(*id));
    CHECK(find_fabric(e.project(), *id) == nullptr);
    CHECK(piece_fabric(e.project(), piece) == nullptr);
    REQUIRE(e.undo());
    CHECK(piece_fabric(e.project(), piece) == find_fabric(e.project(), *id));
}

TEST_CASE("FR-FAB-06: export a fabric to .fufab, import it back as a new fabric") {
    Editor e = editor_with_piece();
    const std::optional<Uuid> id = e.add_preset_fabric("cotton_jersey", "Jersey");
    REQUIRE(id);
    REQUIRE(e.set_fabric_parameter(*id, fabric::bias_key, 2.5).done);
    const fabric::Fabric original = find_fabric(e.project(), *id)->fabric; // a copy: adding moves

    const std::string path =
        (std::filesystem::path(FUAIL_TEST_WORK_DIR) / "exported.fufab").string();
    REQUIRE_FALSE(export_fufab(original, path));
    Message error;
    const std::optional<fabric::Fabric> read = fabric::read_fufab(path, error);
    REQUIRE(read);
    CHECK(*read == original);

    const std::optional<Uuid> copy = e.add_fabric(*read);
    REQUIRE(copy);
    CHECK(*copy != *id);
    CHECK(find_fabric(e.project(), *copy)->fabric == original);

    const std::string nowhere =
        (std::filesystem::path(FUAIL_TEST_WORK_DIR) / "no_such_folder" / "x.fufab").string();
    const std::optional<Message> failed = export_fufab(original, nowhere);
    REQUIRE(failed);
    CHECK(failed->key == "app.file.error.write");
    CHECK(arg(*failed, "path") == nowhere);
}

TEST_CASE("FR-FAB-06: .fufab export, import and library read take UTF-8 paths with Irish names") {
    Editor e = editor_with_piece();
    const std::optional<Uuid> id = e.add_preset_fabric("satin", "Síoda");
    REQUIRE(id);
    const fabric::Fabric original = find_fabric(e.project(), *id)->fabric;

    // "Síoda" and "Seán.fufab" as UTF-8 bytes, as the panel's text fields hold them.
    const std::string folder =
        path_text(std::filesystem::path(FUAIL_TEST_WORK_DIR)) + "/S\xC3\xADoda";
    const std::string file = "Se\xC3\xA1n.fufab";
    std::filesystem::remove_all(to_path(folder));
    std::filesystem::create_directories(to_path(folder));
    const std::string path = folder + "/" + file;
    REQUIRE_FALSE(export_fufab(original, path));

    // The file on disk carries the Unicode name, not an ANSI misreading of the bytes.
    bool found = false;
    for (const std::filesystem::directory_entry& entry :
         std::filesystem::directory_iterator(to_path(folder))) {
        found = found || entry.path().filename().u8string() == u8"Seán.fufab";
    }
    CHECK(found);

    Message error;
    const std::optional<fabric::Fabric> read = import_fufab(path, error);
    REQUIRE(read);
    CHECK(*read == original);

    const std::optional<std::vector<fabric::LibraryEntry>> library = read_library(folder, error);
    REQUIRE(library);
    REQUIRE(library->size() == 1);
    CHECK(file_name(library->front()) == file);
    REQUIRE(library->front().fabric);
    CHECK(*library->front().fabric == original);
}

TEST_CASE(
    "FR-FAB-04, FR-FAB-05: measuring through the panel's logic, and the virtual tests that go "
    "with the readings") {
    Editor e = editor_with_piece();
    const std::optional<Uuid> id = e.add_preset_fabric("poplin", "Poplin");
    REQUIRE(id);
    fabric::Readings r;
    r.overhang_warp_mm = 35.0;
    CHECK(today().size() == 10);
    // The stiffness rests on the weight, which has only been guessed so far.
    CHECK_FALSE(e.measure_fabric(*id, today(), "Shelf 3", r));
    CHECK(status_key(e) == "fabric.measure.error.weigh_first");
    fabric::Readings weighed;
    weighed.swatch_width_mm = 100.0;
    weighed.swatch_length_mm = 100.0;
    weighed.swatch_weight_g = 1.2;
    REQUIRE(e.measure_fabric(*id, today(), "Shelf 3", weighed));
    REQUIRE(e.measure_fabric(*id, today(), "Shelf 3", r));
    const fabric::Fabric& f = find_fabric(e.project(), *id)->fabric;
    CHECK(f.measured.size() == 2);
    CHECK(f.measured.at("bending_warp_un_m") == fabric::Measurement{today(), "Shelf 3"});
    CHECK_FALSE(e.measure_fabric(*id, today(), "Shelf 3", {}));
    CHECK(status_key(e) == "fabric.measure.error.nothing");

    // Two cantilevers and the drape always; a hang test once its strip and weight are known.
    CHECK(plan_swatches(r).size() == 3);
    r.load_weft_g = 500.0;
    CHECK(plan_swatches(r).size() == 3);
    r.strip_width_mm = 50.0;
    r.strip_length_mm = 200.0;
    const std::vector<SwatchPlan> plans = plan_swatches(r);
    REQUIRE(plans.size() == 4);
    CHECK(plans[0].read == r.overhang_warp_mm);
    CHECK_FALSE(plans[1].read);
    CHECK(plans[2].setup.load_g == 500.0);

    // The first cantilever to its end, then stopped in the middle of the next.
    SwatchRun run;
    run.start(f.parameters, plans);
    while (run.results()[0].state == fuail::sim::SwatchState::running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    run.stop();
    CHECK_FALSE(run.running());
    const std::vector<SwatchRun::Result> results = run.results();
    CHECK(results[0].state == fuail::sim::SwatchState::settled);
    CHECK(std::abs(results[0].reading / 35.0 - 1.0) < 0.10);
    CHECK(results[1].state == fuail::sim::SwatchState::running);
    CHECK_FALSE(results[3].started);
}

TEST_CASE("FR-FAB-07, FR-VIS-02: the fabric's look and its print on a piece are undoable edits, "
          "and pictures travel in the project file") {
    Editor e = editor_with_piece();
    const std::optional<Uuid> id = e.add_preset_fabric("poplin", "Poplin");
    REQUIRE(id);
    const auto look = [&]() -> const fabric::Appearance& {
        return find_fabric(e.project(), *id)->fabric.appearance;
    };
    CHECK(e.set_look(*id, "front", fabric::Rgb{1.0, 0.5, 0.0}));
    CHECK(look().front == fabric::Rgb{1.0, 0.5, 0.0});
    CHECK(e.set_look(*id, "print_width_mm", 80.0));
    CHECK(look().print_width_mm == 80.0);
    CHECK_FALSE(e.set_look(*id, "opacity", 0.0));
    CHECK(status_key(e) == "app.fabric.out_of_range_plain");

    // The same picture twice is one file; another of the same name is a second.
    const fuail::Image red{2, 1, {255, 0, 0, 255, 255, 0, 0, 255}};
    const fuail::Image blue{1, 1, {0, 0, 255, 255}};
    REQUIRE(e.add_fabric_image(*id, "texture", "C:/pictures/Rós.jpg", red));
    CHECK(look().texture == "images/Rós.png");
    REQUIRE(e.add_fabric_image(*id, "texture", "Rós.png", red));
    CHECK(look().texture == "images/Rós.png");
    REQUIRE(e.add_fabric_image(*id, "normal_map", "Rós.png", blue));
    CHECK(look().normal_map == "images/Rós-2.png");
    CHECK(fuail::io::decode_png(e.files().at("images/Rós-2.png")) == blue);
    const std::size_t files = e.files().size();
    CHECK_FALSE(e.add_fabric_image(e.project().pieces.front().id, "texture", "other.png", blue));
    CHECK(e.files().size() == files);

    // A picture taken off stays for undo, but is not saved.
    REQUIRE(e.remove_fabric_image(*id, "normal_map"));
    CHECK(look().normal_map.empty());
    const std::string path = std::string(FUAIL_TEST_WORK_DIR) + "/look.fuail";
    REQUIRE_FALSE(e.save(path));
    Editor opened;
    REQUIRE_FALSE(opened.open(path));
    CHECK(opened.project() == e.project());
    CHECK(opened.files().contains("images/Rós.png"));
    CHECK_FALSE(opened.files().contains("images/Rós-2.png"));
    e.undo();
    CHECK(look().normal_map == "images/Rós-2.png");

    const Uuid piece = e.project().pieces.front().id;
    fuail::pattern::Print print{
        .piece = piece, .offset_mm = {5.0, -3.0}, .rotation_degrees = 45.0, .scale = 2.0};
    REQUIRE(e.set_print(print));
    CHECK(e.project().prints == std::vector{print});
    print.scale = 0.0;
    CHECK_FALSE(e.set_print(print));
    CHECK(status_key(e) == "app.fabric.out_of_range_plain");
    REQUIRE(e.reset_print(piece));
    CHECK(e.project().prints.empty());
}

TEST_CASE(
    "FR-AI-01: an estimate from a photo is one undoable step, and the photo is kept with it") {
    Editor e = editor_with_piece();
    const std::optional<Uuid> id = e.add_fabric(fuail::fabric::find_preset("calico")->fabric);
    REQUIRE(id);
    // A camera's picture is kept no larger than the eye needs.
    Image photo{.width = 4000, .height = 30, .rgba = {}};
    photo.rgba.assign(std::size_t{4} * 4000 * 30, 200);
    assist::BendingEstimate bending;
    bending.warp = {.value = 14.0, .low = 12.0, .high = 17.0};
    bending.weft = {.value = 11.0, .low = 9.0, .high = 13.0};
    bending.misfit_mm = 1.5;
    const auto fabric = [&]() -> const fuail::fabric::Fabric& {
        return e.project().fabrics.front().fabric;
    };
    const fuail::fabric::Fabric before = fabric();

    bending.weft.low = 12.0; // a band that does not hold its value
    CHECK_FALSE(
        e.measure_by_photo(*id, "2026-12-24", "Shelf 3", "drape.jpg", photo, bending, 10.6, 0.35));
    CHECK(fabric() == before);
    CHECK(e.files().empty());
    bending.weft.low = 9.0;
    REQUIRE(
        e.measure_by_photo(*id, "2026-12-24", "Shelf 3", "drape.jpg", photo, bending, 10.6, 0.35));
    CHECK(fabric().parameters.bending_warp_un_m == 14.0);
    CHECK(fabric().parameters.density_g_m2 == doctest::Approx(150.0).epsilon(0.001));
    const auto& evidence = fabric().measured.at("bending_warp_un_m").photo;
    REQUIRE(evidence.has_value());
    CHECK(evidence->low == 12.0);
    REQUIRE(e.files().contains(evidence->image));
    const std::optional<Image> kept = fuail::io::decode_png(e.files().at(evidence->image));
    REQUIRE(kept.has_value());
    CHECK(kept->width == 2000);

    const std::string path = std::string(FUAIL_TEST_WORK_DIR) + "/drape.fuail";
    REQUIRE_FALSE(e.save(path));
    Editor opened;
    REQUIRE_FALSE(opened.open(path));
    CHECK(opened.project() == e.project());
    CHECK(opened.files().contains(evidence->image));
    e.undo();
    CHECK(fabric() == before);
}

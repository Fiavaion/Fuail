// The user's own settings, shortcuts and unsaved work (FR-APP-02, FR-APP-04, FR-PAT-11,
// NFR-UX-03; M6 criteria C15, C16), headless.
#include "editor/keys.hpp"
#include "editor/program.hpp"
#include "editor/project_file.hpp"
#include "editor/recovery.hpp"
#include "editor/settings.hpp"

#include <fuail/core/paths.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <system_error>
#include <thread>
#include <vector>

using namespace fuail::app::editor;
namespace fs = std::filesystem;

namespace {

fs::path empty_folder(const char* name) {
    const fs::path folder = fuail::to_path(FUAIL_TEST_WORK_DIR) / name;
    fs::remove_all(folder);
    return folder;
}

std::ptrdiff_t files_in(const fs::path& folder) {
    std::error_code error;
    return std::distance(fs::directory_iterator(folder, error), fs::directory_iterator());
}

// As many frames as it takes for a write to end.
void minute(Recovery& recovery, const Editor& editor) {
    recovery.update(editor, Recovery::interval_s);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    recovery.update(editor, 0.0);
}

} // namespace

TEST_CASE("NFR-UX-03: no two actions share a standard shortcut where both work") {
    const Keys keys;
    for (const Action& action : actions()) {
        CAPTURE(action.id);
        CHECK(keys.holder(action.id, action.standard) == nullptr);
        CHECK(parse_chord(chord_text(action.standard)) == action.standard);
        CHECK(std::ranges::count(actions(), action.id, &Action::id) == 1);
    }
}

TEST_CASE("NFR-UX-03: a shortcut can be changed, unless another action has it") {
    Keys keys;
    CHECK(chord_text(keys.chord("save")) == "Ctrl+S");
    const Chord wanted{.key = "F9", .shift = true};
    REQUIRE(keys.set("save", wanted));
    CHECK(keys.chord("save") == wanted);

    CHECK_FALSE(keys.set("open", wanted));
    CHECK(keys.holder("open", wanted)->id == "save");
    CHECK(chord_text(keys.chord("open")) == "Ctrl+O");
    CHECK(keys.set("open", {.key = "S", .ctrl = true})); // free now

    // A tool and an action of the 3D view may share a letter, as G does.
    CHECK(keys.chord("view_grab").key == "G");
    CHECK(keys.set("view_grab", {.key = "T"}));
    CHECK(keys.set("undo", {}));
    CHECK(keys.chord("undo").key.empty());

    keys.reset();
    CHECK(keys == Keys{});
    CHECK_FALSE(parse_chord("Ctrl+Enter"));
    CHECK_FALSE(parse_chord("F13"));
    CHECK_FALSE(parse_chord("s"));
}

TEST_CASE("FR-APP-02, FR-APP-04: settings come back as they were left") {
    const fs::path folder = empty_folder("settings");
    CHECK(read_settings(folder) == Settings{}); // the first time

    Settings s;
    s.language = fuail::i18n::Language::ga;
    s.ui_scale = 1.5;
    s.theme = Theme::high_contrast;
    s.unit = Unit::inch;
    s.navigation = Navigation::maya;
    s.snap.grid = true;
    s.snap.grid_mm = 5.0;
    s.layout = Layout::motion;
    s.arrangements["motion"] = "[Window][###pattern]\nPos=0,0\n";
    REQUIRE(s.keys.set("save", {}));
    REQUIRE(s.keys.set("open", {.key = "S", .ctrl = true})); // two that swapped theirs
    REQUIRE(s.keys.set("save", {.key = "O", .ctrl = true}));
    REQUIRE_FALSE(write_settings(folder, s));
    CHECK(read_settings(folder) == s);
    CHECK(files_in(folder) == 1); // no half-written file
    fs::remove_all(folder);
}

TEST_CASE("FR-APP-04: damaged settings are the standard ones, value by value") {
    CHECK(parse_settings("") == Settings{});
    CHECK(parse_settings("[1]") == Settings{});
    const Settings s = parse_settings(
        R"({"schema":1,"language":"fr","ui_scale":90,"theme":7,"units":"cm","snap":[],
            "keys":{"save":"Ctrl+Enter","open":4,"nothing":"F2","undo":"Ctrl+S"},
            "layout":"kitchen","arrangements":{"sew":3,"kitchen":"x"}})");
    Settings expected;
    expected.unit = Unit::cm;
    CHECK(s == expected); // Ctrl+S is still Save's
}

TEST_CASE("FR-PAT-11: unsaved work is kept every minute and offered again after a crash") {
    const fs::path folder = empty_folder("recovery");
    const std::string saved = fuail::path_text(folder.parent_path() / "recovery-saved.fuail");
    Editor editor;
    {
        Recovery recovery(folder);
        minute(recovery, editor);
        CHECK(files_in(folder) == 0); // nothing to lose yet

        REQUIRE(editor.add_block("skirt", {.front = "Front", .back = "Back", .sleeve = {}}));
        recovery.update(editor, Recovery::interval_s / 2.0);
        CHECK(files_in(folder) == 0);
        minute(recovery, editor);
        CHECK(files_in(folder) == 2);
        CHECK_FALSE(recovery.error());
        CHECK(Recovery::left_behind(folder).empty()); // its program still runs

        REQUIRE_FALSE(editor.save(saved));
        minute(recovery, editor);
        CHECK(files_in(folder) == 0);

        editor.undo();
        minute(recovery, editor);
        REQUIRE(files_in(folder) == 2);
        // A crash: the files stay, with the number of a process that is no more.
        for (const auto& entry : fs::directory_iterator(folder)) {
            fs::copy(entry.path(),
                     folder.parent_path() / ("left" + entry.path().extension().string()),
                     fs::copy_options::overwrite_existing);
        }
        recovery.finish();
    }
    CHECK(files_in(folder) == 0); // the program ended as it should

    for (const char* name : {"left.fuail", "left.json"}) {
        fs::rename(folder.parent_path() / name, folder / name);
    }
    std::string note = *read_file(fuail::path_text(folder / "left.json"));
    const std::string number = std::to_string(this_process());
    note.replace(note.find(number), number.size(), "4294967294");
    REQUIRE_FALSE(write_file(fuail::path_text(folder / "left.json"), note));

    const std::vector<Unsaved> left = Recovery::left_behind(folder);
    REQUIRE(left.size() == 1);
    REQUIRE(left[0].project);
    CHECK(fs::path(*left[0].project) == fs::path(saved));
    CHECK(left[0].when.size() == 16);
    Editor next;
    REQUIRE_FALSE(next.recover(fuail::path_text(left[0].file), left[0].project));
    CHECK(next.project() == editor.project());
    CHECK(next.dirty());
    CHECK(next.path() == left[0].project);
    Recovery::discard(left[0]);
    CHECK(files_in(folder) == 0);
    fs::remove_all(folder);
    fs::remove(fuail::to_path(saved));
}

TEST_CASE("FR-PAT-11: work that cannot be kept says why") {
    const fs::path blocked = empty_folder("recovery-blocked");
    std::ofstream(blocked) << "a file where the folder should be";
    Editor editor;
    REQUIRE(editor.add_block("skirt", {.front = "Front", .back = "Back", .sleeve = {}}));
    Recovery recovery(blocked);
    minute(recovery, editor);
    REQUIRE(recovery.error());
    CHECK(recovery.error()->key == "app.file.error.write");
    fs::remove(blocked);
}

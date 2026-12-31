// The First garment steps (FR-APP-08): each is ticked off by what the student does, in order.
#include "editor/editor.hpp"
#include "editor/first_garment.hpp"

#include <fuail/core/samples.hpp>

#include <doctest/doctest.h>

#include <string>

using namespace fuail;
using namespace fuail::app;

TEST_CASE("FR-APP-08: the first garment steps follow the project from nothing to a saved garment") {
    editor::Editor e;
    editor::Progress progress;
    CHECK(editor::next_step(e.project(), progress) == 0);
    e.add_block("bodice", {.front = "Front", .back = "Back", .sleeve = "Sleeve"});
    // A block comes sewn and placed, so the cloth is next.
    REQUIRE_FALSE(e.project().seams.empty());
    CHECK(editor::next_step(e.project(), progress) == 3);

    pattern::Project loose = e.project();
    loose.seams.clear();
    CHECK(editor::next_step(loose, progress) == 1);
    loose = e.project();
    loose.scene.placements.pop_back(); // one piece not placed
    CHECK(editor::next_step(loose, progress) == 2);

    progress.draped = true; // in calico
    CHECK(editor::next_step(e.project(), progress) == 5);
    progress.fit_read = true;
    CHECK(editor::next_step(e.project(), progress) == 6);
    progress.saved = true;
    CHECK(editor::next_step(e.project(), progress) == editor::first_garment_steps().size());
}

TEST_CASE("FR-APP-08: the Garment panel asks for the pieces to be placed only while one is not") {
    editor::Editor e;
    const std::string placed = "app.drape.ready";
    const std::string to_place = "app.drape.ready_to_place";
    CHECK(editor::ready_key(e.project()) == to_place);
    e.add_block("bodice", {.front = "Front", .back = "Back", .sleeve = "Sleeve"});
    CHECK(editor::ready_key(e.project()) == placed);
    pattern::Project loose = e.project();
    loose.scene.placements.pop_back(); // one piece not placed
    CHECK(editor::ready_key(loose) == to_place);
    for (const char* const id : pattern::sample_ids()) {
        CAPTURE(id);
        e.open_sample(id);
        CHECK(editor::ready_key(e.project()) == placed);
    }
}

// The Fit panel's tutor, headless (FR-AI-02 stage 2; M6 C22), against a server on this computer.
// Windows only, as the connection is (TD-002).
#include "editor/editor.hpp"
#include "editor/tutor.hpp"

#include <fuail/core/fit.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/project_json.hpp>

#include <doctest/doctest.h>

#ifdef _WIN32

#include "../support/local_server.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace fuail;
using app::editor::Editor;
using app::editor::Tutor;
using nlohmann::json;
using test::http;
using test::LocalServer;

// The T-shirt read as 20 mm too tight at the height of the middle of its front and back.
fit::Report tight(const pattern::Project& project) {
    fit::Finding f;
    f.kind = fit::FindingKind::tight;
    f.severity = 3.0;
    f.text = {"fit.finding.tight", {{"mm", "5"}, {"more", "20"}}};
    f.place = "fit.place.waist";
    f.amount = 20.0;
    for (std::size_t i = 0; i < 2; ++i) {
        const pattern::Piece& piece = project.pieces[i];
        f.pieces.push_back(piece.id);
        f.round.push_back({piece.id, pattern::outline_centre(piece)});
    }
    return {{}, {f}, {}};
}

std::string reply() {
    const json said{{"together", {{{"text", "The waist is too small."}, {"findings", {"F1"}}}}},
                    {"causes", {{{"text", "The collar is short."}, {"findings", {"F1"}}}}},
                    {"alterations", {{{"id", "A1"}, {"reason", "It is the only fault."}}}}};
    return http("200 OK", json{{"choices", {{{"message", {{"content", said.dump()}}}}}}}.dump());
}

void wait(Tutor& tutor) {
    for (int i = 0; tutor.asking() && i < 1000; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        tutor.update();
    }
    REQUIRE_FALSE(tutor.asking());
}

} // namespace

TEST_CASE("FR-AI-02: an alteration accepted is the one previewed, and one undo takes it back "
          "(M6 C22)") {
    Editor editor;
    editor.open_sample("t_shirt");
    const std::string before = pattern::to_json(editor.project());
    const LocalServer server({reply()});
    const i18n::Translator tr;
    Tutor tutor;
    tutor.ask(editor.project(), tight(editor.project()), {}, tr, {}, server.endpoint());
    CHECK(tutor.asking());
    wait(tutor);
    REQUIRE(tutor.answer() != nullptr);
    CHECK(tutor.answer()->together.size() == 1);
    CHECK(tutor.answer()->causes.empty()); // the T-shirt has no collar
    CHECK(tutor.answer()->dropped == 1);
    REQUIRE(tutor.answer()->choices.size() == 1);
    CHECK(pattern::to_json(editor.project()) == before); // nothing is done by itself

    const std::size_t chosen = tutor.answer()->choices[0].alteration;
    tutor.preview(chosen);
    CHECK(tutor.previewed() == chosen);
    const std::vector<pattern::Piece> shown = tutor.altered();
    REQUIRE(shown.size() == 2);
    CHECK(pattern::to_json(editor.project()) == before);

    CHECK(tutor.fits(editor.project()));
    REQUIRE(editor.alter(tutor.alterations()[chosen]));
    CHECK_FALSE(tutor.fits(editor.project()));
    for (const pattern::Piece& piece : shown) {
        const pattern::Piece* made = pattern::find_piece(editor.project(), piece.id);
        REQUIRE(made != nullptr);
        CHECK(*made == piece);
    }
    CHECK(pattern::to_json(editor.project()) != before);
    REQUIRE(editor.undo());
    CHECK(pattern::to_json(editor.project()) == before);
    CHECK(tutor.fits(editor.project())); // so it can be looked at, or made, again

    tutor.preview(std::nullopt);
    CHECK(tutor.altered().empty());
}

TEST_CASE("FR-AI-02: a tutor that cannot be reached says so, and one can stop waiting") {
    Editor editor;
    editor.open_sample("t_shirt");
    const fit::Report report = tight(editor.project());
    const i18n::Translator tr;
    Tutor tutor;
    {
        const LocalServer server({http("500 Internal Server Error", "")});
        tutor.ask(editor.project(), report, {}, tr, {}, server.endpoint());
        wait(tutor);
        CHECK(tutor.answer() == nullptr);
        REQUIRE(tutor.error());
        CHECK(tutor.error()->key == "endpoint.error.refused");
    }
    const LocalServer silent({""});
    tutor.ask(editor.project(), report, {}, tr, {}, silent.endpoint());
    CHECK_FALSE(tutor.error());
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    tutor.update();
    CHECK(tutor.asking());
    tutor.stop();
    CHECK_FALSE(tutor.asking());
    CHECK_FALSE(tutor.error());
}

#endif

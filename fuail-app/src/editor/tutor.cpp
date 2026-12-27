#include "tutor.hpp"

#include <fuail/core/commands.hpp>
#include <fuail/core/endpoint.hpp>

#include <algorithm>
#include <string>
#include <utility>

namespace fuail::app::editor {

void Tutor::ask(const pattern::Project& project, const fit::Report& report,
                std::span<const tutor::BodyLength> body, const i18n::Translator& tr,
                const fit::LengthUnit& unit, const AiEndpoint& endpoint) {
    stop();
    project_ = project;
    report_ = report;
    alterations_ = fit::alterations(project_, report_, UuidSource{});
    asked_ = std::chrono::steady_clock::now();
    stop_ = false;
    worker_ =
        std::async(std::launch::async,
                   [this, endpoint,
                    question = tutor::question(project_, report_, alterations_, body, tr, unit)] {
                       Reply out;
                       const std::optional<std::string> reply =
                           ask_endpoint(endpoint, tutor::request(question, endpoint.model), stop_,
                                        longest_wait_s, out.error);
                       if (reply) {
                           out.answer = tutor::read_answer(question, *reply, out.error);
                       }
                       return out;
                   });
}

void Tutor::stop() {
    stop_ = true;
    if (worker_.valid()) {
        worker_.get();
    }
    answer_.reset();
    error_.reset();
    preview(std::nullopt);
}

void Tutor::update() {
    if (!worker_.valid() ||
        worker_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        return;
    }
    Reply reply = worker_.get();
    answer_ = std::move(reply.answer);
    if (!answer_) {
        error_ = std::move(reply.error);
    }
}

double Tutor::waited_s() const {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - asked_).count();
}

void Tutor::preview(std::optional<std::size_t> alteration) {
    previewed_ = alteration;
    altered_.clear();
    if (!alteration) {
        return;
    }
    const fit::Alteration& a = alterations_.at(*alteration);
    pattern::Document trial(project_);
    static_cast<void>(trial.run("pattern.steps", fit::steps_json(a))); // it was tried when made
    // Of a linked pair both change, whichever the alteration names.
    for (const pattern::Piece& piece : trial.project().pieces) {
        const pattern::Piece* before = pattern::find_piece(project_, piece.id);
        const bool named = std::ranges::find(a.pieces, piece.id) != a.pieces.end();
        if (named || before == nullptr || !(*before == piece)) {
            altered_.push_back(piece);
        }
    }
}

} // namespace fuail::app::editor

// The Fit panel's tutor (FR-AI-02 stage 2, D23): asks the language model of the machine config
// about a fit report, off the window's thread, and keeps what of the answer passed the core's
// check, with the alterations it chose among and a preview of one. The report, the pattern and the
// alterations are those of the moment it was asked. No ImGui or Dawn here, so tests/app can drive
// it headless.
#pragma once

#include <fuail/core/alterations.hpp>
#include <fuail/core/fit.hpp>
#include <fuail/core/fit_words.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/machine_config.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/tutor.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <future>
#include <optional>
#include <span>
#include <vector>

namespace fuail::app::editor {

class Tutor {
public:
    static constexpr double longest_wait_s = 300.0; // a model on a slow computer thinks for minutes

    Tutor() = default;
    Tutor(const Tutor&) = delete;
    Tutor& operator=(const Tutor&) = delete;
    Tutor(Tutor&&) = delete;
    Tutor& operator=(Tutor&&) = delete;
    ~Tutor() { stop(); }

    // Asks in the translator's language about the garment of `project`, in place of any question or
    // answer there is.
    void ask(const pattern::Project& project, const fit::Report& report,
             std::span<const tutor::BodyLength> body, const i18n::Translator& tr,
             const fit::LengthUnit& unit, const AiEndpoint& endpoint);
    // Gives up waiting, and forgets the last answer.
    void stop();
    // Once a frame: takes up an answer that has come.
    void update();

    [[nodiscard]] bool asking() const { return worker_.valid(); }
    [[nodiscard]] double waited_s() const;
    [[nodiscard]] const tutor::Answer* answer() const { return answer_ ? &*answer_ : nullptr; }
    [[nodiscard]] const std::optional<Message>& error() const { return error_; }

    // What it was asked about.
    [[nodiscard]] const fit::Report& report() const { return report_; }
    [[nodiscard]] const pattern::Project& project() const { return project_; }
    [[nodiscard]] const std::vector<fit::Alteration>& alterations() const { return alterations_; }
    // Whether the pattern is still the one it was asked about, so that its alterations fit it.
    [[nodiscard]] bool fits(const pattern::Project& project) const { return project == project_; }

    // The alteration previewed on the pattern, if any.
    void preview(std::optional<std::size_t> alteration);
    [[nodiscard]] std::optional<std::size_t> previewed() const { return previewed_; }
    // Its pieces as it would leave them; empty without a preview.
    [[nodiscard]] const std::vector<pattern::Piece>& altered() const { return altered_; }

private:
    struct Reply {
        std::optional<tutor::Answer> answer;
        Message error;
    };

    pattern::Project project_;
    fit::Report report_;
    std::vector<fit::Alteration> alterations_;
    std::optional<tutor::Answer> answer_;
    std::optional<Message> error_;
    std::optional<std::size_t> previewed_;
    std::vector<pattern::Piece> altered_;
    std::chrono::steady_clock::time_point asked_;
    std::atomic<bool> stop_{false};
    std::future<Reply> worker_;
};

} // namespace fuail::app::editor

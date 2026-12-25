// The Fabric panel's section for measuring the chosen fabric (FR-FAB-04) and running the same
// tests on it in the simulation (FR-FAB-05), the two readings side by side.
#pragma once

#include "editor/editor.hpp"
#include "editor/swatches.hpp"

#include <fuail/core/fabric_tests.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/uuid.hpp>

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace fuail::app {

class FabricTestsSection {
public:
    // Draws the section for `fabric` into the current window. Readings typed for another fabric are
    // cleared, and its tests stopped.
    void draw(editor::Editor& editor, const i18n::Translator& tr,
              const pattern::ProjectFabric& fabric);
    // Whether the button for a photo of the draped swatch (FR-AI-01) was pressed on this frame.
    [[nodiscard]] bool wants_photo() const { return wants_photo_; }

private:
    void readings(const i18n::Translator& tr);
    void apply(editor::Editor& editor, const i18n::Translator& tr,
               const pattern::ProjectFabric& fabric);
    void virtual_tests(const i18n::Translator& tr, const pattern::ProjectFabric& fabric);
    // The typed readings; nullopt when a field holds something that is not a number.
    [[nodiscard]] std::optional<fabric::Readings> typed() const;

    static constexpr std::size_t readings_count = 17; // fabric::reading_table()
    std::optional<Uuid> fabric_;
    std::array<std::array<char, 32>, readings_count> fields_{};
    std::array<char, 16> date_{};
    std::array<char, 256> swatch_{};
    bool measured_ = false; // the last press of the button set values
    bool refused_ = false;  // or was refused, for the editor's status
    bool wants_photo_ = false;
    editor::SwatchRun run_;
};

} // namespace fuail::app

// The First garment window (FR-APP-08): the steps from a pattern to a garment on the body, ticked
// off as the project gets there. It stays open beside the work.
#pragma once

#include "editor/first_garment.hpp"
#include "editor/keys.hpp"

#include <fuail/core/i18n.hpp>

#include <cstddef>
#include <limits>

namespace fuail::app {

class FirstGarmentWindow {
public:
    void open() {
        shown_ = true;
        focus_ = true;
    }
    void draw(const i18n::Translator& tr, const editor::Keys& keys, const pattern::Project& project,
              const editor::Progress& progress);

private:
    bool shown_ = false;
    bool focus_ = false;
    std::size_t open_ = std::numeric_limits<std::size_t>::max(); // the step that was next
};

} // namespace fuail::app

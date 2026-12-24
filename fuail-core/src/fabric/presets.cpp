// The built-in fabrics (FR-FAB-03): fuail-core/fabrics/*.fufab, compiled in.
#include "embedded_fabrics.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/message.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace fuail::fabric {

namespace {

struct Embedded {
    const char* id;
    std::string_view (*text)();
};

// PRD §4.5.1 order.
constexpr std::array<Embedded, 12> embedded{{
    {"calico", detail::preset_calico},
    {"poplin", detail::preset_poplin},
    {"linen", detail::preset_linen},
    {"denim", detail::preset_denim},
    {"wool_suiting", detail::preset_wool_suiting},
    {"wool_coating", detail::preset_wool_coating},
    {"satin", detail::preset_satin},
    {"chiffon", detail::preset_chiffon},
    {"organza", detail::preset_organza},
    {"viscose_lining", detail::preset_viscose_lining},
    {"cotton_jersey", detail::preset_cotton_jersey},
    {"scuba", detail::preset_scuba},
}};
static_assert(std::string_view(embedded[0].id) == default_preset_id);

const std::vector<Preset>& loaded() {
    static const std::vector<Preset> list = [] {
        std::vector<Preset> out;
        for (const Embedded& e : embedded) {
            Message error;
            std::optional<Fabric> fabric = from_fufab(e.text(), error);
            if (!fabric) {
                // The files are fixed at build time and checked by the unit tests, so this is a
                // build defect, not a user error.
                std::abort();
            }
            out.push_back({e.id, std::move(*fabric)});
        }
        return out;
    }();
    return list;
}

} // namespace

std::span<const Preset> presets() {
    return loaded();
}

const Preset* find_preset(std::string_view id) {
    const std::vector<Preset>& list = loaded();
    const auto it =
        std::find_if(list.begin(), list.end(), [id](const Preset& p) { return id == p.id; });
    return it == list.end() ? nullptr : &*it;
}

const Fabric& default_fabric() {
    return loaded().front().fabric; // calico, by the static_assert above
}

} // namespace fuail::fabric

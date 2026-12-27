#include "embedded_licences.hpp"

#include <fuail/core/credits.hpp>

namespace fuail {

std::span<const Credit> credits() {
    static const auto all = detail::embedded_credits();
    return all;
}

} // namespace fuail

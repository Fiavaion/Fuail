#include <fuail/core/dxf.hpp>
#include <fuail/core/paths.hpp>
#include <fuail/core/pattern_import.hpp>
#include <fuail/core/svg.hpp>

#include <algorithm>
#include <utility>

namespace fuail::io {

std::vector<std::string> pattern_extensions() {
    return {"svg", "dxf"};
}

std::optional<PatternImport> import_pattern(std::string_view name, std::string_view bytes,
                                            UuidSource& ids, Message& error, i18n::Language names) {
    std::string extension = path_text(to_path(std::string(name)).extension());
    std::ranges::transform(extension, extension.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    if (extension == ".svg") {
        std::optional<SvgImport> r = import_svg(bytes, ids, error, names);
        if (!r) {
            return std::nullopt;
        }
        return PatternImport{std::move(r->pieces), std::move(r->warnings), r->mm_per_user_unit,
                             r->scale_from_file};
    }
    if (extension == ".dxf") {
        std::optional<pattern::DxfImport> r = pattern::import_dxf(bytes, ids, error, names);
        if (!r) {
            return std::nullopt;
        }
        return PatternImport{std::move(r->pieces), std::move(r->warnings), r->mm_per_unit,
                             r->units_from_file};
    }
    error = {"import.error.format", {}};
    return std::nullopt;
}

} // namespace fuail::io

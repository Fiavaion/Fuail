#include <fuail/core/dxf.hpp>
#include <fuail/core/garmentcode.hpp>
#include <fuail/core/paths.hpp>
#include <fuail/core/pattern_import.hpp>
#include <fuail/core/svg.hpp>

#include <algorithm>
#include <utility>

namespace fuail::io {

namespace {

// In lower case, with the dot.
std::string extension_of(std::string_view name) {
    std::string out = path_text(to_path(std::string(name)).extension());
    std::ranges::transform(out, out.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    return out;
}

} // namespace

bool is_pdf(std::string_view name) {
    return extension_of(name) == ".pdf";
}

std::vector<std::string> pattern_extensions() {
    return {"svg", "dxf", "pdf", "json"};
}

std::optional<PatternImport> import_pattern(std::string_view name, std::string_view bytes,
                                            UuidSource& ids, Message& error, i18n::Language names) {
    const std::string extension = extension_of(name);
    if (extension == ".svg") {
        std::optional<SvgImport> r = import_svg(bytes, ids, error, names);
        if (!r) {
            return std::nullopt;
        }
        return PatternImport{std::move(r->pieces),
                             {},
                             std::move(r->warnings),
                             r->mm_per_user_unit,
                             r->scale_from_file};
    }
    if (extension == ".dxf") {
        std::optional<pattern::DxfImport> r = pattern::import_dxf(bytes, ids, error, names);
        if (!r) {
            return std::nullopt;
        }
        return PatternImport{
            std::move(r->pieces), {}, std::move(r->warnings), r->mm_per_unit, r->units_from_file};
    }
    if (extension == ".pdf") {
        const std::optional<pdf::Drawing> drawing = pdf::read(bytes, error);
        if (!drawing) {
            return std::nullopt;
        }
        return import_pdf(*drawing, pdf::usual_choice(*drawing), ids, error, names);
    }
    if (extension == ".json") {
        std::optional<pattern::GarmentCodeImport> r =
            pattern::import_garmentcode(bytes, ids, error);
        if (!r) {
            return std::nullopt;
        }
        return PatternImport{std::move(r->pieces), std::move(r->seams), std::move(r->warnings),
                             r->mm_per_unit, r->units_from_file};
    }
    error = {"import.error.format", {}};
    return std::nullopt;
}

std::optional<PatternImport> import_pdf(const pdf::Drawing& drawing, const pdf::Choice& choice,
                                        UuidSource& ids, Message& error, i18n::Language names) {
    std::optional<pdf::Pieces> r = pdf::to_pieces(drawing, choice, ids, error, names);
    if (!r) {
        return std::nullopt;
    }
    PatternImport out{std::move(r->pieces), {}, drawing.warnings, 1.0, true};
    out.warnings.insert(out.warnings.end(), r->warnings.begin(), r->warnings.end());
    return out;
}

} // namespace fuail::io

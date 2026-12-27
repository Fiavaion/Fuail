#include <fuail/core/fit_words.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <format>

namespace fuail::fit {

namespace {

void join(std::string& list, const std::string& item) {
    list += (list.empty() ? "" : ", ") + item;
}

} // namespace

std::string length_words(double mm, const LengthUnit& unit) {
    // To the millimetre: the cloth is not read more finely than that.
    return std::format("{:.{}f}", (std::round(mm) + 0.0) * unit.per_mm, unit.decimals); // no "-0"
}

std::string where(const Finding& finding, const i18n::Translator& tr) {
    const std::string place(tr.get(finding.place));
    return finding.side.empty() ? place : place + ", " + std::string(tr.get(finding.side));
}

std::string words(const Finding& finding, const i18n::Translator& tr, const LengthUnit& unit) {
    Message message = finding.text;
    for (auto& [name, value] : message.args) {
        if (name == "mm" || name == "more") {
            value = length_words(std::strtod(value.c_str(), nullptr), unit);
        }
    }
    message.args.emplace_back("unit", unit.symbol);
    return tr.format(message);
}

std::string seam_names(const pattern::Project& project, const std::vector<Uuid>& seams,
                       const i18n::Translator& tr) {
    std::string out;
    for (std::size_t i = 0; i < project.seams.size(); ++i) {
        if (std::ranges::find(seams, project.seams[i].id) != seams.end()) {
            join(out, tr.format("app.seam.name", {{"number", std::to_string(i + 1)}}));
        }
    }
    return out;
}

std::string piece_names(const pattern::Project& project, const std::vector<Uuid>& pieces) {
    std::string out;
    for (auto id = pieces.begin(); id != pieces.end(); ++id) {
        const pattern::Piece* piece = pattern::find_piece(project, *id);
        if (piece != nullptr && std::find(pieces.begin(), id, *id) == id) {
            join(out, piece->name);
        }
    }
    return out;
}

std::string words(const Alteration& alteration, const pattern::Project& project,
                  const i18n::Translator& tr, const LengthUnit& unit) {
    const std::string seams = seam_names(project, alteration.seams, tr);
    const std::string pieces = piece_names(project, alteration.pieces);
    const std::string amount = length_words(alteration.amount, unit);
    const auto say = [&](const char* key) {
        return tr.format(
            key, {{"seams", seams}, {"pieces", pieces}, {"mm", amount}, {"unit", unit.symbol}});
    };
    switch (alteration.kind) {
    case AlterationKind::let_out:
        return say("fit.alteration.let_out");
    case AlterationKind::shorten:
        return say("fit.alteration.shorten");
    case AlterationKind::level_hem:
        return say("fit.alteration.level_hem");
    case AlterationKind::balance: {
        // The pieces come in pairs, the one that loses width first.
        std::vector<Uuid> from;
        std::vector<Uuid> to;
        for (std::size_t i = 0; i < alteration.pieces.size(); ++i) {
            (i % 2 == 0 ? from : to).push_back(alteration.pieces[i]);
        }
        return tr.format("fit.alteration.balance", {{"seams", seams},
                                                    {"from", piece_names(project, from)},
                                                    {"to", piece_names(project, to)},
                                                    {"mm", amount},
                                                    {"unit", unit.symbol}});
    }
    case AlterationKind::straighten:
        return tr.format("fit.alteration.straighten",
                         {{"pieces", pieces},
                          {"degrees", std::format("{:.0f}", std::round(alteration.amount))}});
    case AlterationKind::interface:
        return tr.format("fit.alteration.interface",
                         {{"pieces", pieces},
                          {"interfacing", tr.get("interfacing.preset." + alteration.interfacing)}});
    case AlterationKind::release:
        return say("fit.alteration.release");
    }
    return {};
}

} // namespace fuail::fit

// Seeded mutation fuzzing for the file readers (M1 criterion A5, NFR-QUAL-05): byte flips,
// truncation, deletion, duplication, splices of two inputs and number replacement. The same seed
// gives the same cases, so a crash reproduces from its case number.
#pragma once

#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::fuzz {

class Mutator {
public:
    explicit Mutator(std::uint64_t seed) : engine_(seed) {}

    // A mutated copy of one of `seeds`, with one to four mutations applied.
    std::string next(const std::vector<std::string>& seeds) {
        std::string text = seeds[pick(seeds.size())];
        const std::size_t count = 1 + pick(4);
        for (std::size_t i = 0; i < count; ++i) {
            mutate(text, seeds);
        }
        return text;
    }

private:
    std::mt19937_64 engine_;

    std::size_t pick(std::size_t n) {
        return n == 0 ? 0 : std::uniform_int_distribution<std::size_t>(0, n - 1)(engine_);
    }

    void mutate(std::string& text, const std::vector<std::string>& seeds) {
        static constexpr std::string_view numbers[] = {
            "0",         "-0",          "1e308", "-1e308",     "1e-320",
            "nan",       "inf",         "-1",    "4294967296", "999999999999999999999",
            "0.0000001", "-2147483649", ""};
        const std::size_t at = pick(text.size() + 1);
        switch (pick(7)) {
        case 0: // flip a byte
            if (!text.empty()) {
                text[pick(text.size())] = static_cast<char>(pick(256));
            }
            break;
        case 1: // truncate
            text.resize(at);
            break;
        case 2: // delete a run
            text.erase(at, pick(64));
            break;
        case 3: // duplicate a run
            if (at < text.size()) {
                text.insert(at, text.substr(at, pick(64)));
            }
            break;
        case 4: { // splice in part of another input
            const std::string& other = seeds[pick(seeds.size())];
            const std::size_t from = pick(other.size() + 1);
            text.insert(at, other.substr(from, pick(256)));
            break;
        }
        case 5: { // replace a run of digits with an extreme number
            std::size_t start = at;
            while (start < text.size() && (text[start] < '0' || text[start] > '9')) {
                ++start;
            }
            std::size_t end = start;
            while (end < text.size() && text[end] >= '0' && text[end] <= '9') {
                ++end;
            }
            text.replace(start, end - start, numbers[pick(std::size(numbers))]);
            break;
        }
        default: // insert a structural character
            text.insert(at, 1, "<>\"'{}[],:=&;\n\r\t\\/"[pick(19)]);
            break;
        }
    }
};

} // namespace fuail::fuzz

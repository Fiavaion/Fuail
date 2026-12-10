// fuail-app: the desktop application (D4). Every message comes from the string tables (D17);
// --lang picks the starting language and the Language menu switches it at runtime (FR-APP-03).
#include "application.hpp"

#include <fuail/core/i18n.hpp>
#include <fuail/core/paths.hpp>
#include <fuail/core/product.hpp>

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <format>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

using fuail::app::ExitCode;
using fuail::app::Options;
using fuail::i18n::Translator;

// A command-line mistake, reported once all arguments are read so --lang applies to it.
struct UsageError {
    std::string_view key;
    std::string_view option;
    std::string_view value;
};

std::optional<double> parse_ui_scale(std::string_view text) {
    const std::string copy(text);
    char* end = nullptr;
    const double value = std::strtod(copy.c_str(), &end);
    if (copy.empty() || end != copy.c_str() + copy.size() || !(value >= Options::min_ui_scale) ||
        !(value <= Options::max_ui_scale)) {
        return std::nullopt;
    }
    return value;
}

std::optional<int> parse_frames(std::string_view text) {
    int value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value < Options::min_frames ||
        value > Options::max_frames) {
        return std::nullopt;
    }
    return value;
}

void print_help(const Translator& tr, std::string_view program) {
    const std::string min_scale = std::format("{:.1f}", Options::min_ui_scale);
    const std::string max_scale = std::format("{:.1f}", Options::max_ui_scale);
    std::cout << tr.format("app.description", {{"product", fuail::product::display_name}}) << "\n\n"
              << tr.format("cli.usage", {{"program", program}}) << "\n\n"
              << tr.get("cli.options") << '\n'
              << "  --help                " << tr.get("cli.option.help") << '\n'
              << "  --lang en|ga          "
              << tr.format("cli.option.lang",
                           {{"english", tr.get("language.en")}, {"irish", tr.get("language.ga")}})
              << '\n'
              << "  --ui-scale S          "
              << tr.format("app.option.ui_scale", {{"min", min_scale}, {"max", max_scale}}) << '\n'
              << "  --open <file>         " << tr.get("app.option.open") << '\n'
              << "  --fabric-library <folder>\n"
              << "                        " << tr.get("app.option.fabric_library") << '\n'
              << "  --play                " << tr.get("app.option.play") << '\n'
              << "  --smoke-test          " << tr.get("app.option.smoke_test") << '\n'
              << "  --screenshot <file>   " << tr.get("app.option.screenshot") << '\n'
              << "  --frames N            "
              << tr.format("app.option.frames",
                           {{"min", std::to_string(Options::min_frames)},
                            {"max", std::to_string(Options::max_frames)},
                            {"default", std::to_string(Options::default_frames)}})
              << '\n';
}

ExitCode run(const std::vector<std::string>& arguments) {
    const std::vector<std::string_view> args(arguments.begin(), arguments.end());
    Translator tr;
    if (!tr.error().empty()) {
        std::cerr << tr.error();
        return ExitCode::failed;
    }

    const std::string program = std::string(fuail::product::identifier) + "-app";
    Options options;
    bool help = false;
    std::optional<UsageError> error;
    const auto fail = [&error](const UsageError& found) {
        if (!error) {
            error = found;
        }
    };
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        if (arg == "--help") {
            help = true;
            continue;
        }
        if (arg == "--smoke-test") {
            options.smoke_test = true;
            continue;
        }
        if (arg == "--play") {
            options.play = true;
            continue;
        }
        if (arg != "--lang" && arg != "--ui-scale" && arg != "--screenshot" && arg != "--frames" &&
            arg != "--open" && arg != "--fabric-library") {
            fail({"cli.error.unknown_option", arg, {}});
            continue;
        }
        if (i + 1 == args.size()) {
            fail({"cli.error.missing_value", arg, {}});
            continue;
        }
        const std::string_view value = args[++i];
        if (arg == "--lang") {
            if (const auto language = fuail::i18n::parse_language(value)) {
                tr.set_language(*language);
            } else {
                fail({"cli.error.unknown_language", arg, value});
            }
        } else if (arg == "--ui-scale") {
            if (const auto scale = parse_ui_scale(value)) {
                options.ui_scale = *scale;
            } else {
                fail({"app.error.invalid_value", arg, value});
            }
        } else if (arg == "--frames") {
            if (const auto frames = parse_frames(value)) {
                options.frames = *frames;
            } else {
                fail({"app.error.invalid_value", arg, value});
            }
        } else if (arg == "--open") {
            options.open = std::string(value);
        } else if (arg == "--fabric-library") {
            options.fabric_library = std::string(value);
        } else {
            options.screenshot = std::string(value);
        }
    }

    if (error) {
        std::cerr << tr.format(error->key, {{"option", error->option},
                                            {"value", error->value},
                                            {"language", error->value}})
                  << '\n'
                  << tr.format("cli.error.hint", {{"program", program}}) << '\n';
        return ExitCode::usage;
    }
    if (help) {
        print_help(tr, program);
        return ExitCode::ok;
    }
    return fuail::app::run_application(tr, options);
}

} // namespace

// NOLINTNEXTLINE(misc-const-correctness): the standard fixes main's signature.
int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    try {
        return static_cast<int>(run(fuail::utf8_arguments(argc, argv)));
    } catch (const std::exception& e) {
        std::fputs(e.what(), stderr);
        std::fputc('\n', stderr);
        return static_cast<int>(ExitCode::failed);
    }
}

// fuail-app: the desktop application (D4). Every message comes from the string tables (D17);
// --lang picks the starting language and the Language menu switches it at runtime (FR-APP-03).
#include "application.hpp"
#include "editor/settings.hpp"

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
#include <sstream>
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
    if (copy.empty() || end != copy.c_str() + copy.size() ||
        !(value >= fuail::app::editor::min_ui_scale) ||
        !(value <= fuail::app::editor::max_ui_scale)) {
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
    const std::string min_scale = std::format("{:.1f}", fuail::app::editor::min_ui_scale);
    const std::string max_scale = std::format("{:.1f}", fuail::app::editor::max_ui_scale);
    std::cout << tr.format("app.description", {{"product", fuail::product::display_name}}) << "\n\n"
              << tr.format("app.usage", {{"program", program}}) << "\n\n"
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
              << "  --profile <folder>    " << tr.get("app.option.profile") << '\n'
              << "  --machine-config <file>\n"
              << "                        " << tr.get("app.option.machine_config") << '\n'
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
            arg != "--open" && arg != "--fabric-library" && arg != "--profile" &&
            arg != "--machine-config") {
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
                options.language_given = true;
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
        } else if (arg == "--profile") {
            options.profile = std::string(value);
        } else if (arg == "--machine-config") {
            options.machine_config = std::string(value);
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

#ifdef _WIN32
// Where the messages go. The program has a window of its own and no console, so they go to what
// they were redirected to, or to the console it was started from. Started from the desktop it has
// neither: then what is said before a failure is shown in a message box.
class Messages {
public:
    Messages() {
        const HANDLE given = GetStdHandle(STD_ERROR_HANDLE);
        if (given != nullptr && given != INVALID_HANDLE_VALUE) {
            return;
        }
        if (AttachConsole(ATTACH_PARENT_PROCESS) != 0) {
            std::FILE* opened = nullptr;
            freopen_s(&opened, "CONOUT$", "w", stdout);
            freopen_s(&opened, "CONOUT$", "w", stderr);
            SetConsoleOutputCP(CP_UTF8);
            return;
        }
        shown_by_cerr_ = std::cerr.rdbuf(kept_.rdbuf());
    }
    ~Messages() {
        if (shown_by_cerr_ != nullptr) {
            std::cerr.rdbuf(shown_by_cerr_);
        }
    }
    Messages(const Messages&) = delete;
    Messages& operator=(const Messages&) = delete;
    Messages(Messages&&) = delete;
    Messages& operator=(Messages&&) = delete;

    void failed() const {
        if (shown_by_cerr_ != nullptr) {
            const std::wstring text = fuail::to_path(kept_.str()).native();
            const std::wstring title =
                fuail::to_path(std::string(fuail::product::display_name)).native();
            MessageBoxW(nullptr, text.c_str(), title.c_str(), MB_OK | MB_ICONERROR);
        }
    }

private:
    std::ostringstream kept_;
    std::streambuf* shown_by_cerr_ = nullptr;
};
#else
struct Messages {
    void failed() const {}
};
#endif

} // namespace

// NOLINTNEXTLINE(misc-const-correctness): the standard fixes main's signature.
int main(int argc, char** argv) {
    const Messages messages;
    ExitCode code = ExitCode::failed;
    try {
        code = run(fuail::utf8_arguments(argc, argv));
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
    }
    if (code != ExitCode::ok) {
        messages.failed();
    }
    return static_cast<int>(code);
}

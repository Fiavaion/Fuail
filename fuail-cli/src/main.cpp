// fuail-cli: headless command-line runner (FR-APP-09). Every message comes from the string
// tables (D17); --lang switches them (FR-APP-03).
#include <fuail/core/i18n.hpp>
#include <fuail/core/product.hpp>

#include <cstdint>
#include <cstdio>
#include <exception>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

using fuail::i18n::Translator;

enum class Action : std::uint8_t { help, version };

// A command-line mistake, reported once all arguments are read so --lang applies to it.
struct UsageError {
    std::string_view key;
    std::string_view placeholder;
    std::string_view value;
};

void print_help(const Translator& tr, std::string_view program) {
    std::cout << tr.format("cli.description", {{"product", fuail::product::display_name}}) << "\n\n"
              << tr.format("cli.usage", {{"program", program}}) << "\n\n"
              << tr.get("cli.options") << '\n'
              << "  --help        " << tr.get("cli.option.help") << '\n'
              << "  --version     " << tr.get("cli.option.version") << '\n'
              << "  --lang en|ga  "
              << tr.format("cli.option.lang",
                           {{"english", tr.get("language.en")}, {"irish", tr.get("language.ga")}})
              << '\n';
}

int run(std::span<char* const> argv) {
    const std::vector<std::string_view> args(argv.begin(), argv.end());
    Translator tr;
    if (!tr.error().empty()) {
        std::cerr << tr.error();
        return 1;
    }

    const std::string program = std::string(fuail::product::identifier) + "-cli";
    std::optional<Action> action;
    std::optional<UsageError> error;
    const auto fail = [&error](const UsageError& found) {
        if (!error) {
            error = found;
        }
    };
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        if (arg == "--help" || arg == "--version") {
            if (!action) {
                action = arg == "--help" ? Action::help : Action::version;
            }
        } else if (arg == "--lang") {
            if (i + 1 == args.size()) {
                fail({"cli.error.missing_value", "option", arg});
                continue;
            }
            const std::string_view code = args[++i];
            if (const auto language = fuail::i18n::parse_language(code)) {
                tr.set_language(*language);
            } else {
                fail({"cli.error.unknown_language", "language", code});
            }
        } else {
            fail({"cli.error.unknown_option", "option", arg});
        }
    }

    if (error) {
        std::cerr << tr.format(error->key, {{error->placeholder, error->value}}) << '\n'
                  << tr.format("cli.error.hint", {{"program", program}}) << '\n';
        return 2;
    }
    if (action == Action::version) {
        std::cout << fuail::product::display_name << ' ' << fuail::product::version << '\n';
    } else {
        print_help(tr, program);
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    try {
        return run(std::span<char* const>(argv, static_cast<std::size_t>(argc)).subspan(1));
    } catch (const std::exception& e) {
        std::fputs(e.what(), stderr);
        std::fputc('\n', stderr);
        return 1;
    }
}

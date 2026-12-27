// The machine's configuration (FR-APP-04, NFR-PLAT-05, D16; M6 criterion C16).
#include <fuail/core/machine_config.hpp>
#include <fuail/core/paths.hpp>

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <utility>

namespace fs = std::filesystem;

TEST_CASE("FR-APP-04: the machine file sets the library, FFmpeg, the language and the AI server") {
    fuail::Message error;
    const auto config = fuail::parse_machine_config(R"({
        "schema": 1, // comments are allowed
        "shared_library": "\\\\server\\fuail",
        "ffmpeg": "D:/Tools/ffmpeg/bin/ffmpeg.exe",
        "language": "ga",
        "update_notices": false,
        "ai": {"url": "http://localhost:11434/v1/", "model": "small", "ask_first": false}})",
                                                    error);
    REQUIRE(config);
    CHECK(config->shared_library == R"(\\server\fuail)");
    CHECK(config->ffmpeg == "D:/Tools/ffmpeg/bin/ffmpeg.exe");
    CHECK(config->language == fuail::i18n::Language::ga);
    CHECK_FALSE(config->update_notices);
    CHECK(config->ai == fuail::AiEndpoint{"http://localhost:11434/v1", "small", false});
}

TEST_CASE("FR-APP-04, D16: nothing set means no AI server") {
    fuail::Message error;
    CHECK(fuail::parse_machine_config(R"({"schema": 1})", error) == fuail::MachineConfig{});
    CHECK_FALSE(fuail::MachineConfig{}.ai);
    CHECK(fuail::read_machine_config(std::nullopt, error) == fuail::MachineConfig{});
    CHECK(error.empty());
}

TEST_CASE("FR-APP-04: a wrong value is named") {
    for (const auto& [json, key] :
         {std::pair{R"({})", "schema"}, std::pair{R"({"schema": 2})", "schema"},
          std::pair{R"({"schema": 1, "language": "fr"})", "language"},
          std::pair{R"({"schema": 1, "ffmpeg": 3})", "ffmpeg"},
          std::pair{R"({"schema": 1, "update_notices": "no"})", "update_notices"},
          std::pair{R"({"schema": 1, "ai": true})", "ai"},
          std::pair{R"({"schema": 1, "ai": {"url": "localhost", "model": "m"}})", "ai.url"},
          std::pair{R"({"schema": 1, "ai": {"url": "file:///x", "model": "m"}})", "ai.url"},
          std::pair{R"({"schema": 1, "ai": {"url": "http://x"}})", "ai.model"}}) {
        CAPTURE(json);
        fuail::Message error;
        CHECK_FALSE(fuail::parse_machine_config(json, error));
        CHECK(error.key == "config.error.value");
        REQUIRE(error.args.size() == 1);
        CHECK(error.args[0].second == key);
    }
    fuail::Message error;
    CHECK_FALSE(fuail::parse_machine_config("{", error));
    CHECK(error.key == "config.error.json");
}

TEST_CASE("FR-APP-04, NFR-PLAT-05: a read-only file beside the program is found and read") {
    const fs::path folder = fuail::to_path(FUAIL_TEST_WORK_DIR) / "machine";
    fs::remove_all(folder);
    fs::create_directories(folder);
    const fs::path file = folder / "machine.json";
    std::ofstream(file) << R"({"schema": 1, "language": "ga"})";
    fs::permissions(file, fs::perms::owner_read | fs::perms::group_read | fs::perms::others_read);
    CHECK(fuail::find_machine_config(folder) == file);
    fuail::Message error;
    CHECK(fuail::read_machine_config(file, error).language == fuail::i18n::Language::ga);
    CHECK(error.empty());
    fs::permissions(file, fs::perms::owner_all);
    std::ofstream(file) << "nonsense";
    CHECK(fuail::read_machine_config(file, error) == fuail::MachineConfig{});
    CHECK(error.key == "config.error.json");
    fs::remove_all(folder);
}

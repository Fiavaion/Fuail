// The .fuail container (D13, FR-APP-01, NFR-QUAL-05).
#include "../fuzz/mutator.hpp"

#include <fuail/core/commands.hpp>
#include <fuail/core/container.hpp>
#include <fuail/core/project_json.hpp>

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <miniz.h>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <random>
#include <string>
#include <utility>
#include <vector>

using namespace fuail;
using namespace fuail::pattern;

namespace {

std::vector<std::uint8_t> bytes_of(std::string_view s) {
    return {s.begin(), s.end()};
}

ProjectFile sample() {
    Document doc(Project{}, UuidSource(11));
    REQUIRE_FALSE(doc.run("piece.create_rectangle",
                          R"({"name":"Front","origin":[0,0],"width":100,"height":200})")
                      .has_value());
    REQUIRE_FALSE(doc.run("background.add",
                          R"({"image":"images/photo.png","origin":[0,0],"mm_per_pixel":0.5})")
                      .has_value());
    ProjectFile file;
    file.project = doc.project();
    file.files["images/photo.png"] = bytes_of("\x89PNG not really an image");
    file.files["maps/empty.bin"] = {};
    return file;
}

// A zip written directly with miniz, to make containers the writer would refuse.
std::vector<std::uint8_t> raw_zip(const std::vector<std::pair<std::string, std::string>>& entries) {
    mz_zip_archive zip{};
    REQUIRE(mz_zip_writer_init_heap(&zip, 0, 0));
    for (const auto& [name, data] : entries) {
        REQUIRE(
            mz_zip_writer_add_mem(&zip, name.c_str(), data.data(), data.size(), MZ_DEFAULT_LEVEL));
    }
    void* buffer = nullptr;
    std::size_t size = 0;
    REQUIRE(mz_zip_writer_finalize_heap_archive(&zip, &buffer, &size));
    const auto* first = static_cast<const std::uint8_t*>(buffer);
    std::vector<std::uint8_t> out(first, first + size);
    mz_free(buffer);
    mz_zip_writer_end(&zip);
    return out;
}

std::string read_key(const std::vector<std::uint8_t>& bytes) {
    Message error;
    const std::optional<ProjectFile> file = read_container(bytes, error);
    return file ? std::string() : error.key;
}

} // namespace

TEST_CASE("FR-APP-01: a project container round-trips to the same bytes") {
    const ProjectFile file = sample();
    Message error;
    const std::optional<std::vector<std::uint8_t>> bytes = write_container(file, error);
    REQUIRE(bytes.has_value());
    const std::optional<ProjectFile> read = read_container(*bytes, error);
    REQUIRE(read.has_value());
    CHECK(*read == file);
    const std::optional<std::vector<std::uint8_t>> again = write_container(*read, error);
    REQUIRE(again.has_value());
    CHECK(*again == *bytes);
}

TEST_CASE("FR-APP-01: the writer refuses what the reader would reject") {
    Message error;
    ProjectFile file = sample();
    file.files.erase("images/photo.png");
    CHECK_FALSE(write_container(file, error).has_value());
    CHECK(error.key == "container.error.missing_file");

    for (const char* name :
         {"../evil", "/abs", "a//b", "a/./b", "c:\\x", "dir/", "project.json", "tab\tname", ""}) {
        CAPTURE(std::string(name));
        ProjectFile bad = sample();
        bad.files[name] = {};
        CHECK_FALSE(write_container(bad, error).has_value());
        CHECK(error.key == "container.error.bad_name");
    }
    CHECK(valid_entry_name("images/caf\xc3\xa9.png")); // UTF-8 names are fine
}

TEST_CASE("FR-SIM-03, ADR 0005: a mesh body is an entry of the container") {
    ProjectFile file = sample();
    file.project.scene.body.source = BodySource::mesh;
    file.project.scene.body.file = "bodies/form.obj";
    Message error;
    CHECK_FALSE(write_container(file, error).has_value());
    CHECK(error.key == "container.error.missing_file");
    CHECK(error.args ==
          std::vector<std::pair<std::string, std::string>>{{"name", "bodies/form.obj"}});

    file.files["bodies/form.obj"] = bytes_of("v 0 0 0\n");
    const std::optional<std::vector<std::uint8_t>> bytes = write_container(file, error);
    REQUIRE(bytes.has_value());
    const std::optional<ProjectFile> read = read_container(*bytes, error);
    REQUIRE(read.has_value());
    CHECK(*read == file);

    // A container whose project names a body mesh it does not hold is refused on reading too.
    Message missing;
    CHECK_FALSE(
        read_container(
            raw_zip({{"project.json", to_json(file.project)}, {"images/photo.png", "x"}}), missing)
            .has_value());
    CHECK(missing.args ==
          std::vector<std::pair<std::string, std::string>>{{"name", "bodies/form.obj"}});
}

TEST_CASE("FR-APP-01: the reader rejects damaged and hostile containers") {
    const std::string json = R"({"backgrounds":[],"pieces":[],"schema":1,"units":"mm"})";

    CHECK(read_key(bytes_of("not a zip at all")) == "container.error.not_zip");
    CHECK(read_key({}) == "container.error.not_zip");
    CHECK(read_key(raw_zip({{"other.txt", "x"}})) == "container.error.no_project");
    CHECK(read_key(raw_zip({{"project.json", "{"}})) == "project.error.not_json");
    CHECK(read_key(raw_zip({{"project.json", json}})).empty());
    CHECK(read_key(raw_zip({{"project.json", json}, {"a/../../evil", "x"}})) ==
          "container.error.bad_name");
    CHECK(read_key(raw_zip({{"project.json", json}, {"x", "1"}, {"x", "2"}})) ==
          "container.error.duplicate");
    CHECK(read_key(raw_zip({{"project.json", json}, {"folder/", ""}})).empty());

    const std::string with_image =
        R"({"backgrounds":[{"id":"0b7a3c5e-1f2d-4c3b-9a8e-7d6c5b4a3f2e","image":"i.png",)"
        R"("locked":true,"mm_per_pixel":1,"opacity":1,"origin":[0,0],"rotation_degrees":0,)"
        R"("visible":true}],"pieces":[],"schema":1,"units":"mm"})";
    CHECK(read_key(raw_zip({{"project.json", with_image}})) == "container.error.missing_file");
    CHECK(read_key(raw_zip({{"project.json", with_image}, {"i.png", "x"}})).empty());

    // A corrupted byte inside the compressed data fails the CRC check.
    std::vector<std::uint8_t> zip = raw_zip({{"project.json", json + std::string(200, ' ')}});
    // The local header is 30 bytes plus the 12-byte name; the compressed data follows.
    zip[30 + 12 + 4] = static_cast<std::uint8_t>(zip[30 + 12 + 4] ^ 0xff);
    CHECK_FALSE(read_key(zip).empty());
}

namespace {

// Rewrites the uncompressed size the central directory claims for every entry named `name`.
void claim_size(std::vector<std::uint8_t>& zip, const std::string& name, std::uint32_t size) {
    for (std::size_t i = 0; i + 46 <= zip.size(); ++i) {
        if (zip[i] != 0x50 || zip[i + 1] != 0x4b || zip[i + 2] != 0x01 || zip[i + 3] != 0x02) {
            continue;
        }
        const std::size_t name_length = zip[i + 28] | (zip[i + 29] << 8U);
        if (std::string(zip.begin() + static_cast<std::ptrdiff_t>(i + 46),
                        zip.begin() + static_cast<std::ptrdiff_t>(i + 46 + name_length)) == name) {
            for (std::size_t b = 0; b < 4; ++b) {
                zip[i + 24 + b] = static_cast<std::uint8_t>(size >> (8U * b));
            }
        }
    }
}

// Bytes that deflate cannot shrink, so the packed size is about the real size.
std::string incompressible(std::size_t n, std::uint64_t seed) {
    std::mt19937_64 rng(seed);
    std::string out(n, '\0');
    for (char& c : out) {
        c = static_cast<char>(rng() & 0xffU);
    }
    return out;
}

} // namespace

TEST_CASE("NFR-QUAL-05: the reader refuses zip bombs from their declared sizes") {
    const std::string json = R"({"backgrounds":[],"pieces":[],"schema":1,"units":"mm"})";
    constexpr std::uint32_t mib = 1024U * 1024U;

    // More than deflate could ever expand 1000 bytes to.
    std::vector<std::uint8_t> zip =
        raw_zip({{"project.json", json}, {"a", incompressible(1000, 1)}});
    claim_size(zip, "a", 2 * mib);
    CHECK(read_key(zip) == "container.error.too_large");

    // A plausible ratio, but one entry over the 256 MiB limit.
    zip = raw_zip({{"project.json", json}, {"a", incompressible(400'000, 2)}});
    claim_size(zip, "a", 300 * mib);
    CHECK(read_key(zip) == "container.error.too_large");

    // Each entry within limits, but together over 1 GiB.
    std::vector<std::pair<std::string, std::string>> entries{{"project.json", json}};
    for (int i = 0; i < 5; ++i) {
        entries.emplace_back("m" + std::to_string(i),
                             incompressible(300'000, 10 + static_cast<std::uint64_t>(i)));
    }
    zip = raw_zip(entries);
    for (int i = 0; i < 5; ++i) {
        claim_size(zip, "m" + std::to_string(i), 250 * mib);
    }
    CHECK(read_key(zip) == "container.error.too_large");
}

TEST_CASE("NFR-QUAL-05: 10,000 mutated containers never crash the reader") {
    Message error;
    std::vector<std::string> seeds;
    for (const ProjectFile& file : {sample(), ProjectFile{}}) {
        const auto bytes = write_container(file, error);
        REQUIRE(bytes.has_value());
        seeds.emplace_back(bytes->begin(), bytes->end());
    }
    fuzz::Mutator mutate(20261207);
    int accepted = 0;
    for (int i = 0; i < 10'000; ++i) {
        const std::string text = mutate.next(seeds);
        const std::vector<std::uint8_t> bytes(text.begin(), text.end());
        if (const std::optional<ProjectFile> file = read_container(bytes, error)) {
            ++accepted;
            CHECK_FALSE(validate(file->project).has_value());
        }
    }
    MESSAGE("accepted " << accepted << " of 10000 mutated containers");
}

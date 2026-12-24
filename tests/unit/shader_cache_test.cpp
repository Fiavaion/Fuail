// The folder of compiled shaders (fuail-render, ShaderCache): what is stored comes back, and an
// unknown key, a clash of names or a damaged file is a miss.
#include "shader_cache.hpp"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

namespace {

using Bytes = std::vector<std::uint8_t>;

Bytes load(const fuail::render::ShaderCache& cache, const Bytes& key) {
    Bytes value(cache.load(key, {}));
    value.resize(cache.load(key, value));
    return value;
}

int check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAILED: %s\n", what);
    }
    return ok ? 0 : 1;
}

} // namespace

int main() {
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / "fuail-shader-cache-test";
    std::filesystem::remove_all(folder);
    const fuail::render::ShaderCache cache(folder);
    const Bytes key{1, 2, 3};
    const Bytes value{9, 8, 7, 6};
    int failures = check(load(cache, key).empty(), "an empty cache has nothing");
    cache.store(key, value);
    failures += check(load(cache, key) == value, "a stored value comes back");
    failures += check(load(cache, {1, 2}).empty(), "another key has none");
    const Bytes longer{5, 5, 5, 5, 5};
    cache.store(key, longer);
    failures += check(load(cache, key) == longer, "a second value replaces the first");
    Bytes small(2);
    failures += check(cache.load(key, small) == 0, "a value that does not fit is not copied");

    std::filesystem::path file;
    int files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(folder)) {
        file = entry.path();
        ++files;
    }
    failures += check(files == 1, "one file per key, and no parts left");
    {
        std::fstream damage(file, std::ios::binary | std::ios::in | std::ios::out);
        damage.seekp(-1, std::ios::end);
        damage.put('\0');
    }
    failures += check(load(cache, key).empty(), "a damaged file is a miss");
    std::filesystem::resize_file(file, 10);
    failures += check(load(cache, key).empty(), "a cut file is a miss");
    cache.store(key, value);
    failures += check(load(cache, key) == value, "and is replaced");
    std::filesystem::remove_all(folder);
    return failures == 0 ? 0 : 1;
}

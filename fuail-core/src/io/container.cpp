#include <fuail/core/container.hpp>
#include <fuail/core/project_json.hpp>
#include <fuail/core/property_maps.hpp>

#include <algorithm>
#include <memory>
#include <miniz.h>
#include <set>
#include <utility>

namespace fuail::pattern {

namespace {

constexpr const char* project_entry = "project.json";
constexpr std::size_t max_name_bytes = 255;
// Deflate cannot expand data by more than about 1032 to 1, so a larger claimed size is a lie.
constexpr std::uint64_t max_deflate_ratio = 1032;

Message named(const char* key, std::string_view name) {
    return Message{key, {{"name", std::string(name)}}};
}

// Owns an initialised miniz archive for the length of a scope.
class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> bytes)
        : ok_(mz_zip_reader_init_mem(&zip_, bytes.data(), bytes.size(), 0) != 0) {}
    ~Reader() {
        if (ok_) {
            mz_zip_reader_end(&zip_);
        }
    }
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    Reader(Reader&&) = delete;
    Reader& operator=(Reader&&) = delete;

    [[nodiscard]] bool ok() const { return ok_; }
    mz_zip_archive* get() { return &zip_; }

private:
    mz_zip_archive zip_{};
    bool ok_;
};

class Writer {
public:
    Writer() : ok_(mz_zip_writer_init_heap(&zip_, 0, 0) != 0) {}
    ~Writer() {
        if (ok_) {
            mz_zip_writer_end(&zip_);
        }
    }
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;
    Writer(Writer&&) = delete;
    Writer& operator=(Writer&&) = delete;

    bool add(const std::string& name, const void* data, std::size_t size) {
        return ok_ && mz_zip_writer_add_mem(&zip_, name.c_str(), data, size, MZ_DEFAULT_LEVEL) != 0;
    }
    std::optional<std::vector<std::uint8_t>> finish() {
        void* buffer = nullptr;
        std::size_t size = 0;
        if (!ok_ || mz_zip_writer_finalize_heap_archive(&zip_, &buffer, &size) == 0) {
            return std::nullopt;
        }
        const auto* first = static_cast<const std::uint8_t*>(buffer);
        std::vector<std::uint8_t> out(first, first + size);
        mz_free(buffer);
        return out;
    }

private:
    mz_zip_archive zip_{};
    bool ok_;
};

// The first file the project refers to (a background image, a fabric's, the body mesh, a recording)
// that is not among `files`, if any.
std::optional<std::string> missing_file(const ProjectFile& file) {
    for (const Background& b : file.project.backgrounds) {
        if (!file.files.contains(b.image)) {
            return b.image;
        }
    }
    for (const ProjectFabric& f : file.project.fabrics) {
        for (const std::string& image : fabric::images_of(f.fabric)) {
            if (!file.files.contains(image)) {
                return image;
            }
        }
    }
    const Body& body = file.project.scene.body;
    if (body.source == BodySource::mesh && !file.files.contains(body.file)) {
        return body.file;
    }
    for (const Recording& r : file.project.motion.recordings) {
        if (!file.files.contains(r.file)) {
            return r.file;
        }
    }
    return std::nullopt;
}

} // namespace

bool valid_entry_name(std::string_view name) {
    if (name.empty() || name.size() > max_name_bytes) {
        return false;
    }
    std::size_t start = 0;
    while (start <= name.size()) {
        const std::size_t end = std::min(name.find('/', start), name.size());
        const std::string_view segment = name.substr(start, end - start);
        if (segment.empty() || segment == "." || segment == "..") {
            return false;
        }
        start = end + 1;
    }
    return std::none_of(name.begin(), name.end(), [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return u < 0x20 || u == 0x7f || c == '\\' || c == ':';
    });
}

std::optional<std::vector<std::uint8_t>> write_container(const ProjectFile& file, Message& error) {
    if (std::optional<Message> invalid = validate(file.project)) {
        error = *invalid;
        return std::nullopt;
    }
    // The painted maps (ADR 0009) are written from the project, beside the files it refers to.
    std::map<std::string, std::vector<std::uint8_t>> entries = file.files;
    for (const PropertyMap& map : file.project.maps) {
        const std::string name = fabric::map_image_name(map);
        if (map.texels == nullptr) {
            error = named("container.error.missing_file", name);
            return std::nullopt;
        }
        entries.insert_or_assign(name, fabric::encode_png16(*map.texels));
    }
    if (entries.size() + 1 > container_max_entries) {
        error = Message{"container.error.too_large", {}};
        return std::nullopt;
    }
    std::uint64_t total = 0;
    for (const auto& [name, data] : entries) {
        if (!valid_entry_name(name) || name == project_entry) {
            error = named("container.error.bad_name", name);
            return std::nullopt;
        }
        total += data.size();
        if (data.size() > container_max_entry_bytes || total > container_max_total_bytes) {
            error = Message{"container.error.too_large", {}};
            return std::nullopt;
        }
    }
    if (const std::optional<std::string> missing = missing_file(file)) {
        error = named("container.error.missing_file", *missing);
        return std::nullopt;
    }
    const std::string text = to_json(file.project);
    Writer zip;
    bool ok = zip.add(project_entry, text.data(), text.size());
    for (const auto& [name, data] : entries) { // std::map: name order
        ok = ok && zip.add(name, data.data(), data.size());
    }
    std::optional<std::vector<std::uint8_t>> bytes = ok ? zip.finish() : std::nullopt;
    if (!bytes) {
        error = Message{"container.error.write", {}};
    }
    return bytes;
}

std::optional<ProjectFile> read_container(std::span<const std::uint8_t> bytes, Message& error) {
    Reader zip(bytes);
    if (!zip.ok()) {
        error = Message{"container.error.not_zip", {}};
        return std::nullopt;
    }
    const mz_uint count = mz_zip_reader_get_num_files(zip.get());
    if (count > container_max_entries) {
        error = Message{"container.error.too_large", {}};
        return std::nullopt;
    }
    // First every entry's name and declared size, so impossible sizes are refused before
    // anything is allocated or inflated; then the contents.
    struct Entry {
        mz_uint index;
        std::string name;
        std::uint64_t size;
    };
    std::vector<Entry> entries;
    std::set<std::string> seen;
    std::uint64_t total = 0;
    for (mz_uint i = 0; i < count; ++i) {
        mz_zip_archive_file_stat stat{};
        if (mz_zip_reader_file_stat(zip.get(), i, &stat) == 0) {
            error = Message{"container.error.damaged", {{"name", std::to_string(i)}}};
            return std::nullopt;
        }
        const char* const filename = stat.m_filename;
        const std::string name(filename,
                               std::find(filename, filename + sizeof(stat.m_filename), '\0'));
        if (stat.m_is_directory != 0) {
            continue; // some zip tools add folder entries; they hold nothing
        }
        if (!valid_entry_name(name)) {
            error = named("container.error.bad_name", name);
            return std::nullopt;
        }
        if (stat.m_is_encrypted != 0 || stat.m_is_supported == 0) {
            error = named("container.error.unsupported", name);
            return std::nullopt;
        }
        if (!seen.insert(name).second) {
            error = named("container.error.duplicate", name);
            return std::nullopt;
        }
        const std::uint64_t packed = stat.m_comp_size;
        const std::uint64_t size = stat.m_uncomp_size;
        total += size;
        if (packed > bytes.size() || size > packed * max_deflate_ratio + 64 ||
            size > container_max_entry_bytes || total > container_max_total_bytes) {
            error = Message{"container.error.too_large", {}};
            return std::nullopt;
        }
        entries.push_back({i, name, size});
    }
    ProjectFile file;
    std::optional<std::string> project_text;
    for (const Entry& entry : entries) {
        std::vector<std::uint8_t> data(static_cast<std::size_t>(entry.size));
        // miniz checks the CRC and that the data inflates to exactly the stated size.
        if (mz_zip_reader_extract_to_mem(zip.get(), entry.index, data.data(), data.size(), 0) ==
            0) {
            error = named("container.error.damaged", entry.name);
            return std::nullopt;
        }
        if (entry.name == project_entry) {
            project_text = std::string(data.begin(), data.end());
        } else {
            file.files.emplace(entry.name, std::move(data));
        }
    }
    if (!project_text) {
        error = Message{"container.error.no_project", {}};
        return std::nullopt;
    }
    std::optional<Project> project = from_json(*project_text, error);
    if (!project) {
        return std::nullopt;
    }
    file.project = std::move(*project);
    for (PropertyMap& map : file.project.maps) {
        const auto image = file.files.find(fabric::map_image_name(map));
        if (image == file.files.end()) {
            error = named("container.error.missing_file", fabric::map_image_name(map));
            return std::nullopt;
        }
        std::optional<Texels> texels = fabric::decode_png16(image->second);
        if (!texels) {
            error = named("container.error.map_image", image->first);
            return std::nullopt;
        }
        map.texels = std::make_shared<const Texels>(std::move(*texels));
        file.files.erase(image); // the project holds it now
    }
    if (const std::optional<std::string> missing = missing_file(file)) {
        error = named("container.error.missing_file", *missing);
        return std::nullopt;
    }
    return file;
}

} // namespace fuail::pattern

// The run's frames on disk (docs/formats/motion.md). A header, then groups of equal size: a
// solver state and the state_every frames that begin with the one it belongs to. So every place in
// the file follows from its number, and a run that was cut off is read up to its last whole frame.
#include <fuail/core/paths.hpp>
#include <fuail/core/runway.hpp>

#include <array>
#include <cstring>
#include <filesystem>
#include <ios>
#include <system_error>
#include <type_traits>

namespace fuail::motion {

namespace {

constexpr std::array<char, 8> magic{'F', 'U', 'C', 'A', 'C', 'H', 'E', '1'};
constexpr std::uint32_t most_vertices = 20'000'000;
constexpr std::uint32_t most_frames = 10'000'000;
constexpr std::uint32_t most_state = 1U << 31U;

struct Header {
    std::array<char, 8> kind = magic;
    std::uint64_t garment = 0;
    std::uint64_t movement = 0;
    std::uint64_t made_from = 0;
    std::uint32_t vertices = 0;
    std::uint32_t frames = 0;
    std::uint32_t lead = 0;
    std::uint32_t fps = 0;
    std::uint32_t state_bytes = 0;
    std::uint32_t recorded = 0;
};
static_assert(std::is_trivially_copyable_v<Header> && sizeof(Header) == 56);

std::uint64_t frame_bytes(const CacheInfo& info) {
    return std::uint64_t{info.vertices} * sizeof(sim::Vec3f);
}

std::uint64_t group_at(const CacheInfo& info, std::size_t group) {
    return sizeof(Header) +
           group * (info.state_bytes + FrameCache::state_every * frame_bytes(info));
}

} // namespace

std::uint64_t FrameCache::at(std::size_t frame) const {
    return group_at(info_, frame / state_every) + info_.state_bytes +
           frame % state_every * frame_bytes(info_);
}

bool FrameCache::write_header() {
    const Header header{.garment = info_.garment,
                        .movement = info_.movement,
                        .made_from = info_.made_from,
                        .vertices = info_.vertices,
                        .frames = info_.frames,
                        .lead = info_.lead,
                        .fps = info_.fps,
                        .state_bytes = info_.state_bytes,
                        .recorded = static_cast<std::uint32_t>(recorded_)};
    file_.clear();
    file_.seekp(0);
    file_.write(reinterpret_cast<const char*>(&header), sizeof header);
    file_.flush();
    return file_.good();
}

std::unique_ptr<FrameCache> FrameCache::create(const std::string& path, const CacheInfo& info,
                                               Message& error) {
    std::unique_ptr<FrameCache> cache(new FrameCache);
    cache->info_ = info;
    cache->file_.open(to_path(path),
                      std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
    if (!cache->file_ || !cache->write_header()) {
        error = {"motion.error.cache_write", {}};
        return nullptr;
    }
    return cache;
}

std::unique_ptr<FrameCache> FrameCache::open(const std::string& path, Message& error) {
    std::unique_ptr<FrameCache> cache(new FrameCache);
    std::error_code failed;
    const std::uint64_t size = std::filesystem::file_size(to_path(path), failed);
    cache->file_.open(to_path(path), std::ios::binary | std::ios::in | std::ios::out);
    if (!cache->file_.is_open()) { // on a share that is only for reading: to be watched
        cache->file_.open(to_path(path), std::ios::binary | std::ios::in);
    }
    Header h;
    if (failed || !cache->file_.read(reinterpret_cast<char*>(&h), sizeof h) || h.kind != magic ||
        h.vertices == 0 || h.vertices > most_vertices || h.frames > most_frames ||
        h.recorded == 0 || h.recorded > h.frames || h.lead > h.frames || h.fps == 0 ||
        h.fps > 1000 || h.state_bytes > most_state) {
        error = {"motion.error.cache", {}};
        return nullptr;
    }
    cache->info_ = {.garment = h.garment,
                    .movement = h.movement,
                    .made_from = h.made_from,
                    .vertices = h.vertices,
                    .frames = h.frames,
                    .lead = h.lead,
                    .fps = h.fps,
                    .state_bytes = h.state_bytes};
    cache->recorded_ = h.recorded;
    if (cache->at(h.recorded - 1) + frame_bytes(cache->info_) > size) {
        error = {"motion.error.cache", {}};
        return nullptr;
    }
    return cache;
}

CacheInfo FrameCache::info() const {
    const std::scoped_lock lock(mutex_);
    return info_;
}

std::size_t FrameCache::recorded() const {
    const std::scoped_lock lock(mutex_);
    return recorded_;
}

bool FrameCache::append(std::span<const sim::Vec3f> positions,
                        std::span<const std::uint8_t> state) {
    const std::scoped_lock lock(mutex_);
    const bool first = recorded_ % state_every == 0;
    if (positions.size() != info_.vertices || recorded_ >= info_.frames ||
        (first && state.size() != info_.state_bytes)) {
        return false;
    }
    file_.clear();
    if (first) {
        file_.seekp(static_cast<std::streamoff>(group_at(info_, recorded_ / state_every)));
        file_.write(reinterpret_cast<const char*>(state.data()),
                    static_cast<std::streamsize>(state.size()));
    }
    file_.seekp(static_cast<std::streamoff>(at(recorded_)));
    file_.write(reinterpret_cast<const char*>(positions.data()),
                static_cast<std::streamsize>(positions.size_bytes()));
    if (!file_.flush()) {
        return false;
    }
    ++recorded_; // in the header only once the frame is whole
    return write_header();
}

bool FrameCache::read(std::size_t frame, std::vector<sim::Vec3f>& positions) const {
    const std::scoped_lock lock(mutex_);
    if (frame >= recorded_) {
        return false;
    }
    positions.resize(info_.vertices);
    file_.clear();
    file_.seekg(static_cast<std::streamoff>(at(frame)));
    file_.read(reinterpret_cast<char*>(positions.data()),
               static_cast<std::streamsize>(frame_bytes(info_)));
    return file_.good();
}

std::vector<std::uint8_t> FrameCache::state(std::size_t frame) const {
    const std::scoped_lock lock(mutex_);
    std::vector<std::uint8_t> out(info_.state_bytes);
    if (frame >= recorded_) {
        return {};
    }
    file_.clear();
    file_.seekg(static_cast<std::streamoff>(group_at(info_, frame / state_every)));
    file_.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
    return file_.good() ? out : std::vector<std::uint8_t>{};
}

bool FrameCache::go_on_after(std::size_t frame, std::uint64_t made_from) {
    const std::scoped_lock lock(mutex_);
    if (frame >= recorded_) {
        return false;
    }
    recorded_ = frame + 1;
    info_.made_from = made_from;
    return write_header();
}

} // namespace fuail::motion

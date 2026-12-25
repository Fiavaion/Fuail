// A clip's bones in place, at rest and at any moment (FR-MOT-01).
#include "rotation.hpp"

#include <utility>

namespace fuail::motion {

namespace {

template <typename Local>
std::vector<Placed> chain(const Clip& clip, Local local) {
    std::vector<Placed> out;
    out.reserve(clip.bones.size());
    std::vector<V3> at; // kept wide: a long chain adds up its rounding
    for (std::size_t b = 0; b < clip.bones.size(); ++b) {
        const auto [offset, turn] = local(b);
        const std::int32_t parent = clip.bones[b].parent;
        if (parent < 0) {
            at.push_back(offset);
            out.push_back({narrow(offset), turn});
            continue;
        }
        const auto p = static_cast<std::size_t>(parent);
        at.push_back(at[p] + out[p].turn * offset);
        out.push_back({narrow(at.back()), normalised(out[p].turn * turn)});
    }
    return out;
}

} // namespace

std::vector<Placed> at_rest(const Clip& clip) {
    return chain(clip, [&](std::size_t b) {
        return std::pair{wide(clip.bones[b].offset), clip.bones[b].rest};
    });
}

std::vector<Placed> at_time(const Clip& clip, double seconds) {
    if (clip.frames() == 0) {
        return at_rest(clip);
    }
    const double last = static_cast<double>(clip.frames() - 1);
    const double frame = std::clamp(seconds / clip.frame_time, 0.0, last);
    const auto low = static_cast<std::size_t>(frame);
    const std::size_t high = std::min(low + 1, clip.frames() - 1);
    const double t = frame - static_cast<double>(low);
    const std::size_t n = clip.bones.size();
    return chain(clip, [&](std::size_t b) {
        const V3 from = wide(clip.offsets[low * n + b]);
        const V3 to = wide(clip.offsets[high * n + b]);
        return std::pair{from + t * (to - from),
                         mix(clip.turns[low * n + b], clip.turns[high * n + b], t)};
    });
}

} // namespace fuail::motion

// Which way is up and how long a unit is in the programs a garment is exported to (FR-EXP-07).
// Values: docs/formats/usd-export.md.
#pragma once

#include <cstdint>

namespace fuail::io {

// The length unit of the file's vertex positions.
enum class ObjUnits : std::uint8_t { mm, cm, m };

enum class UpAxis : std::uint8_t { y, z };

// The axes of a file, right-handed. Up +Y: +Z is the body's front and +X its left, the world of
// ADR 0005. Up +Z: -Y is its front and +X its left.
struct ExportFrame {
    ObjUnits units = ObjUnits::m;
    UpAxis up = UpAxis::y;

    friend bool operator==(const ExportFrame&, const ExportFrame&) = default;
};

enum class ExportTarget : std::uint8_t { blender, maya, unreal, unity };

// What a file for that program is written in, so that it comes in upright and life-size with the
// program's own import settings as they are when installed.
[[nodiscard]] constexpr ExportFrame obj_frame(ExportTarget target) {
    switch (target) {
    case ExportTarget::maya:
        return {ObjUnits::cm, UpAxis::y};
    case ExportTarget::unreal:
        return {ObjUnits::cm, UpAxis::z};
    case ExportTarget::blender:
    case ExportTarget::unity:
        break;
    }
    return {ObjUnits::m, UpAxis::y};
}

// A USD file says what it is written in, so this only saves the program a conversion.
[[nodiscard]] constexpr ExportFrame usd_frame(ExportTarget target) {
    return target == ExportTarget::blender ? ExportFrame{ObjUnits::m, UpAxis::z}
                                           : obj_frame(target);
}

[[nodiscard]] constexpr double mm_per_unit(ObjUnits units) {
    return units == ObjUnits::mm ? 1.0 : (units == ObjUnits::cm ? 10.0 : 1000.0);
}

} // namespace fuail::io

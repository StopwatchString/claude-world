#ifndef WORLD_RENDERER_ASTRO_SUN_MOON_H
#define WORLD_RENDERER_ASTRO_SUN_MOON_H

#include "astro/spk.h"

#include <simd/simd.h>

#include <chrono>
#include <optional>

namespace astro {

/// @brief Geocentric Sun and Moon positions for one instant.
struct SunMoon {
    simd_double3 sun_km;       ///< Earth-fixed world frame (see geo.h)
    simd_double3 moon_km;      ///< Earth-fixed world frame
    simd_double3 sun_j2000_km; ///< J2000 celestial frame (as in the ephemeris)
    simd_double3 moon_j2000_km;
    simd_double3x3 celestial_to_world; ///< J2000 celestial -> Earth-fixed rotation
};

/// @brief Computes geocentric, geometric (no light-time or aberration, both
///        under 0.006 deg here) Sun and Moon positions from a JPL ephemeris.
/// @return nullopt if the ephemeris does not cover `utc`.
[[nodiscard]] std::optional<SunMoon> sun_moon(const SpkFile& ephemeris, std::chrono::system_clock::time_point utc);

} // namespace astro

#endif // WORLD_RENDERER_ASTRO_SUN_MOON_H

#include "astro/sun_moon.h"

#include "astro/frames.h"
#include "astro/time.h"

namespace astro {

std::optional<SunMoon> sun_moon(const SpkFile& ephemeris, const std::chrono::system_clock::time_point utc)
{
    const double et = ephemeris_seconds(utc);
    const std::optional<simd_double3> earth = ephemeris.barycentric(naif::kEarth, et);
    const std::optional<simd_double3> sun = ephemeris.barycentric(naif::kSun, et);
    const std::optional<simd_double3> moon = ephemeris.barycentric(naif::kMoon, et);
    if (!earth || !sun || !moon)
        return std::nullopt;

    const simd_double3x3 to_world = celestial_to_earth_fixed(julian_date(utc), julian_date_tt(utc));
    const simd_double3 sun_geo = *sun - *earth;
    const simd_double3 moon_geo = *moon - *earth;
    return SunMoon{
        .sun_km = simd_mul(to_world, sun_geo),
        .moon_km = simd_mul(to_world, moon_geo),
        .sun_j2000_km = sun_geo,
        .moon_j2000_km = moon_geo,
        .celestial_to_world = to_world,
    };
}

} // namespace astro

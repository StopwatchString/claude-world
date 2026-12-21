#ifndef WORLD_RENDERER_ASTRO_FRAMES_H
#define WORLD_RENDERER_ASTRO_FRAMES_H

#include <simd/simd.h>

namespace astro {

/// @brief Precession matrix from the J2000 mean equator/equinox (ICRF, to
///        within 0.02 arcsec) to the mean equator/equinox of date.
///        IAU 1976 angles (Meeus, Astronomical Algorithms, eq. 21.3).
/// @param jd_tt Julian Date in TT.
[[nodiscard]] simd_double3x3 precession_j2000_to_date(double jd_tt);

/// @brief Rotation from the J2000 celestial frame (the JPL ephemeris frame)
///        to the Earth-fixed world frame (see geo.h): precession, then Earth
///        rotation by GMST. Nutation (< 20 arcsec) and polar motion are
///        ignored.
/// @param jd_ut Julian Date in UT1 (UTC is close enough).
/// @param jd_tt Julian Date in TT.
[[nodiscard]] simd_double3x3 celestial_to_earth_fixed(double jd_ut, double jd_tt);

} // namespace astro

#endif // WORLD_RENDERER_ASTRO_FRAMES_H

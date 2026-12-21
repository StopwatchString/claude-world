#ifndef WORLD_RENDERER_ASTRO_TIME_H
#define WORLD_RENDERER_ASTRO_TIME_H

#include <chrono>

/// @brief Time scales for orienting the Earth, Sun and Moon.
///
/// UTC is used as an approximation of UT1 (|UT1 - UTC| < 0.9 s), which is
/// well below what is visible at render scale.
namespace astro {

/// @brief Julian Date of the J2000.0 epoch (2000-01-01 12:00 TT).
constexpr double kJ2000 = 2451545.0;

/// @brief TAI - UTC in seconds, valid from 2017-01-01 until the next leap
///        second (none announced as of 2026-12).
constexpr double kLeapSeconds = 37.0;

/// @brief TT - TAI in seconds (exact by definition).
constexpr double kTtMinusTai = 32.184;

/// @brief Returns the Julian Date for a UTC instant.
[[nodiscard]] double julian_date(std::chrono::system_clock::time_point utc);

/// @brief Returns Greenwich Mean Sidereal Time in degrees, [0, 360).
///        This is the angle from the vernal equinox to the Greenwich
///        meridian, i.e. how far the Earth-fixed frame is rotated about +Z
///        relative to the celestial (equatorial) frame.
/// @param jd Julian Date (UT1, approximated by UTC).
[[nodiscard]] double gmst_degrees(double jd);

/// @brief Returns ephemeris time: TDB seconds past J2000, the argument of the
///        JPL ephemerides. TDB is approximated by TT (|TDB - TT| < 2 ms).
[[nodiscard]] double ephemeris_seconds(std::chrono::system_clock::time_point utc);

/// @brief Returns the Julian Date in TT for a UTC instant.
[[nodiscard]] double julian_date_tt(std::chrono::system_clock::time_point utc);

} // namespace astro

#endif // WORLD_RENDERER_ASTRO_TIME_H

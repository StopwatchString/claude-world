#include "astro/time.h"

#include <cmath>
#include <cstdint>

namespace astro {

namespace {

/// @brief Julian Date of the Unix epoch (1970-01-01 00:00 UTC).
constexpr double kUnixEpochJd = 2440587.5;
constexpr double kSecondsPerDay = 86400.0;

} // namespace

double julian_date(const std::chrono::system_clock::time_point utc)
{
    const int64_t micros =
        std::chrono::duration_cast<std::chrono::microseconds>(utc.time_since_epoch()).count();
    return kUnixEpochJd + static_cast<double>(micros) / (kSecondsPerDay * 1.0e6);
}

double gmst_degrees(const double jd)
{
    // IAU 1982 expression (Meeus, Astronomical Algorithms, eq. 12.4).
    const double d = jd - kJ2000;
    const double t = d / 36525.0;
    double gmst = 280.46061837 + 360.98564736629 * d + 0.000387933 * t * t - t * t * t / 38710000.0;
    gmst = std::fmod(gmst, 360.0);
    if (gmst < 0.0)
        gmst += 360.0;
    return gmst;
}

double ephemeris_seconds(const std::chrono::system_clock::time_point utc)
{
    return (julian_date(utc) - kJ2000) * kSecondsPerDay + kLeapSeconds + kTtMinusTai;
}

double julian_date_tt(const std::chrono::system_clock::time_point utc)
{
    return julian_date(utc) + (kLeapSeconds + kTtMinusTai) / kSecondsPerDay;
}

} // namespace astro

#ifndef WORLD_RENDERER_GEO_GEO_H
#define WORLD_RENDERER_GEO_GEO_H

#include <simd/simd.h>

/// @brief Geographic helpers shared by the renderer.
///
/// World frame (Earth-centred, Earth-fixed, unit radius):
///   +Z = geographic north pole, +X = latitude 0 / longitude 0 (Greenwich),
///   +Y = latitude 0 / longitude 90 E. Right-handed.
/// Latitude is in [-90, 90] (north positive) and longitude in (-180, 180]
/// (east positive), both in degrees.
namespace geo {

constexpr double kPi = 3.14159265358979323846;

/// @brief A geographic position in degrees.
struct LatLon {
    double lat_deg;
    double lon_deg;
};

/// @brief Converts degrees to radians.
[[nodiscard]] constexpr double to_radians(const double degrees)
{
    return degrees * (kPi / 180.0);
}

/// @brief Converts radians to degrees.
[[nodiscard]] constexpr double to_degrees(const double radians)
{
    return radians * (180.0 / kPi);
}

/// @brief Wraps a longitude into (-180, 180].
[[nodiscard]] double wrap_longitude(double lon_deg);

/// @brief Returns the unit vector in the world frame for a lat/lon.
[[nodiscard]] simd_double3 to_unit_vector(const LatLon& position);

/// @brief Returns the lat/lon of a direction in the world frame.
/// @param direction Any non-zero vector; it does not need to be normalized.
[[nodiscard]] LatLon from_vector(simd_double3 direction);

} // namespace geo

#endif // WORLD_RENDERER_GEO_GEO_H

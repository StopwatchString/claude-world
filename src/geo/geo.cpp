#include "geo/geo.h"

#include <cmath>

namespace geo {

double wrap_longitude(double lon_deg)
{
    lon_deg = std::fmod(lon_deg, 360.0);
    if (lon_deg <= -180.0)
        lon_deg += 360.0;
    else if (lon_deg > 180.0)
        lon_deg -= 360.0;
    return lon_deg;
}

simd_double3 to_unit_vector(const LatLon& position)
{
    const double lat = to_radians(position.lat_deg);
    const double lon = to_radians(position.lon_deg);
    const double cos_lat = std::cos(lat);
    return simd_make_double3(cos_lat * std::cos(lon), cos_lat * std::sin(lon), std::sin(lat));
}

LatLon from_vector(const simd_double3 direction)
{
    const double horizontal = std::hypot(direction.x, direction.y);
    return LatLon{
        .lat_deg = to_degrees(std::atan2(direction.z, horizontal)),
        .lon_deg = wrap_longitude(to_degrees(std::atan2(direction.y, direction.x))),
    };
}

} // namespace geo

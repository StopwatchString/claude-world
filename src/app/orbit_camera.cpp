#include "app/orbit_camera.h"

#include <algorithm>
#include <cmath>

namespace app {

OrbitCamera move(const OrbitCamera& camera, const double dlat_deg, const double dlon_deg, const double zoom_log)
{
    return OrbitCamera{
        .over = {.lat_deg = std::clamp(camera.over.lat_deg + dlat_deg, -kMaxLatitude, kMaxLatitude),
                 .lon_deg = geo::wrap_longitude(camera.over.lon_deg + dlon_deg)},
        .altitude = std::clamp(camera.altitude * std::exp(zoom_log), kMinAltitude, kMaxAltitude),
    };
}

simd_float3 position(const OrbitCamera& camera)
{
    const simd_double3 p = geo::to_unit_vector(camera.over) * (1.0 + camera.altitude);
    return simd_make_float3(static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z));
}

float grid_step_deg(const OrbitCamera& camera)
{
    if (camera.altitude > 1.0)
        return 15.0f;
    if (camera.altitude > 0.15)
        return 5.0f;
    return 1.0f;
}

} // namespace app

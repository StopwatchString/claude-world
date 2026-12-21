#ifndef WORLD_RENDERER_APP_ORBIT_CAMERA_H
#define WORLD_RENDERER_APP_ORBIT_CAMERA_H

#include "geo/geo.h"

#include <simd/simd.h>

namespace app {

/// @brief A camera that orbits the Earth looking at its centre with north
///        kept up: it sits above `over` at `altitude` (Earth radii).
struct OrbitCamera {
    geo::LatLon over;
    double altitude;
};

/// @brief Camera limits.
constexpr double kMinAltitude = 0.003;   ///< ~19 km
constexpr double kMaxAltitude = 120.0;   ///< past the Moon (~60 Earth radii)
constexpr double kMaxLatitude = 89.0;    ///< keeps "north up" well defined

/// @brief Moves the camera by `dlat`/`dlon` degrees and scales its altitude
///        by `exp(zoom_log)`, clamping latitude and altitude.
[[nodiscard]] OrbitCamera move(const OrbitCamera& camera, double dlat_deg, double dlon_deg, double zoom_log);

/// @brief Camera position in the world frame (Earth radii).
[[nodiscard]] simd_float3 position(const OrbitCamera& camera);

/// @brief Lat/long grid spacing that suits the altitude, in degrees.
[[nodiscard]] float grid_step_deg(const OrbitCamera& camera);

} // namespace app

#endif // WORLD_RENDERER_APP_ORBIT_CAMERA_H

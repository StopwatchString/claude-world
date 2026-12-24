#ifndef CLAUDE_WORLD_APP_SURFACE_CAMERA_H
#define CLAUDE_WORLD_APP_SURFACE_CAMERA_H

#include "app/terrain.h"
#include "geo/geo.h"

#include <simd/simd.h>

#include <optional>

namespace app {

constexpr double kMinRangeKm = 0.02;            ///< 20 m from the focus point
constexpr double kMaxRangeKm = 800000.0;        ///< past the Moon
constexpr double kMinCameraAltitudeKm = 0.005;  ///< 5 m: the camera never enters the ground
constexpr double kMaxTiltDeg = 89.0;
constexpr double kMaxFocusLatitude = 89.9999;   ///< keeps east/north defined

/// @brief A camera orbiting a focus point on the Earth's surface.
///
/// Heading is the compass direction the view faces (0 = north up on
/// screen); tilt is the angle from looking straight down (0) toward the
/// horizon (90). With heading 0 and tilt 0 the view is north-up and
/// centred on the focus point, i.e. the classic globe view.
struct SurfaceCamera {
    geo::LatLon focus;
    double heading_deg;
    double tilt_deg;
    double range_km; ///< camera distance from the focus point
    double focus_ground_km; ///< ground height at the focus (set by constrain())
};

/// @brief Camera placement in the Earth-fixed world frame (km).
struct CameraPose {
    simd_double3 position;
    simd_double3 forward; ///< unit, toward the focus point
    simd_double3 up;      ///< unit, screen up
    double altitude_km;   ///< above sea level
};

/// @brief Computes where the camera is and where it looks.
[[nodiscard]] CameraPose pose(const SurfaceCamera& camera);

/// @brief Puts the focus on the ground, clamps range and latitude, and
///        lowers the tilt as far as needed to keep the camera at least
///        kMinCameraAltitudeKm above the ground below it.
[[nodiscard]] SurfaceCamera constrain(const SurfaceCamera& camera, const Terrain& terrain);

/// @brief Camera height above the ground directly below it (km).
[[nodiscard]] double camera_clearance_km(const SurfaceCamera& camera, const Terrain& terrain);

/// @brief Moves the focus by a screen-relative ground distance (km): +x is
///        screen right, +y screen up. Call constrain() afterwards.
///        Near the poles the heading changes so that the view glides
///        straight across instead of spinning around the pole.
/// @param max_turn_deg Set to keep the heading (north lock): the focus then
///        circles the pole, turning the view by at most this much.
[[nodiscard]] SurfaceCamera pan_km(const SurfaceCamera& camera, double right_km, double up_km,
                                   std::optional<double> max_turn_deg = std::nullopt);

/// @brief Moves the focus by whole grid steps along screen axes. With
///        heading 0, x steps change longitude and y steps change latitude
///        by exactly `step_deg`, so the focus walks the lat/long grid.
///        Call constrain() afterwards.
[[nodiscard]] SurfaceCamera step_grid(const SurfaceCamera& camera, int32_t steps_x, int32_t steps_y,
                                      double step_deg);

} // namespace app

#endif // CLAUDE_WORLD_APP_SURFACE_CAMERA_H

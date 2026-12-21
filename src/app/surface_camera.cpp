#include "app/surface_camera.h"

#include <algorithm>
#include <cmath>

namespace app {

namespace {

/// @brief Local east/north/up unit vectors at `focus`.
struct Enu {
    simd_double3 east;
    simd_double3 north;
    simd_double3 up;
};

Enu enu_at(const geo::LatLon& focus)
{
    const double lat = geo::to_radians(focus.lat_deg);
    const double lon = geo::to_radians(focus.lon_deg);
    return Enu{
        .east = simd_make_double3(-std::sin(lon), std::cos(lon), 0.0),
        .north = simd_make_double3(-std::sin(lat) * std::cos(lon), -std::sin(lat) * std::sin(lon), std::cos(lat)),
        .up = geo::to_unit_vector(focus),
    };
}

/// @brief Moves the focus by `east`/`north` (degrees of longitude/latitude).
SurfaceCamera shift(const SurfaceCamera& camera, const double dlon_deg, const double dlat_deg)
{
    SurfaceCamera out = camera;
    out.focus.lat_deg = std::clamp(camera.focus.lat_deg + dlat_deg, -kMaxFocusLatitude, kMaxFocusLatitude);
    out.focus.lon_deg = geo::wrap_longitude(camera.focus.lon_deg + dlon_deg);
    return out;
}

} // namespace

CameraPose pose(const SurfaceCamera& camera)
{
    const Enu enu = enu_at(camera.focus);
    const double heading = geo::to_radians(camera.heading_deg);
    const double tilt = geo::to_radians(camera.tilt_deg);
    // Direction the view faces along the ground, and screen up at tilt 0.
    const simd_double3 facing = enu.north * std::cos(heading) + enu.east * std::sin(heading);
    // From the focus, the camera sits up and back (opposite the facing).
    const simd_double3 to_camera = enu.up * std::cos(tilt) - facing * std::sin(tilt);
    const simd_double3 target = enu.up * (kEarthRadiusKm + camera.focus_ground_km);
    const simd_double3 position = target + to_camera * camera.range_km;
    return CameraPose{
        .position = position,
        .forward = -to_camera,
        .up = facing * std::cos(tilt) + enu.up * std::sin(tilt),
        .altitude_km = simd_length(position) - kEarthRadiusKm,
    };
}

double ground_km(const Terrain& terrain, const geo::LatLon& position)
{
    if (terrain.map == nullptr || terrain.exaggeration <= 0.0)
        return 0.0;
    return terrain.map->height_m(position) * 0.001 * terrain.exaggeration;
}

double camera_clearance_km(const SurfaceCamera& camera, const Terrain& terrain)
{
    const simd_double3 position = pose(camera).position;
    return simd_length(position) - kEarthRadiusKm - ground_km(terrain, geo::from_vector(position));
}

SurfaceCamera constrain(const SurfaceCamera& camera, const Terrain& terrain)
{
    SurfaceCamera out = camera;
    out.focus.lat_deg = std::clamp(camera.focus.lat_deg, -kMaxFocusLatitude, kMaxFocusLatitude);
    out.focus.lon_deg = geo::wrap_longitude(camera.focus.lon_deg);
    out.heading_deg = std::fmod(camera.heading_deg + 360.0, 360.0);
    out.tilt_deg = std::clamp(camera.tilt_deg, 0.0, kMaxTiltDeg);
    out.range_km = std::clamp(camera.range_km, kMinRangeKm, kMaxRangeKm);
    out.focus_ground_km = ground_km(terrain, out.focus);
    if (camera_clearance_km(out, terrain) >= kMinCameraAltitudeKm)
        return out;
    // Collision with the ground: find the largest tilt that stays above it.
    // Tilt 0 always works (the camera is straight above the focus, at
    // range >= kMinRangeKm over the same ground).
    double lo = 0.0;
    double hi = out.tilt_deg;
    for (int32_t i = 0; i < 40; ++i) {
        const double mid = 0.5 * (lo + hi);
        SurfaceCamera probe = out;
        probe.tilt_deg = mid;
        if (camera_clearance_km(probe, terrain) >= kMinCameraAltitudeKm)
            lo = mid;
        else
            hi = mid;
    }
    out.tilt_deg = lo;
    return out;
}

SurfaceCamera pan_km(const SurfaceCamera& camera, const double right_km, const double up_km)
{
    const double heading = geo::to_radians(camera.heading_deg);
    const double east_km = right_km * std::cos(heading) + up_km * std::sin(heading);
    const double north_km = -right_km * std::sin(heading) + up_km * std::cos(heading);
    const double cos_lat = std::max(std::cos(geo::to_radians(camera.focus.lat_deg)), 1e-6);
    return shift(camera, geo::to_degrees(east_km / (kEarthRadiusKm * cos_lat)), geo::to_degrees(north_km / kEarthRadiusKm));
}

SurfaceCamera step_grid(const SurfaceCamera& camera, const int32_t steps_x, const int32_t steps_y,
                        const double step_deg)
{
    const double heading = geo::to_radians(camera.heading_deg);
    const double sx = static_cast<double>(steps_x);
    const double sy = static_cast<double>(steps_y);
    const double east = sx * std::cos(heading) + sy * std::sin(heading);
    const double north = -sx * std::sin(heading) + sy * std::cos(heading);
    return shift(camera, east * step_deg, north * step_deg);
}

} // namespace app

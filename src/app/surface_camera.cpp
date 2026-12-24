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

/// Beyond the first latitude panning starts to turn the heading so the view
/// keeps its orientation; beyond the second it does so fully.
constexpr double kPolarStartDeg = 70.0;
constexpr double kPolarFullDeg = 80.0;

/// @brief Splits a screen-relative move into (east, north).
simd_double2 to_east_north(const SurfaceCamera& camera, const double right, const double up)
{
    const double heading = geo::to_radians(camera.heading_deg);
    return simd_make_double2(right * std::cos(heading) + up * std::sin(heading),
                             -right * std::sin(heading) + up * std::cos(heading));
}

/// @brief Moves the focus along a great circle, carrying the view direction
///        along, so nothing special happens at the pole itself.
SurfaceCamera glide(const SurfaceCamera& camera, const simd_double2 east_north_km)
{
    const double distance_km = simd_length(east_north_km);
    if (distance_km <= 0.0)
        return camera;
    const Enu from = enu_at(camera.focus);
    const double heading = geo::to_radians(camera.heading_deg);
    const simd_double3 facing = from.north * std::cos(heading) + from.east * std::sin(heading);
    const simd_double3 along = (from.east * east_north_km.x + from.north * east_north_km.y) / distance_km;
    const double angle = distance_km / kEarthRadiusKm;
    const simd_double3 along_after = along * std::cos(angle) - from.up * std::sin(angle);
    const simd_double3 facing_after = facing + (along_after - along) * simd_dot(facing, along);

    SurfaceCamera out = camera;
    out.focus = geo::from_vector(from.up * std::cos(angle) + along * std::sin(angle));
    const Enu to = enu_at(out.focus);
    const double carried = geo::to_degrees(std::atan2(simd_dot(facing_after, to.east), simd_dot(facing_after, to.north)));
    const double t = std::clamp((std::fabs(camera.focus.lat_deg) - kPolarStartDeg) / (kPolarFullDeg - kPolarStartDeg), 0.0, 1.0);
    out.heading_deg += geo::wrap_longitude(carried - camera.heading_deg) * t * t * (3.0 - 2.0 * t);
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

SurfaceCamera pan_km(const SurfaceCamera& camera, const double right_km, const double up_km,
                     const std::optional<double> max_turn_deg)
{
    const simd_double2 move = to_east_north(camera, right_km, up_km);
    if (!max_turn_deg && std::fabs(camera.focus.lat_deg) > kPolarStartDeg)
        return glide(camera, move);
    const double lat = geo::to_radians(camera.focus.lat_deg);
    double dlon_deg = geo::to_degrees(move.x / (kEarthRadiusKm * std::max(std::cos(lat), 1e-6)));
    if (max_turn_deg) {
        // Following a parallel turns the view by dlon * sin(lat).
        const double limit = *max_turn_deg / std::max(std::fabs(std::sin(lat)), 1e-6);
        dlon_deg = std::clamp(dlon_deg, -limit, limit);
    }
    return shift(camera, dlon_deg, geo::to_degrees(move.y / kEarthRadiusKm));
}

SurfaceCamera step_grid(const SurfaceCamera& camera, const int32_t steps_x, const int32_t steps_y,
                        const double step_deg)
{
    const simd_double2 steps = to_east_north(camera, static_cast<double>(steps_x), static_cast<double>(steps_y));
    return shift(camera, steps.x * step_deg, steps.y * step_deg);
}

} // namespace app

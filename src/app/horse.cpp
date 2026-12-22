#include "app/horse.h"

#include "geo/geo.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace app {

namespace {

constexpr double kGravity = 9.81e-3; ///< km/s^2
constexpr double kNukeDepthKm = 0.04; ///< deeper bowls than this are nukes
constexpr double kFlippedBackKm = 1.02e-3; ///< pivot height minus back height when upside down (scale 1)

/// @brief Ground height (km) under a world point.
double ground_at(const Terrain& terrain, const simd_double3 world)
{
    return ground_km(terrain, geo::from_vector(simd_normalize(world)));
}

} // namespace

HorseState horse_state(const Terrain& terrain, const double now_s, const double scale)
{
    const simd_double3 pole = simd_make_double3(0.0, 0.0, 1.0);
    const double stand = kEarthRadiusKm + ground_km(terrain, {90.0, 0.0});
    HorseState state{.position = pole * stand, .spin = simd_make_double3(0.0, 0.0, 0.0), .char_amount = 0.0,
                     .alive = true};
    for (const Crater& c : terrain.craters) {
        const double dist = std::acos(std::clamp(simd_dot(c.dir, pole), -1.0, 1.0)) * kEarthRadiusKm;
        const bool nuke = c.depth_km > kNukeDepthKm;
        const double reach = nuke ? std::max(3.0, 2.0 * c.radius_km) : 2.0 * c.radius_km;
        if (dist > reach)
            continue;
        // Flung away from the blast (any way if it went off right underneath).
        simd_double3 away = simd_make_double3(-c.dir.x, -c.dir.y, 0.0);
        away = simd_length(away) > 1e-9 ? simd_normalize(away) : simd_make_double3(1.0, 0.0, 0.0);
        const double strength = nuke ? 1.0 : std::clamp(1.2 - dist / reach, 0.3, 1.0);
        const double v_up = (nuke ? 0.12 : 0.018) * strength;  // km/s
        const double v_side = (nuke ? 0.045 : 0.006) * strength;
        const double flight = 2.0 * v_up / kGravity;
        const double t = std::clamp(now_s - c.created_s, 0.0, flight);
        const simd_double3 ground = pole * kEarthRadiusKm + away * (v_side * t);
        const double rise = v_up * t - 0.5 * kGravity * t * t;
        const simd_double3 axis = simd_cross(pole, away);
        // Three half-turns: it lands on its back.
        const double angle = 3.0 * std::numbers::pi * t / flight;
        const double base = kEarthRadiusKm + ground_at(terrain, ground);
        // Upside down, its back (not its feet) rests on the ground.
        const double land = t / flight;
        const double drop = kFlippedBackKm * scale * land * land * (3.0 - 2.0 * land);
        state.position = simd_normalize(ground) * (base + std::max(rise, 0.0) - drop);
        // Wrapped to (-pi, pi]: same pose, and the GPU's float trig stays accurate.
        state.spin = axis * std::remainder(angle, 2.0 * std::numbers::pi);
        state.char_amount = nuke ? std::clamp((now_s - c.created_s) / 0.2, 0.0, 1.0) : 0.8 * std::min(1.0, t / 0.3);
        state.alive = false;
        break;
    }
    return state;
}

} // namespace app

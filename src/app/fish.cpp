#include "app/fish.h"

#include "app/terrain.h"
#include "geo/geo.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <numbers>

namespace app {

namespace {

constexpr double kLengthsPerSecond = 0.22; ///< swimming speed, body lengths
constexpr double kBeatsPerSecond = 0.45;
constexpr double kWander = 0.2;            ///< how far a loop strays from a circle (fraction)
constexpr double kMinVisibleRad = 0.003;   ///< smaller than this, a fish hardly seems to move

/// @brief A fish and the loop it swims.
struct Loop {
    geo::LatLon centre;
    double radius_km;  ///< negative swims clockwise
    double length_km;
    simd_float3 color;
    float patches;
};

constexpr simd_float3 kOrange{0.85f, 0.22f, 0.03f};
constexpr simd_float3 kGold{0.85f, 0.5f, 0.05f};
constexpr simd_float3 kRed{0.7f, 0.05f, 0.03f};
constexpr simd_float3 kPink{0.85f, 0.25f, 0.35f};
constexpr simd_float3 kTeal{0.05f, 0.55f, 0.5f};

constexpr Loop kLoops[] = {
    {{30.0, -140.0}, 700.0, 450.0, kOrange, 1.0f},   // North-east Pacific
    {{38.0, 175.0}, -900.0, 550.0, kGold, 0.0f},     // North-west Pacific
    {{0.0, -125.0}, 1000.0, 600.0, kRed, 1.0f},      // Equatorial Pacific
    {{-30.0, -110.0}, -900.0, 450.0, kTeal, 0.0f},   // South-east Pacific
    {{-42.0, -150.0}, 800.0, 500.0, kOrange, 0.0f},  // South Pacific
    {{12.0, 165.0}, -700.0, 400.0, kPink, 1.0f},     // Micronesia
    {{32.0, -45.0}, 900.0, 500.0, kOrange, 1.0f},    // North Atlantic
    {{10.0, -38.0}, -600.0, 350.0, kGold, 0.0f},     // Tropical Atlantic
    {{-25.0, -15.0}, 900.0, 500.0, kRed, 1.0f},      // South Atlantic
    {{-48.0, -20.0}, -700.0, 400.0, kTeal, 0.0f},    // Far South Atlantic
    {{-10.0, 80.0}, 900.0, 500.0, kGold, 1.0f},      // Indian Ocean
    {{-35.0, 85.0}, -900.0, 550.0, kOrange, 0.0f},   // Southern Indian Ocean
    {{14.0, 63.0}, 350.0, 250.0, kPink, 0.0f},       // Arabian Sea
    {{13.0, 88.0}, -300.0, 220.0, kTeal, 0.0f},      // Bay of Bengal
    {{-55.0, 130.0}, 600.0, 380.0, kRed, 0.0f},      // Southern Ocean
    {{69.0, 1.0}, -250.0, 200.0, kGold, 0.0f},       // Norwegian Sea
    {{25.0, -90.0}, 200.0, 160.0, kOrange, 1.0f},    // Gulf of Mexico
    {{35.0, 18.5}, -130.0, 110.0, kPink, 1.0f},      // Mediterranean
};

/// @brief Point on a loop, `angle` radians round it.
simd_double3 loop_point(const Loop& loop, const double angle)
{
    const simd_double3 up = geo::to_unit_vector(loop.centre);
    const simd_double3 east = simd_normalize(simd_make_double3(-up.y, up.x, 0.0));
    const simd_double3 north = simd_cross(up, east);
    const double wander = 1.0 + kWander * std::sin(3.0 * angle + loop.centre.lon_deg);
    const double reach = std::abs(loop.radius_km) * wander / kEarthRadiusKm;
    return up * std::cos(reach) + (east * std::cos(angle) + north * std::sin(angle)) * std::sin(reach);
}

} // namespace

std::vector<Fish> school_of_fish(const double now_s)
{
    std::vector<Fish> school;
    school.reserve(std::size(kLoops));
    for (const Loop& loop : kLoops) {
        const double index = static_cast<double>(school.size());
        const double turn_rate = kLengthsPerSecond * loop.length_km / loop.radius_km;
        const double angle = 2.4 * index + turn_rate * now_s;
        const simd_double3 dir = loop_point(loop, angle);
        const simd_double3 ahead = loop_point(loop, angle + std::copysign(1e-3, turn_rate)) - dir;
        school.emplace_back(Fish{
            .dir = dir,
            .forward = simd_normalize(ahead - dir * simd_dot(ahead, dir)),
            .length_km = loop.length_km,
            .beat_rad = std::fmod(index + 2.0 * std::numbers::pi * kBeatsPerSecond * now_s, 2.0 * std::numbers::pi),
            .color = loop.color,
            .patches = loop.patches,
        });
    }
    return school;
}

bool fish_in_view(const Fish& fish, const simd_double3 camera_pos, const simd_double3 forward,
                  const double half_fov_rad)
{
    const double camera_r = simd_length(camera_pos);
    const double half_km = 0.5 * fish.length_km;
    // Over the horizon, allowing for its length.
    const double horizon = std::acos(std::clamp(kEarthRadiusKm / camera_r, -1.0, 1.0));
    const double away = std::acos(std::clamp(simd_dot(fish.dir, camera_pos) / camera_r, -1.0, 1.0));
    if (away > horizon + half_km / kEarthRadiusKm)
        return false;
    const simd_double3 to_fish = fish.dir * kEarthRadiusKm - camera_pos;
    const double dist = simd_length(to_fish);
    if (dist <= fish.length_km)
        return true;
    if (fish.length_km / dist < kMinVisibleRad)
        return false;
    const double off_axis = std::acos(std::clamp(simd_dot(to_fish, forward) / dist, -1.0, 1.0));
    return off_axis < half_fov_rad + std::asin(half_km / dist);
}

} // namespace app

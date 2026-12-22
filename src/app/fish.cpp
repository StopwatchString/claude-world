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

constexpr simd_float3 kOrange{0.85f, 0.22f, 0.03f};
constexpr simd_float3 kGold{0.85f, 0.5f, 0.05f};
constexpr simd_float3 kRed{0.7f, 0.05f, 0.03f};
constexpr simd_float3 kPink{0.85f, 0.25f, 0.35f};
constexpr simd_float3 kTeal{0.05f, 0.55f, 0.5f};

/// @brief Common koi first.
struct Coat {
    simd_float3 color;
    float patches;
};
constexpr Coat kCoats[] = {{kOrange, 1.0f}, {kGold, 0.0f}, {kRed, 1.0f},  {kOrange, 0.0f},
                           {kPink, 1.0f},   {kTeal, 0.0f}, {kGold, 1.0f}, {kRed, 0.0f}};

/// @brief Used when there is no map to tell sea from land.
constexpr FishLoop kHandPlaced[] = {
    {{30.0, -140.0}, 700.0, 300.0, kOrange, 1.0f},  // North-east Pacific
    {{38.0, 175.0}, -900.0, 360.0, kGold, 0.0f},    // North-west Pacific
    {{0.0, -125.0}, 1000.0, 380.0, kRed, 1.0f},     // Equatorial Pacific
    {{-30.0, -110.0}, -900.0, 300.0, kTeal, 0.0f},  // South-east Pacific
    {{-42.0, -150.0}, 800.0, 330.0, kOrange, 0.0f}, // South Pacific
    {{32.0, -45.0}, 900.0, 330.0, kOrange, 1.0f},   // North Atlantic
    {{-25.0, -15.0}, 900.0, 330.0, kRed, 1.0f},     // South Atlantic
    {{-10.0, 80.0}, 900.0, 330.0, kGold, 1.0f},     // Indian Ocean
    {{-35.0, 85.0}, -900.0, 360.0, kOrange, 0.0f},  // Southern Indian Ocean
};

constexpr int32_t kSpots = 560;          ///< places tried, spread evenly over the globe
constexpr double kMaxLengthKm = 380.0;
constexpr double kMinLengthKm = 220.0;   ///< in open water
constexpr double kShrink[] = {1.0, 0.7, 0.5, 0.35}; ///< tried in turn where the water is narrow
constexpr double kMaxLatitude = 84.0;    ///< leaves the North Pole to the horse

/// @brief Repeatable pseudo-random number in [0, 1).
double scatter(const int32_t index, const double salt)
{
    const double x = std::sin(static_cast<double>(index) * 12.9898 + salt * 78.233) * 43758.5453;
    return x - std::floor(x);
}

/// @brief The dry land around the Caspian lies below sea level, so the map
///        shows it as sea.
bool near_caspian(const geo::LatLon& at)
{
    return at.lat_deg > 35.0 && at.lat_deg < 51.0 && at.lon_deg > 43.0 && at.lon_deg < 57.0;
}

/// @brief Point on a loop, `angle` radians round it.
simd_double3 loop_point(const FishLoop& loop, const double angle)
{
    const simd_double3 up = geo::to_unit_vector(loop.centre);
    const simd_double3 east = simd_normalize(simd_make_double3(-up.y, up.x, 0.0));
    const simd_double3 north = simd_cross(up, east);
    const double wander = 1.0 + kWander * std::sin(3.0 * angle + loop.centre.lon_deg);
    const double reach = std::abs(loop.radius_km) * wander / kEarthRadiusKm;
    return up * std::cos(reach) + (east * std::cos(angle) + north * std::sin(angle)) * std::sin(reach);
}

/// @brief True if a fish stays off the land from nose to tail all the way round.
bool at_sea(const FishLoop& loop, const geo::ElevationMap& map)
{
    constexpr int32_t kSteps = 72;
    for (int32_t i = 0; i < kSteps; ++i) {
        const double angle = 2.0 * std::numbers::pi * i / kSteps;
        const simd_double3 dir = loop_point(loop, angle);
        const simd_double3 along = simd_normalize(loop_point(loop, angle + 1e-3) - dir);
        for (const double part : {-0.5, 0.0, 0.5}) {
            const geo::LatLon at = geo::from_vector(dir + along * (part * loop.length_km / kEarthRadiusKm));
            if (map.height_m(at) > 0.0 || near_caspian(at))
                return false;
        }
    }
    return true;
}

} // namespace

std::vector<FishLoop> stock_oceans(const geo::ElevationMap* map)
{
    if (map == nullptr)
        return {std::begin(kHandPlaced), std::end(kHandPlaced)};
    std::vector<FishLoop> loops;
    loops.reserve(kSpots);
    for (int32_t i = 0; i < kSpots; ++i) {
        // Golden-angle spiral: even spacing over the sphere.
        const geo::LatLon spot{
            .lat_deg = geo::to_degrees(std::asin(1.0 - 2.0 * (i + 0.5) / kSpots)),
            .lon_deg = geo::wrap_longitude(std::fmod(i * 137.50776405, 360.0)),
        };
        if (std::abs(spot.lat_deg) > kMaxLatitude)
            continue;
        const double length = kMinLengthKm + (kMaxLengthKm - kMinLengthKm) * scatter(i, 1.0);
        const double radius = length * (1.1 + 0.7 * scatter(i, 2.0));
        const Coat& coat = kCoats[static_cast<size_t>(scatter(i, 3.0) * std::size(kCoats))];
        for (const double shrink : kShrink) {
            const FishLoop loop{
                .centre = spot,
                .radius_km = scatter(i, 4.0) < 0.5 ? -radius * shrink : radius * shrink,
                .length_km = length * shrink,
                .color = coat.color,
                .patches = coat.patches,
            };
            if (at_sea(loop, *map)) {
                loops.emplace_back(loop);
                break;
            }
        }
    }
    return loops;
}

std::vector<Fish> school_of_fish(const std::span<const FishLoop> loops, const double now_s)
{
    std::vector<Fish> school;
    school.reserve(loops.size());
    for (const FishLoop& loop : loops) {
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

bool fish_above_horizon(const Fish& fish, const simd_double3 camera_pos)
{
    const double camera_r = simd_length(camera_pos);
    const double horizon = std::acos(std::clamp(kEarthRadiusKm / camera_r, -1.0, 1.0));
    const double away = std::acos(std::clamp(simd_dot(fish.dir, camera_pos) / camera_r, -1.0, 1.0));
    // Allowing for its length.
    return away < horizon + 0.5 * fish.length_km / kEarthRadiusKm;
}

bool fish_in_view(const Fish& fish, const simd_double3 camera_pos, const simd_double3 forward,
                  const double half_fov_rad)
{
    if (!fish_above_horizon(fish, camera_pos))
        return false;
    const double half_km = 0.5 * fish.length_km;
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

#include "app/terrain.h"

#include <algorithm>
#include <cmath>

namespace app {

namespace {

constexpr int32_t kMaxMarchSteps = 20000;
constexpr double kRimFraction = 0.18; ///< rim height as a fraction of the depth
constexpr double kRimWidth = 0.35;    ///< rim width as a fraction of the radius

} // namespace

double crater_offset_km(const Crater& crater, const simd_double3 unit_dir)
{
    const double r = simd_length(unit_dir - crater.dir) * kEarthRadiusKm / crater.radius_km;
    if (r >= 2.5)
        return 0.0;
    const double bowl = r < 1.0 ? crater.depth_km * (r * r - 1.0) : 0.0;
    const double x = (r - 1.0) / kRimWidth;
    return bowl + kRimFraction * crater.depth_km * std::exp(-x * x);
}

double ground_km(const Terrain& terrain, const geo::LatLon& position)
{
    double h = 0.0;
    if (terrain.map != nullptr && terrain.exaggeration > 0.0)
        h = terrain.map->height_m(position) * 0.001 * terrain.exaggeration;
    if (terrain.craters.empty())
        return h;
    const simd_double3 dir = geo::to_unit_vector(position);
    for (const Crater& crater : terrain.craters)
        h += crater_offset_km(crater, dir);
    return std::max(h, 0.0);
}

std::optional<simd_double3> raycast_ground(const Terrain& terrain, const simd_double3 origin,
                                           const simd_double3 dir_in)
{
    const simd_double3 dir = simd_normalize(dir_in);
    double top_km = 2.0; // crater rims
    if (terrain.map != nullptr && terrain.exaggeration > 0.0)
        top_km += terrain.map->max_height_m() * 0.001 * terrain.exaggeration;
    const double top = kEarthRadiusKm + top_km;
    const double b = simd_dot(origin, dir);
    const double c = simd_length_squared(origin) - top * top;
    const double disc = b * b - c;
    if (disc <= 0.0)
        return std::nullopt;
    double t = std::max(0.0, -b - std::sqrt(disc));
    const double t_exit = -b + std::sqrt(disc);
    if (t_exit <= 0.0)
        return std::nullopt;

    const auto clearance = [&](const double at) {
        const simd_double3 p = origin + dir * at;
        return simd_length(p) - kEarthRadiusKm - ground_km(terrain, geo::from_vector(p));
    };
    double t_prev = t;
    for (int32_t i = 0; i < kMaxMarchSteps && t < t_exit; ++i) {
        const double d = clearance(t);
        if (d <= 0.0) {
            double lo = t_prev;
            double hi = t;
            for (int32_t k = 0; k < 50; ++k) {
                const double mid = 0.5 * (lo + hi);
                if (clearance(mid) > 0.0)
                    lo = mid;
                else
                    hi = mid;
            }
            return origin + dir * hi;
        }
        t_prev = t;
        t += std::max(d * 0.4, 1e-4 + t * 1e-6);
    }
    return std::nullopt;
}

void push_edit(EditTimeline& timeline, const Crater& crater)
{
    timeline.edits.resize(timeline.applied);
    timeline.edits.emplace_back(crater);
    timeline.applied = timeline.edits.size();
}

int32_t step_timeline(EditTimeline& timeline, const int32_t steps)
{
    const int64_t target = std::clamp<int64_t>(static_cast<int64_t>(timeline.applied) + steps, 0,
                                               static_cast<int64_t>(timeline.edits.size()));
    const int32_t moved = static_cast<int32_t>(target - static_cast<int64_t>(timeline.applied));
    timeline.applied = static_cast<size_t>(target);
    return moved;
}

std::span<const Crater> applied_edits(const EditTimeline& timeline)
{
    return std::span<const Crater>(timeline.edits.data(), timeline.applied);
}

} // namespace app

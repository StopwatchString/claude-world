#ifndef WORLD_RENDERER_APP_FISH_H
#define WORLD_RENDERER_APP_FISH_H

#include "geo/elevation.h"
#include "geo/geo.h"

#include <simd/simd.h>

#include <span>
#include <vector>

namespace app {

/// @brief A fish and the loop it swims, over and over.
struct FishLoop {
    geo::LatLon centre;
    double radius_km;  ///< negative swims clockwise
    double length_km;  ///< of the fish
    simd_float3 color; ///< linear albedo of its back
    float patches;     ///< white koi patches: 0 none .. 1
};

/// @brief One giant fish, swimming just under the sea surface.
struct Fish {
    simd_double3 dir;     ///< unit vector to its middle, world frame
    simd_double3 forward; ///< unit tangent toward its head
    double length_km;
    double beat_rad;      ///< phase of the tail beat, [0, 2 pi)
    simd_float3 color;    ///< linear albedo of the back
    float patches;        ///< white koi patches: 0 none .. 1
};

/// @brief Spreads fish evenly over the seas, smaller ones where the water is
///        narrow. Always the same fish for the same map.
/// @param map Tells sea from land; null gives a few hand-placed fish.
[[nodiscard]] std::vector<FishLoop> stock_oceans(const geo::ElevationMap* map);

/// @brief Every fish at `now_s`; its place depends on the time alone.
[[nodiscard]] std::vector<Fish> school_of_fish(std::span<const FishLoop> loops, double now_s);

/// @brief True if any part of the fish is on the camera's side of the horizon.
[[nodiscard]] bool fish_above_horizon(const Fish& fish, simd_double3 camera_pos);

/// @brief True if the fish is on screen (roughly; errs toward true) and large
///        enough there for its swimming to show.
/// @param forward Unit view direction.
/// @param half_fov_rad Angle from the view direction to a screen corner.
[[nodiscard]] bool fish_in_view(const Fish& fish, simd_double3 camera_pos, simd_double3 forward,
                                double half_fov_rad);

} // namespace app

#endif // WORLD_RENDERER_APP_FISH_H

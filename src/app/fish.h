#ifndef WORLD_RENDERER_APP_FISH_H
#define WORLD_RENDERER_APP_FISH_H

#include <simd/simd.h>

#include <vector>

namespace app {

/// @brief One giant fish, swimming just under the sea surface.
struct Fish {
    simd_double3 dir;     ///< unit vector to its middle, world frame
    simd_double3 forward; ///< unit tangent toward its head
    double length_km;
    double beat_rad;      ///< phase of the tail beat, [0, 2 pi)
    simd_float3 color;    ///< linear albedo of the back
    float patches;        ///< white koi patches: 0 none .. 1
};

/// @brief Every fish at `now_s`. Each circles its own stretch of open sea, so
///        its place depends on the time alone.
[[nodiscard]] std::vector<Fish> school_of_fish(double now_s);

/// @brief True if the fish is on screen (roughly; errs toward true) and large
///        enough there for its swimming to show.
/// @param forward Unit view direction.
/// @param half_fov_rad Angle from the view direction to a screen corner.
[[nodiscard]] bool fish_in_view(const Fish& fish, simd_double3 camera_pos, simd_double3 forward,
                                double half_fov_rad);

} // namespace app

#endif // WORLD_RENDERER_APP_FISH_H

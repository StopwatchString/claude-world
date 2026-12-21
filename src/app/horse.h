#ifndef WORLD_RENDERER_APP_HORSE_H
#define WORLD_RENDERER_APP_HORSE_H

#include "app/terrain.h"

#include <simd/simd.h>

namespace app {

/// @brief Where the North Pole horse is and what explosions have done to it.
struct HorseState {
    simd_double3 position; ///< feet, world km
    simd_double3 spin;     ///< rotation axis * angle (radians), world frame
    double char_amount;    ///< 0 pristine .. 1 burnt black
    bool alive;
};

/// @brief The horse at `now_s`: standing on the pole, or flung by the first
///        applied crater whose blast reached it (flight, tumble, landing
///        upside down). Derived from the craters, so undo brings it back.
/// @param scale Horse size (1 = 2.7 m tall), for where its back rests once flipped.
[[nodiscard]] HorseState horse_state(const Terrain& terrain, double now_s, double scale);

} // namespace app

#endif // WORLD_RENDERER_APP_HORSE_H

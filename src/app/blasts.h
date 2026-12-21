#ifndef WORLD_RENDERER_APP_BLASTS_H
#define WORLD_RENDERER_APP_BLASTS_H

#include "app/annotations.h"
#include "app/terrain.h"
#include "render/renderer.h"

#include <simd/simd.h>

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace app {

/// @brief What the fire buttons set off.
enum class Weapon : int8_t {
    Unset = 0,
    Charge, ///< demolition charge; size follows the distance to the target
    Nuke,   ///< tactical nuke (~10 kt): fixed size, fireball and mushroom cloud
    Size,
};

/// @brief Lowercase name of a weapon.
constexpr std::string_view enum_to_string(const Weapon weapon)
{
    switch (weapon) {
    case Weapon::Unset: return "unset";
    case Weapon::Charge: return "charge";
    case Weapon::Nuke: return "nuke";
    case Weapon::Size: break;
    }
    return "size";
}

/// @brief One explosion's visual effect. Particles are analytic in the
///        blast's age, so the state is just where, how big and how old.
struct Blast {
    Weapon weapon;
    simd_double3 ground; ///< world point of the impact (km)
    simd_double3 up;     ///< local vertical
    simd_double3 east;
    simd_double3 north;
    double scale_km;     ///< effect size unit
    double age_s;
    uint32_t seed;
};

/// @brief The crater a weapon leaves at `ground` (world km).
/// @param distance_km Camera distance to the target (sizes the charge).
/// @param now_s App clock, for the bowl's grow-in.
[[nodiscard]] Crater make_crater(Weapon weapon, simd_double3 ground, double distance_km, double now_s);

/// @brief Starts the effect for a crater made by `weapon`.
[[nodiscard]] Blast make_blast(Weapon weapon, const Crater& crater, simd_double3 ground, uint32_t seed);

/// @brief True once the effect has fully faded.
[[nodiscard]] bool blast_finished(const Blast& blast);

/// @brief Sprites (flash, fireball, sparks, debris, smoke, mushroom cloud,
///        shock front) for this frame, sorted back to front.
[[nodiscard]] std::vector<render::MarkerQuad> blast_markers(const Blast& blast, const render::FrameParams& frame,
                                                            const Viewport& viewport);

/// @brief Camera shake for this frame (radians), from blasts near the camera.
[[nodiscard]] double blast_shake(const Blast& blast, simd_double3 camera);

} // namespace app

#endif // WORLD_RENDERER_APP_BLASTS_H

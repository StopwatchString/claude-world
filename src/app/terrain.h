#ifndef WORLD_RENDERER_APP_TERRAIN_H
#define WORLD_RENDERER_APP_TERRAIN_H

#include "geo/elevation.h"
#include "geo/geo.h"

#include <simd/simd.h>

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace app {

constexpr double kEarthRadiusKm = 6371.0;

/// @brief An explosion crater: a bowl with a raised rim, added to the
///        ground height, plus a scorched area around it.
struct Crater {
    simd_double3 dir;  ///< unit vector to the centre
    double radius_km;  ///< bowl radius (the rim)
    double depth_km;   ///< bowl depth below the surrounding ground
    double scorch_km;  ///< radius of the burnt ground
    double created_s;  ///< app clock when it was made (the bowl grows in)
    double grow_s;     ///< seconds to reach full depth
};

/// @brief Ground heights the camera collides with and orbits on.
struct Terrain {
    const geo::ElevationMap* map;   ///< null: the ground is the sea-level sphere
    double exaggeration;            ///< height multiplier; 0 also means sea level
    std::span<const Crater> craters; ///< applied explosion craters
};

/// @brief Height change (km) a crater makes at `unit_dir`, at full depth.
///        Same profile as the shader's crater_profile().
[[nodiscard]] double crater_offset_km(const Crater& crater, simd_double3 unit_dir);

/// @brief Ground height above sea level (km, exaggerated, with craters;
///        never below sea level) at `position`.
[[nodiscard]] double ground_km(const Terrain& terrain, const geo::LatLon& position);

/// @brief First point where a ray from `origin` along `dir` meets the
///        ground (world frame, km).
/// @return nullopt if the ray misses the Earth.
[[nodiscard]] std::optional<simd_double3> raycast_ground(const Terrain& terrain, simd_double3 origin,
                                                         simd_double3 dir);

/// @brief Undoable list of terrain edits (craters). Making a new edit after
///        undoing drops the undone ones (no redo branches).
struct EditTimeline {
    std::vector<Crater> edits;
    size_t applied; ///< edits[0, applied) are in effect
};

/// @brief Adds an edit, discarding anything that was undone.
void push_edit(EditTimeline& timeline, const Crater& crater);

/// @brief Moves `steps` edits back (negative) or forward (positive) in the
///        timeline, as far as possible.
/// @return How many steps it actually moved.
int32_t step_timeline(EditTimeline& timeline, int32_t steps);

/// @brief The edits in effect.
[[nodiscard]] std::span<const Crater> applied_edits(const EditTimeline& timeline);

} // namespace app

#endif // WORLD_RENDERER_APP_TERRAIN_H

#ifndef CLAUDE_WORLD_GEO_BORDERS_H
#define CLAUDE_WORLD_GEO_BORDERS_H

#include "geo/country_shapes.h"

#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace geo {

/// @brief Fixed-point angle: 2^32 units per turn (~1 cm on the ground), so
///        differences wrap across the antimeridian by themselves.
[[nodiscard]] int32_t to_angle_units(double degrees);

/// @brief A straight (in lat/long) piece of border. Layout matches the shader.
struct BorderSegment {
    int32_t lon0; ///< angle units
    int32_t lat0;
    int32_t lon1;
    int32_t lat1;
    uint32_t countries; ///< right | left << 16, seen along 0 -> 1: country index + 1, 0 = none (sea)
};

/// @brief One level of detail: a lat/long grid whose cells list the segments
///        within `margin_deg` of them. Layout matches the shader.
struct BorderLevel {
    float margin_deg; ///< great-circle degrees
    float cell_deg;
    uint32_t columns; ///< west to east from -180
    uint32_t rows;    ///< south to north from -90
    uint32_t first_cell;
};

/// @brief All borders, ready for "nearest border to this point" lookups.
struct BorderMap {
    std::vector<BorderLevel> levels;     ///< finest first
    std::vector<uint32_t> cell_starts;   ///< cell c lists cell_segments [cell_starts[c], cell_starts[c + 1])
    std::vector<uint32_t> cell_segments; ///< indices into segments, grouped by cell
    std::vector<BorderSegment> segments; ///< of all levels
    std::vector<std::pair<uint32_t, uint32_t>> neighbours; ///< country index pairs sharing a border, first < second
};

/// @brief Turns country outlines into a border map. A border shared by two
///        countries becomes a single line that knows both, at every level, so
///        neighbours can never overlap or drift apart.
[[nodiscard]] BorderMap build_border_map(std::span<const CountryShape> countries);

/// @brief Simplifies one closed ring to within `tolerance_deg`, keeping at
///        least a triangle.
[[nodiscard]] std::vector<LatLon> simplify_ring(std::span<const LatLon> ring, double tolerance_deg);

} // namespace geo

#endif // CLAUDE_WORLD_GEO_BORDERS_H

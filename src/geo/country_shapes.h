#ifndef CLAUDE_WORLD_GEO_COUNTRY_SHAPES_H
#define CLAUDE_WORLD_GEO_COUNTRY_SHAPES_H

#include "geo/geo.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace geo {

/// @brief One country's outline and label data.
struct CountryShape {
    std::string name;                       ///< UTF-8, unabbreviated
    bool sovereign;                         ///< a state of its own, not a dependency, lease or disputed area
    std::vector<std::vector<LatLon>> rings; ///< closed (first == last); the country is on the right of every edge
};

/// @brief Reads Natural Earth "admin_0_countries" (ESRI shapefile).
/// @param shp Contents of the .shp file.
/// @param dbf Contents of the .dbf file.
/// @return nullopt (with a message on stderr) if either is malformed.
[[nodiscard]] std::optional<std::vector<CountryShape>> parse_country_shapes(std::span<const uint8_t> shp,
                                                                            std::span<const uint8_t> dbf);

} // namespace geo

#endif // CLAUDE_WORLD_GEO_COUNTRY_SHAPES_H

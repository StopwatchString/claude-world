#ifndef WORLD_RENDERER_GEO_COUNTRY_SHAPES_H
#define WORLD_RENDERER_GEO_COUNTRY_SHAPES_H

#include "geo/geo.h"

#include <optional>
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
/// @param base_path Path without extension; reads base_path.shp and .dbf.
/// @return nullopt (with a message on stderr) if a file is missing or malformed.
[[nodiscard]] std::optional<std::vector<CountryShape>> load_country_shapes(const std::string& base_path);

} // namespace geo

#endif // WORLD_RENDERER_GEO_COUNTRY_SHAPES_H

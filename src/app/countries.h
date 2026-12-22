#ifndef WORLD_RENDERER_APP_COUNTRIES_H
#define WORLD_RENDERER_APP_COUNTRIES_H

#include "geo/borders.h"
#include "geo/elevation.h"
#include "geo/geo.h"
#include "render/renderer.h"
#include "ui/label_atlas.h"

#include <simd/simd.h>

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace app {

/// @brief One outline of a landmass, for finding out where it is on screen.
struct LandRing {
    std::array<std::vector<simd_double4>, 3> outlines; ///< coarse to fine: unit direction, ground height (km)
    simd_double3 centre; ///< unit direction
    double radius_km;    ///< everything is within this of the centre
};

/// @brief Rings close enough together to share a label (not France and its
///        overseas parts). The largest ring comes first.
struct Landmass {
    std::vector<LandRing> rings;
    double area_km2;
};

/// @brief A country's name and the land it belongs on.
struct CountryLabel {
    std::vector<Landmass> lands;
    bool minor; ///< a speck that is not a country: may go unnamed
    simd_float3 color;      ///< sRGB, white with a hint of the border color
    simd_float3 line_color; ///< sRGB, the border color
    ui::LabelText text;
};

/// @brief Everything needed to draw the countries.
struct Countries {
    geo::BorderMap borders;
    std::vector<simd_float3> colors;  ///< linear, one per country
    std::vector<CountryLabel> labels; ///< largest country first
    render::AlphaImage label_atlas;
};

/// @brief Loads outlines and names, and gives every country its own color,
///        chosen to stand out from its neighbours'.
/// @param base_path See geo::load_country_shapes().
/// @param elevation Ground heights, or nullptr for a sea-level Earth.
[[nodiscard]] std::optional<Countries> load_countries(const std::string& base_path,
                                                      const geo::ElevationMap* elevation);

} // namespace app

#endif // WORLD_RENDERER_APP_COUNTRIES_H

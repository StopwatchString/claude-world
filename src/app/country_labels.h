#ifndef WORLD_RENDERER_APP_COUNTRY_LABELS_H
#define WORLD_RENDERER_APP_COUNTRY_LABELS_H

#include "app/countries.h"
#include "render/renderer.h"

#include <simd/simd.h>

#include <span>
#include <vector>

namespace app {

/// @brief Screen size and scale the annotations are laid out for.
struct Viewport {
    uint32_t width;  ///< pixels
    uint32_t height; ///< pixels
    float scale;     ///< pixels per point
};

/// @brief An axis-aligned screen rectangle in pixels (top-left origin).
struct ScreenRect {
    float x0;
    float y0;
    float x1;
    float y1;
};

/// @brief Country names to draw.
struct CountryNames {
    std::vector<render::GlyphQuad> glyphs;
    std::vector<render::MarkerQuad> leaders; ///< lines from names that had to move away to their country
};

/// @brief Names every country in view, centred on the part of it that is on
///        screen and sized to fit there. A name without room shrinks, then
///        moves to the nearest free spot, tied to its country by a line; only specks of land that are not
///        countries (CountryLabel::minor) are left out when crowded.
/// @param taken Areas to keep clear of; the placed names are added.
[[nodiscard]] CountryNames place_country_labels(const render::FrameParams& frame, const Viewport& viewport,
                                                std::span<const CountryLabel> countries,
                                                std::vector<ScreenRect>& taken);

} // namespace app

#endif // WORLD_RENDERER_APP_COUNTRY_LABELS_H

#ifndef WORLD_RENDERER_APP_ANNOTATIONS_H
#define WORLD_RENDERER_APP_ANNOTATIONS_H

#include "app/surface_camera.h"
#include "geo/geo.h"
#include "render/renderer.h"
#include "ui/glyph_atlas.h"

#include <simd/simd.h>

#include <cstdint>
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

/// @brief Which annotations to build.
struct AnnotationSettings {
    bool grid_labels;  ///< label the lat/long lines through the focus (needs a grid mode)
    bool sky_markers;  ///< Sun/Moon highlight rings, edge arrows and overhead points
    geo::LatLon focus; ///< where the grid labels cross
    Terrain terrain;   ///< labels and ground markers sit on the ground
    std::vector<ScreenRect> reserved; ///< keep labels out of these (e.g. the panel)
};

/// @brief The lat/long grid steps the shader draws for `mode`, coarsest
///        first (degrees; empty when the grid is off).
[[nodiscard]] std::vector<double> grid_ladder(render::GridMode mode);

/// @brief Builds grid labels and Sun/Moon markers for one frame.
[[nodiscard]] render::Annotations build_annotations(const render::FrameParams& frame, const Viewport& viewport,
                                                    const AnnotationSettings& settings,
                                                    const ui::GlyphAtlas& atlas);

} // namespace app

#endif // WORLD_RENDERER_APP_ANNOTATIONS_H

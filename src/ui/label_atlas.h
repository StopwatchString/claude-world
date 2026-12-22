#ifndef WORLD_RENDERER_UI_LABEL_ATLAS_H
#define WORLD_RENDERER_UI_LABEL_ATLAS_H

#include "render/renderer.h"

#include <simd/simd.h>

#include <span>
#include <string>
#include <vector>

namespace ui {

/// @brief One placed glyph of a label, in ems from the label's centre (y down).
struct LabelGlyph {
    simd_float4 rect; ///< x, y (top-left), width, height
    simd_float4 uv;   ///< u0, v0, u1, v1 in the atlas
};

/// @brief A label laid out once, drawable at any size.
struct LabelText {
    std::vector<LabelGlyph> glyphs;
    simd_float2 size; ///< ems, ink only
};

/// @brief A signed-distance-field glyph atlas (crisp at any scale) and the
///        labels laid out with it.
struct LabelAtlas {
    render::AlphaImage image; ///< 0.5 = glyph edge; see render::kLabelSpreadTexels
    std::vector<LabelText> texts; ///< same order as the names
};

/// @brief Lays out names in letter-spaced bold capitals (Avenir Next).
/// @param names UTF-8; a newline starts a new, centred line.
[[nodiscard]] LabelAtlas build_label_atlas(std::span<const std::string> names);

/// @brief Glyph quads for a label centred on a screen position.
/// @param em_px Font size in pixels.
/// @param color sRGB, straight alpha.
[[nodiscard]] std::vector<render::GlyphQuad> place_label(const LabelText& text, simd_float2 centre_px, float em_px,
                                                         simd_float4 color);

} // namespace ui

#endif // WORLD_RENDERER_UI_LABEL_ATLAS_H

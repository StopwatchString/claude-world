#ifndef WORLD_RENDERER_UI_GLYPH_ATLAS_H
#define WORLD_RENDERER_UI_GLYPH_ATLAS_H

#include "render/renderer.h"

#include <simd/simd.h>

#include <cstdint>
#include <string_view>
#include <vector>

namespace ui {

/// @brief Monospaced glyphs (printable ASCII plus ° ′ ″) rendered into one
///        coverage texture, one fixed-size cell per glyph.
struct GlyphAtlas {
    render::AlphaImage image;
    std::vector<char32_t> codepoints; ///< cell i holds codepoints[i]
    uint32_t columns;                 ///< cells per atlas row
    uint32_t cell_width;              ///< pixels, including padding
    uint32_t cell_height;
    uint32_t padding;                 ///< empty pixels around each glyph (room for the halo)
    float advance;                    ///< pixels from one glyph to the next
    float line_height;                ///< pixels
    float scale;                      ///< pixels per point it was built for
};

/// @brief Renders the atlas with CoreText (Menlo-Bold).
/// @param scale Pixels per point (the window's backing scale).
[[nodiscard]] GlyphAtlas build_glyph_atlas(float scale);

/// @brief Lays out one line of UTF-8 text as glyph quads. Unknown characters
///        advance without drawing.
/// @param position Anchor point, pixels from the top-left of the screen.
/// @param anchor Which point of the text box sits at `position`: (0, 0) is
///        the top-left corner, (0.5, 0.5) the centre, (1, 1) the bottom-right.
/// @param color sRGB, straight alpha.
/// @return The quads, left to right.
[[nodiscard]] std::vector<render::GlyphQuad> layout_text(const GlyphAtlas& atlas, std::string_view utf8,
                                                         simd_float2 position, simd_float2 anchor,
                                                         simd_float4 color);

/// @brief Size of a line of text in pixels.
[[nodiscard]] simd_float2 text_size(const GlyphAtlas& atlas, std::string_view utf8);

} // namespace ui

#endif // WORLD_RENDERER_UI_GLYPH_ATLAS_H

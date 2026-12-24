#include "ui/glyph_atlas.h"

#include "assets/assets.h"
#include "ui/utf8.h"

#include "imstb_truetype.h"

#include <cmath>
#include <cstdint>
#include <optional>

namespace ui {

namespace {

constexpr float kFontPoints = 11.5f;
constexpr uint32_t kPaddingPoints = 3;
constexpr uint32_t kColumns = 16;

/// @brief Index of `cp` in the atlas, if it has a cell.
std::optional<uint32_t> cell_of(const GlyphAtlas& atlas, const char32_t cp)
{
    if (cp >= 0x20 && cp <= 0x7E)
        return static_cast<uint32_t>(cp - 0x20);
    for (size_t i = 0x7F - 0x20; i < atlas.codepoints.size(); ++i)
        if (atlas.codepoints[i] == cp)
            return static_cast<uint32_t>(i);
    return std::nullopt;
}

} // namespace

GlyphAtlas build_glyph_atlas(const float scale)
{
    GlyphAtlas atlas{};
    atlas.codepoints.reserve(0x7F - 0x20 + 3);
    for (char32_t cp = 0x20; cp <= 0x7E; ++cp)
        atlas.codepoints.emplace_back(cp);
    atlas.codepoints.emplace_back(U'°');
    atlas.codepoints.emplace_back(U'′');
    atlas.codepoints.emplace_back(U'″');

    stbtt_fontinfo font{};
    const std::span<const uint8_t> ttf = assets::font(assets::Font::MonoBold);
    if (stbtt_InitFont(&font, ttf.data(), 0) == 0)
        return atlas; // cannot happen: the font is built in
    const float to_px = stbtt_ScaleForMappingEmToPixels(&font, kFontPoints * scale);
    int ascent = 0;
    int descent = 0;
    int line_gap = 0;
    stbtt_GetFontVMetrics(&font, &ascent, &descent, &line_gap);
    int advance = 0;
    int bearing = 0;
    stbtt_GetCodepointHMetrics(&font, 'M', &advance, &bearing);

    atlas.scale = scale;
    atlas.padding = static_cast<uint32_t>(std::ceil(kPaddingPoints * scale));
    atlas.advance = static_cast<float>(advance) * to_px;
    atlas.line_height = std::ceil(static_cast<float>(ascent - descent) * to_px);
    atlas.columns = kColumns;
    atlas.cell_width = static_cast<uint32_t>(std::ceil(atlas.advance)) + 2 * atlas.padding;
    atlas.cell_height = static_cast<uint32_t>(atlas.line_height) + 2 * atlas.padding;
    const uint32_t rows = (static_cast<uint32_t>(atlas.codepoints.size()) + kColumns - 1) / kColumns;
    atlas.image.width = atlas.cell_width * kColumns;
    atlas.image.height = atlas.cell_height * rows;
    atlas.image.pixels.resize(static_cast<size_t>(atlas.image.width) * atlas.image.height);

    const int32_t baseline = static_cast<int32_t>(std::lround(static_cast<float>(ascent) * to_px));
    for (size_t i = 0; i < atlas.codepoints.size(); ++i) {
        const int cp = static_cast<int>(atlas.codepoints[i]);
        int x0 = 0;
        int y0 = 0;
        int x1 = 0;
        int y1 = 0;
        stbtt_GetCodepointBitmapBox(&font, cp, to_px, to_px, &x0, &y0, &x1, &y1);
        if (x1 <= x0 || y1 <= y0)
            continue;
        const uint32_t cell_x = static_cast<uint32_t>(i) % kColumns * atlas.cell_width;
        const uint32_t cell_y = static_cast<uint32_t>(i) / kColumns * atlas.cell_height;
        const uint32_t left = static_cast<uint32_t>(static_cast<int32_t>(cell_x + atlas.padding) + x0);
        const uint32_t top = static_cast<uint32_t>(static_cast<int32_t>(cell_y + atlas.padding) + baseline + y0);
        stbtt_MakeCodepointBitmap(&font, atlas.image.pixels.data() + static_cast<size_t>(top) * atlas.image.width + left,
                                  x1 - x0, y1 - y0, static_cast<int>(atlas.image.width), to_px, to_px, cp);
    }
    return atlas;
}

simd_float2 text_size(const GlyphAtlas& atlas, const std::string_view utf8)
{
    uint32_t count = 0;
    for (size_t i = 0; i < utf8.size();) {
        next_codepoint(utf8, i);
        ++count;
    }
    return simd_make_float2(atlas.advance * static_cast<float>(count), atlas.line_height);
}

std::vector<render::GlyphQuad> layout_text(const GlyphAtlas& atlas, const std::string_view utf8,
                                           const simd_float2 position, const simd_float2 anchor,
                                           const simd_float4 color)
{
    std::vector<render::GlyphQuad> quads;
    quads.reserve(utf8.size());
    const simd_float2 size = text_size(atlas, utf8);
    const float pad = static_cast<float>(atlas.padding);
    const simd_float2 origin = simd_make_float2(std::round(position.x - anchor.x * size.x),
                                                std::round(position.y - anchor.y * size.y));
    const float inv_w = 1.0f / static_cast<float>(atlas.image.width);
    const float inv_h = 1.0f / static_cast<float>(atlas.image.height);
    float x = origin.x;
    for (size_t i = 0; i < utf8.size();) {
        const char32_t cp = next_codepoint(utf8, i);
        const std::optional<uint32_t> cell = cell_of(atlas, cp);
        if (cell && cp != U' ') {
            const float u0 = static_cast<float>((*cell % atlas.columns) * atlas.cell_width);
            const float v0 = static_cast<float>((*cell / atlas.columns) * atlas.cell_height);
            const float w = static_cast<float>(atlas.cell_width);
            const float h = static_cast<float>(atlas.cell_height);
            quads.emplace_back(render::GlyphQuad{
                .rect = simd_make_float4(x - pad, origin.y - pad, w, h),
                .uv = simd_make_float4(u0 * inv_w, v0 * inv_h, (u0 + w) * inv_w, (v0 + h) * inv_h),
                .color = color,
            });
        }
        x += atlas.advance;
    }
    return quads;
}

} // namespace ui

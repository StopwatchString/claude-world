#include "ui/label_atlas.h"

#include "assets/assets.h"
#include "ui/utf8.h"

#include "imstb_truetype.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <string_view>

namespace ui {

namespace {

constexpr uint32_t kEmTexels = 64;   ///< atlas resolution
constexpr uint32_t kSupersample = 3; ///< glyphs are drawn this much larger, then reduced
constexpr uint32_t kAtlasWidth = 1024;
constexpr float kTrackingEm = 0.10f; ///< extra space between letters
constexpr float kLineEm = 1.05f;     ///< between baselines

/// @brief Where a glyph sits in the atlas and around its origin.
struct GlyphCell {
    simd_float4 uv;   ///< texels until the atlas height is known
    simd_float4 rect; ///< ems from the glyph origin on the baseline (y down)
};

/// @brief One dimension of the exact squared Euclidean distance transform
///        (Felzenszwalb & Huttenlocher).
void distance_transform_1d(const std::vector<float>& f, const size_t n, std::vector<float>& out,
                           std::vector<size_t>& v, std::vector<float>& z)
{
    size_t k = 0;
    v[0] = 0;
    z[0] = -1e20f;
    z[1] = 1e20f;
    const auto crossing = [&](const size_t q, const size_t p) {
        const float fq = static_cast<float>(q);
        const float fp = static_cast<float>(p);
        return ((f[q] + fq * fq) - (f[p] + fp * fp)) / (2.0f * (fq - fp));
    };
    for (size_t q = 1; q < n; ++q) {
        float s = crossing(q, v[k]);
        while (k > 0 && s <= z[k]) {
            --k;
            s = crossing(q, v[k]);
        }
        ++k;
        v[k] = q;
        z[k] = s;
        z[k + 1] = 1e20f;
    }
    k = 0;
    for (size_t q = 0; q < n; ++q) {
        while (z[k + 1] < static_cast<float>(q))
            ++k;
        const float d = static_cast<float>(q) - static_cast<float>(v[k]);
        out[q] = d * d + f[v[k]];
    }
}

/// @brief Distance (pixels) from each pixel to the nearest one whose
///        inside-ness equals `inside`.
std::vector<float> distance_to(const std::vector<uint8_t>& mask, const size_t width, const size_t height,
                               const bool inside)
{
    std::vector<float> grid(width * height);
    for (size_t i = 0; i < grid.size(); ++i)
        grid[i] = (mask[i] >= 128) == inside ? 0.0f : 1e9f;
    const size_t longest = std::max(width, height);
    std::vector<float> line(longest);
    std::vector<float> out(longest);
    std::vector<size_t> v(longest);
    std::vector<float> z(longest + 1);
    for (size_t x = 0; x < width; ++x) {
        for (size_t y = 0; y < height; ++y)
            line[y] = grid[y * width + x];
        distance_transform_1d(line, height, out, v, z);
        for (size_t y = 0; y < height; ++y)
            grid[y * width + x] = out[y];
    }
    for (size_t y = 0; y < height; ++y) {
        std::copy_n(grid.begin() + static_cast<ptrdiff_t>(y * width), width, line.begin());
        distance_transform_1d(line, width, out, v, z);
        for (size_t x = 0; x < width; ++x)
            grid[y * width + x] = std::sqrt(out[x]);
    }
    return grid;
}

/// @brief Packs glyph distance fields into rows of a growing atlas.
struct Packer {
    render::AlphaImage image;
    uint32_t x;
    uint32_t y;
    uint32_t row_height;
    std::map<int32_t, GlyphCell> cells; ///< by glyph index
};

/// @brief Upper case for the Latin letters country names use.
char32_t to_upper(const char32_t cp)
{
    if ((cp >= U'a' && cp <= U'z') || (cp >= 0xE0 && cp <= 0xFE && cp != 0xF7))
        return cp - 0x20;
    if (cp >= 0x100 && cp <= 0x137 && cp != 0x131)
        return cp & ~char32_t{1};
    return cp;
}

/// @brief Draws a glyph, converts it to a distance field and packs it.
void add_glyph(Packer& packer, const stbtt_fontinfo& font, const int32_t glyph)
{
    constexpr float kEm = kEmTexels;
    constexpr int32_t kPad = static_cast<int32_t>(render::kLabelSpreadTexels) + 1;
    constexpr int32_t kSuper = static_cast<int32_t>(kSupersample);
    const float to_px = stbtt_ScaleForMappingEmToPixels(&font, kEm * kSupersample);
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
    stbtt_GetGlyphBitmapBox(&font, glyph, to_px, to_px, &x0, &y0, &x1, &y1); // y down
    if (x1 <= x0 || y1 <= y0) {
        packer.cells.emplace(glyph, GlyphCell{});
        return;
    }
    const auto floor_div = [](const int32_t a) { return a >= 0 ? a / kSuper : -((kSuper - 1 - a) / kSuper); };
    const int32_t left = floor_div(x0) - kPad;
    const int32_t top = floor_div(y0) - kPad;
    const uint32_t width = static_cast<uint32_t>(floor_div(x1 + kSuper - 1) + kPad - left);
    const uint32_t height = static_cast<uint32_t>(floor_div(y1 + kSuper - 1) + kPad - top);

    const size_t big_w = static_cast<size_t>(width) * kSupersample;
    const size_t big_h = static_cast<size_t>(height) * kSupersample;
    std::vector<uint8_t> mask(big_w * big_h, 0);
    const size_t first = static_cast<size_t>(y0 - top * kSuper) * big_w + static_cast<size_t>(x0 - left * kSuper);
    stbtt_MakeGlyphBitmap(&font, mask.data() + first, x1 - x0, y1 - y0, static_cast<int>(big_w), to_px, to_px, glyph);
    const std::vector<float> outside = distance_to(mask, big_w, big_h, true);
    const std::vector<float> inside = distance_to(mask, big_w, big_h, false);

    if (packer.x + width > kAtlasWidth) {
        packer.x = 0;
        packer.y += packer.row_height;
        packer.row_height = 0;
    }
    packer.row_height = std::max(packer.row_height, height);
    packer.image.height = std::max(packer.image.height, packer.y + height);
    packer.image.pixels.resize(static_cast<size_t>(kAtlasWidth) * packer.image.height, 0);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            // kSupersample is odd: the texel centre is a pixel centre.
            const size_t at = (static_cast<size_t>(y) * kSupersample + kSupersample / 2) * big_w +
                              static_cast<size_t>(x) * kSupersample + kSupersample / 2;
            const float d = (inside[at] - outside[at]) / kSupersample; // texels, + = inside
            const float value = std::clamp(0.5f + 0.5f * d / render::kLabelSpreadTexels, 0.0f, 1.0f);
            packer.image.pixels[static_cast<size_t>(packer.y + y) * kAtlasWidth + packer.x + x] =
                static_cast<uint8_t>(std::lround(value * 255.0f));
        }
    }
    packer.cells.emplace(glyph, GlyphCell{
        .uv = simd_make_float4(static_cast<float>(packer.x), static_cast<float>(packer.y),
                               static_cast<float>(packer.x + width), static_cast<float>(packer.y + height)),
        .rect = simd_make_float4(static_cast<float>(left) / kEm,
                                 static_cast<float>(top) / kEm,
                                 static_cast<float>(width) / kEm, static_cast<float>(height) / kEm),
    });
    packer.x += width;
}

/// @brief Lays out one line; glyphs end up relative to its start on the baseline.
/// @return The line's width in ems.
float add_line(Packer& packer, const stbtt_fontinfo& font, const std::string_view utf8, std::vector<LabelGlyph>& out)
{
    const float to_em = stbtt_ScaleForMappingEmToPixels(&font, 1.0f);
    float x = 0.0f;
    int32_t previous = 0;
    for (size_t i = 0; i < utf8.size();) {
        const int32_t glyph = stbtt_FindGlyphIndex(&font, static_cast<int>(to_upper(next_codepoint(utf8, i))));
        if (previous != 0)
            x += static_cast<float>(stbtt_GetGlyphKernAdvance(&font, previous, glyph)) * to_em;
        previous = glyph;
        if (!packer.cells.contains(glyph))
            add_glyph(packer, font, glyph);
        const GlyphCell& cell = packer.cells.at(glyph);
        if (cell.rect.z > 0.0f) {
            simd_float4 rect = cell.rect;
            rect.x += x;
            out.emplace_back(LabelGlyph{.rect = rect, .uv = cell.uv});
        }
        int advance = 0;
        int bearing = 0;
        stbtt_GetGlyphHMetrics(&font, glyph, &advance, &bearing);
        x += static_cast<float>(advance) * to_em + kTrackingEm;
    }
    return std::max(x - kTrackingEm, 0.0f);
}

} // namespace

LabelAtlas build_label_atlas(const std::span<const std::string> names)
{
    LabelAtlas atlas{};
    stbtt_fontinfo font{};
    if (stbtt_InitFont(&font, assets::font(assets::Font::Label).data(), 0) == 0)
        return atlas; // cannot happen: the font is built in
    int cap_x0 = 0;
    int cap_y0 = 0;
    int cap_x1 = 0;
    int cap_y1 = 0;
    stbtt_GetCodepointBox(&font, 'H', &cap_x0, &cap_y0, &cap_x1, &cap_y1);
    const float cap_height = static_cast<float>(cap_y1) * stbtt_ScaleForMappingEmToPixels(&font, 1.0f);

    Packer packer{.image = {.width = kAtlasWidth, .height = 0, .pixels = {}}, .x = 0, .y = 0, .row_height = 0, .cells = {}};
    atlas.texts.reserve(names.size());
    for (const std::string& name : names) {
        LabelText text{.glyphs = {}, .size = simd_make_float2(0.0f, 0.0f)};
        text.glyphs.reserve(name.size());
        const float line_count = static_cast<float>(std::count(name.begin(), name.end(), '\n') + 1);
        text.size.y = cap_height + (line_count - 1.0f) * kLineEm;
        float baseline = cap_height - text.size.y * 0.5f;
        for (size_t begin = 0; begin <= name.size();) {
            const size_t end = std::min(name.find('\n', begin), name.size());
            const size_t first_glyph = text.glyphs.size();
            const float width = add_line(packer, font, std::string_view(name).substr(begin, end - begin), text.glyphs);
            for (size_t i = first_glyph; i < text.glyphs.size(); ++i) {
                text.glyphs[i].rect.x -= width * 0.5f;
                text.glyphs[i].rect.y += baseline;
            }
            text.size.x = std::max(text.size.x, width);
            baseline += kLineEm;
            begin = end + 1;
        }
        atlas.texts.emplace_back(std::move(text));
    }

    const simd_float4 to_uv = 1.0f / simd_make_float4(static_cast<float>(kAtlasWidth), static_cast<float>(std::max(packer.image.height, 1u)),
                                                      static_cast<float>(kAtlasWidth), static_cast<float>(std::max(packer.image.height, 1u)));
    for (LabelText& text : atlas.texts)
        for (LabelGlyph& glyph : text.glyphs)
            glyph.uv *= to_uv;
    atlas.image = std::move(packer.image);
    return atlas;
}

std::vector<render::GlyphQuad> place_label(const LabelText& text, const simd_float2 centre_px, const float em_px,
                                           const simd_float4 color)
{
    std::vector<render::GlyphQuad> quads;
    quads.reserve(text.glyphs.size());
    for (const LabelGlyph& glyph : text.glyphs)
        quads.emplace_back(render::GlyphQuad{
            .rect = simd_make_float4(centre_px + glyph.rect.xy * em_px, glyph.rect.zw * em_px),
            .uv = glyph.uv,
            .color = color,
        });
    return quads;
}

} // namespace ui

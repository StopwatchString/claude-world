#include "ui/label_atlas.h"

#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>

namespace ui {

namespace {

constexpr uint32_t kEmTexels = 64;   ///< atlas resolution
constexpr uint32_t kSupersample = 3; ///< glyphs are drawn this much larger, then reduced
constexpr uint32_t kAtlasWidth = 1024;
constexpr double kTrackingEm = 0.14; ///< extra space between letters
constexpr double kLineEm = 1.05;     ///< between baselines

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
    std::map<CGGlyph, GlyphCell> cells;
};

/// @brief Draws a glyph, converts it to a distance field and packs it.
void add_glyph(Packer& packer, CTFontRef font, const CGGlyph glyph)
{
    constexpr double kEm = kEmTexels;
    constexpr uint32_t kPad = static_cast<uint32_t>(render::kLabelSpreadTexels) + 1;
    // `font` is kEmTexels * kSupersample pixels per em.
    const CGRect box = CTFontGetBoundingRectsForGlyphs(font, kCTFontOrientationHorizontal, &glyph, nullptr, 1);
    if (box.size.width <= 0.0 || box.size.height <= 0.0) {
        packer.cells.emplace(glyph, GlyphCell{});
        return;
    }
    const int32_t left = static_cast<int32_t>(std::floor(box.origin.x / kSupersample)) - static_cast<int32_t>(kPad);
    const int32_t bottom = static_cast<int32_t>(std::floor(box.origin.y / kSupersample)) - static_cast<int32_t>(kPad);
    const uint32_t width = static_cast<uint32_t>(
        static_cast<int32_t>(std::ceil(CGRectGetMaxX(box) / kSupersample)) + static_cast<int32_t>(kPad) - left);
    const uint32_t height = static_cast<uint32_t>(
        static_cast<int32_t>(std::ceil(CGRectGetMaxY(box) / kSupersample)) + static_cast<int32_t>(kPad) - bottom);

    const size_t big_w = static_cast<size_t>(width) * kSupersample;
    const size_t big_h = static_cast<size_t>(height) * kSupersample;
    std::vector<uint8_t> mask(big_w * big_h, 0);
    CGContextRef ctx = CGBitmapContextCreate(mask.data(), big_w, big_h, 8, big_w, nullptr, kCGImageAlphaOnly);
    const CGPoint origin = CGPointMake(-left * static_cast<double>(kSupersample),
                                       -bottom * static_cast<double>(kSupersample));
    CTFontDrawGlyphs(font, &glyph, &origin, 1, ctx);
    CGContextRelease(ctx);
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
        .rect = simd_make_float4(static_cast<float>(left / kEm),
                                 static_cast<float>(-(bottom + static_cast<double>(height)) / kEm),
                                 static_cast<float>(width / kEm), static_cast<float>(height / kEm)),
    });
    packer.x += width;
}

/// @brief Lays out one line; glyphs end up relative to its start on the baseline.
/// @return The line's width in ems.
float add_line(Packer& packer, CTFontRef font, CFDictionaryRef attributes, const std::string& utf8,
               std::vector<LabelGlyph>& out)
{
    constexpr double kFontPixels = kEmTexels * kSupersample;
    CFStringRef source = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(utf8.data()),
                                                 static_cast<CFIndex>(utf8.size()), kCFStringEncodingUTF8, false);
    if (source == nullptr)
        return 0.0f;
    CFMutableStringRef upper = CFStringCreateMutableCopy(nullptr, 0, source);
    CFStringUppercase(upper, nullptr);
    CFAttributedStringRef attributed = CFAttributedStringCreate(nullptr, upper, attributes);
    CTLineRef line = CTLineCreateWithAttributedString(attributed);
    const double width = CTLineGetTypographicBounds(line, nullptr, nullptr, nullptr) / kFontPixels - kTrackingEm;
    CFArrayRef runs = CTLineGetGlyphRuns(line);
    for (CFIndex r = 0; r < CFArrayGetCount(runs); ++r) {
        CTRunRef run = static_cast<CTRunRef>(CFArrayGetValueAtIndex(runs, r));
        const size_t count = static_cast<size_t>(CTRunGetGlyphCount(run));
        std::vector<CGGlyph> glyphs(count);
        std::vector<CGPoint> positions(count);
        CTRunGetGlyphs(run, CFRangeMake(0, 0), glyphs.data());
        CTRunGetPositions(run, CFRangeMake(0, 0), positions.data());
        for (size_t i = 0; i < count; ++i) {
            if (!packer.cells.contains(glyphs[i]))
                add_glyph(packer, font, glyphs[i]);
            const GlyphCell& cell = packer.cells.at(glyphs[i]);
            if (cell.rect.z <= 0.0f)
                continue;
            simd_float4 rect = cell.rect;
            rect.x += static_cast<float>(positions[i].x / kFontPixels);
            rect.y -= static_cast<float>(positions[i].y / kFontPixels);
            out.emplace_back(LabelGlyph{.rect = rect, .uv = cell.uv});
        }
    }
    CFRelease(line);
    CFRelease(attributed);
    CFRelease(upper);
    CFRelease(source);
    return static_cast<float>(width);
}

} // namespace

LabelAtlas build_label_atlas(const std::span<const std::string> names)
{
    const double font_pixels = kEmTexels * kSupersample;
    CTFontRef font = CTFontCreateWithName(CFSTR("AvenirNext-Bold"), font_pixels, nullptr);
    const double tracking = kTrackingEm * font_pixels;
    CFNumberRef kern = CFNumberCreate(nullptr, kCFNumberDoubleType, &tracking);
    const void* keys[] = {kCTFontAttributeName, kCTKernAttributeName};
    const void* values[] = {font, kern};
    CFDictionaryRef attributes =
        CFDictionaryCreate(nullptr, keys, values, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    const float cap_height = static_cast<float>(CTFontGetCapHeight(font) / font_pixels);

    Packer packer{.image = {.width = kAtlasWidth, .height = 0, .pixels = {}}, .x = 0, .y = 0, .row_height = 0, .cells = {}};
    LabelAtlas atlas{};
    atlas.texts.reserve(names.size());
    for (const std::string& name : names) {
        LabelText text{.glyphs = {}, .size = simd_make_float2(0.0f, 0.0f)};
        text.glyphs.reserve(name.size());
        const float line_count = static_cast<float>(std::count(name.begin(), name.end(), '\n') + 1);
        text.size.y = cap_height + (line_count - 1.0f) * static_cast<float>(kLineEm);
        float baseline = cap_height - text.size.y * 0.5f;
        for (size_t begin = 0; begin <= name.size();) {
            const size_t end = std::min(name.find('\n', begin), name.size());
            const size_t first_glyph = text.glyphs.size();
            const float width = add_line(packer, font, attributes, name.substr(begin, end - begin), text.glyphs);
            for (size_t i = first_glyph; i < text.glyphs.size(); ++i) {
                text.glyphs[i].rect.x -= width * 0.5f;
                text.glyphs[i].rect.y += baseline;
            }
            text.size.x = std::max(text.size.x, width);
            baseline += static_cast<float>(kLineEm);
            begin = end + 1;
        }
        atlas.texts.emplace_back(std::move(text));
    }
    CFRelease(attributes);
    CFRelease(kern);
    CFRelease(font);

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

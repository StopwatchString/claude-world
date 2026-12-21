#include "ui/glyph_atlas.h"

#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>

namespace ui {

namespace {

constexpr double kFontPoints = 11.5;
constexpr uint32_t kPaddingPoints = 3;
constexpr uint32_t kColumns = 16;

/// @brief Decodes the UTF-8 sequence at `text[i]` and advances `i`. Invalid
///        bytes decode to U+FFFD.
char32_t next_codepoint(const std::string_view text, size_t& i)
{
    const uint8_t b0 = static_cast<uint8_t>(text[i]);
    uint32_t length = 1;
    char32_t cp = b0;
    if (b0 >= 0xF0) {
        length = 4;
        cp = b0 & 0x07u;
    } else if (b0 >= 0xE0) {
        length = 3;
        cp = b0 & 0x0Fu;
    } else if (b0 >= 0xC0) {
        length = 2;
        cp = b0 & 0x1Fu;
    } else if (b0 >= 0x80) {
        ++i;
        return U'\uFFFD';
    }
    if (i + length > text.size()) {
        i = text.size();
        return U'\uFFFD';
    }
    for (uint32_t k = 1; k < length; ++k)
        cp = (cp << 6) | (static_cast<uint8_t>(text[i + k]) & 0x3Fu);
    i += length;
    return cp;
}

/// @brief Encodes one codepoint as UTF-8.
std::string to_utf8(const char32_t cp)
{
    std::string out;
    out.reserve(4);
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    return out;
}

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

    const double size = kFontPoints * scale;
    CTFontRef font = CTFontCreateWithName(CFSTR("Menlo-Bold"), size, nullptr);
    const double ascent = CTFontGetAscent(font);
    const double descent = CTFontGetDescent(font);
    UniChar m = 'M';
    CGGlyph glyph = 0;
    CTFontGetGlyphsForCharacters(font, &m, &glyph, 1);
    CGSize advance{};
    CTFontGetAdvancesForGlyphs(font, kCTFontOrientationHorizontal, &glyph, &advance, 1);

    atlas.scale = scale;
    atlas.padding = static_cast<uint32_t>(std::ceil(kPaddingPoints * scale));
    atlas.advance = static_cast<float>(advance.width);
    atlas.line_height = static_cast<float>(std::ceil(ascent + descent));
    atlas.columns = kColumns;
    atlas.cell_width = static_cast<uint32_t>(std::ceil(advance.width)) + 2 * atlas.padding;
    atlas.cell_height = static_cast<uint32_t>(atlas.line_height) + 2 * atlas.padding;
    const uint32_t rows = (static_cast<uint32_t>(atlas.codepoints.size()) + kColumns - 1) / kColumns;
    atlas.image.width = atlas.cell_width * kColumns;
    atlas.image.height = atlas.cell_height * rows;
    atlas.image.pixels.resize(static_cast<size_t>(atlas.image.width) * atlas.image.height);

    CGContextRef ctx = CGBitmapContextCreate(atlas.image.pixels.data(), atlas.image.width, atlas.image.height, 8,
                                             atlas.image.width, nullptr, kCGImageAlphaOnly);
    CGContextSetShouldSmoothFonts(ctx, false);
    const void* keys[] = {kCTFontAttributeName};
    const void* values[] = {font};
    CFDictionaryRef attrs =
        CFDictionaryCreate(nullptr, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    for (size_t i = 0; i < atlas.codepoints.size(); ++i) {
        const std::string utf8 = to_utf8(atlas.codepoints[i]);
        CFStringRef string = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(utf8.data()),
                                                     static_cast<CFIndex>(utf8.size()), kCFStringEncodingUTF8, false);
        CFAttributedStringRef attributed = CFAttributedStringCreate(nullptr, string, attrs);
        CTLineRef line = CTLineCreateWithAttributedString(attributed);
        const uint32_t col = static_cast<uint32_t>(i) % kColumns;
        const uint32_t row = static_cast<uint32_t>(i) / kColumns;
        // Bitmap memory is top row first; CoreGraphics' origin is bottom-left.
        const double top = static_cast<double>(row * atlas.cell_height + atlas.padding);
        CGContextSetTextPosition(ctx, col * atlas.cell_width + atlas.padding,
                                 static_cast<double>(atlas.image.height) - top - ascent);
        CTLineDraw(line, ctx);
        CFRelease(line);
        CFRelease(attributed);
        CFRelease(string);
    }
    CFRelease(attrs);
    CGContextRelease(ctx);
    CFRelease(font);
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

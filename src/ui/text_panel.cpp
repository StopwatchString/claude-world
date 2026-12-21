#include "ui/text_panel.h"

#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace ui {

namespace {

constexpr double kFontPoints = 12.0;
constexpr double kLineSpacing = 1.35;
constexpr double kPaddingPoints = 10.0;
constexpr double kCornerPoints = 8.0;

/// @brief Creates a CTLine for `text` in `font` and `color`.
CTLineRef make_line(const std::string& text, CTFontRef font, const simd_float3 color)
{
    CFStringRef string = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(text.data()),
                                                 static_cast<CFIndex>(text.size()), kCFStringEncodingUTF8, false);
    const CGFloat components[] = {color.x, color.y, color.z, 1.0};
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGColorRef cg_color = CGColorCreate(space, components);
    const void* keys[] = {kCTFontAttributeName, kCTForegroundColorAttributeName};
    const void* values[] = {font, cg_color};
    CFDictionaryRef attrs = CFDictionaryCreate(nullptr, keys, values, 2, &kCFTypeDictionaryKeyCallBacks,
                                               &kCFTypeDictionaryValueCallBacks);
    CFAttributedStringRef attributed = CFAttributedStringCreate(nullptr, string, attrs);
    CTLineRef line = CTLineCreateWithAttributedString(attributed);
    CFRelease(attributed);
    CFRelease(attrs);
    CGColorRelease(cg_color);
    CGColorSpaceRelease(space);
    CFRelease(string);
    return line;
}

} // namespace

render::RgbaImage render_panel(const std::vector<PanelLine>& lines, const float scale)
{
    const double size = kFontPoints * scale;
    CTFontRef regular = CTFontCreateWithName(CFSTR("Menlo-Regular"), size, nullptr);
    CTFontRef bold = CTFontCreateWithName(CFSTR("Menlo-Bold"), size, nullptr);

    std::vector<CTLineRef> ct_lines;
    ct_lines.reserve(lines.size());
    double max_width = 0.0;
    for (const PanelLine& line : lines) {
        CTLineRef ct = make_line(line.text.empty() ? " " : line.text, line.heading ? bold : regular, line.color);
        max_width = std::max(max_width, CTLineGetTypographicBounds(ct, nullptr, nullptr, nullptr));
        ct_lines.emplace_back(ct);
    }

    const double pad = kPaddingPoints * scale;
    const double line_h = size * kLineSpacing;
    const uint32_t width = static_cast<uint32_t>(std::ceil(max_width + 2.0 * pad));
    const uint32_t height = static_cast<uint32_t>(std::ceil(line_h * static_cast<double>(lines.size()) + 2.0 * pad));
    render::RgbaImage image{.width = width, .height = height, .pixels = {}};
    image.pixels.resize(static_cast<size_t>(width) * height * 4);

    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(image.pixels.data(), width, height, 8, static_cast<size_t>(width) * 4,
                                             space,
                                             static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedLast) |
                                                 kCGBitmapByteOrder32Big);
    // Panel background.
    CGContextSetRGBFillColor(ctx, 0.02, 0.03, 0.06, 0.68);
    CGPathRef panel = CGPathCreateWithRoundedRect(CGRectMake(0, 0, width, height), kCornerPoints * scale,
                                                  kCornerPoints * scale, nullptr);
    CGContextAddPath(ctx, panel);
    CGContextFillPath(ctx);
    CGPathRelease(panel);

    // Text, top line first (CoreGraphics' origin is bottom-left).
    CGContextSetShouldSmoothFonts(ctx, false);
    for (size_t i = 0; i < ct_lines.size(); ++i) {
        const double baseline = static_cast<double>(height) - pad - line_h * static_cast<double>(i + 1) + size * 0.3;
        CGContextSetTextPosition(ctx, pad, baseline);
        CTLineDraw(ct_lines[i], ctx);
        CFRelease(ct_lines[i]);
    }

    CGContextRelease(ctx);
    CGColorSpaceRelease(space);
    CFRelease(regular);
    CFRelease(bold);
    return image;
}

} // namespace ui

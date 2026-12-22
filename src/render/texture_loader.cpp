#include "render/texture_loader.h"

#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>

#include <cassert>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <iostream>
#include <vector>

namespace render {

namespace {

constexpr uint32_t kMaxTextureSize = 16384;
/// Slices are padded with at least this many of their neighbours' columns on
/// each side, enough for 8x anisotropic sampling several mip levels down.
constexpr uint32_t kMinGutter = 256;
/// Padded widths are a multiple of this, so the mip levels in use halve
/// exactly and neighbouring slices stay aligned.
constexpr uint32_t kWidthAlignment = 256;

/// @brief How a map is cut into overlapping west-to-east slices.
struct SliceLayout {
    uint32_t count;
    uint32_t core;   ///< columns a slice owns
    uint32_t gutter; ///< columns repeated from each neighbour
    uint32_t width;  ///< core + 2 * gutter
};

/// @brief A run of columns to copy from the map into a slice.
struct ColumnSpan {
    uint32_t source;
    uint32_t target;
    uint32_t count;
};

/// @brief The fewest slices that fit the GPU's texture size.
SliceLayout slice_layout(const uint32_t map_width)
{
    for (uint32_t count = 1;; ++count) {
        const uint32_t core = map_width / count;
        const uint32_t width = (core + 2 * kMinGutter + kWidthAlignment - 1) / kWidthAlignment * kWidthAlignment;
        if (map_width % count == 0 && (width - core) % 2 == 0 && width <= kMaxTextureSize)
            return SliceLayout{.count = count, .core = core, .gutter = (width - core) / 2, .width = width};
    }
}

/// @brief The columns of slice `index`, wrapping around the 180 meridian.
std::vector<ColumnSpan> slice_columns(const SliceLayout& layout, const uint32_t index)
{
    const uint32_t map_width = layout.core * layout.count;
    std::vector<ColumnSpan> spans;
    spans.reserve(4);
    uint32_t source = (index * layout.core + map_width - layout.gutter % map_width) % map_width;
    for (uint32_t done = 0; done < layout.width;) {
        const uint32_t count = std::min(layout.width - done, map_width - source);
        spans.emplace_back(ColumnSpan{.source = source, .target = done, .count = count});
        done += count;
        source = 0;
    }
    return spans;
}

} // namespace

NS::SharedPtr<MTL::Texture> load_texture(MTL::Device* device, MTL::CommandQueue* queue, const std::string& path)
{
    assert(device != nullptr && queue != nullptr);
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(
        nullptr, reinterpret_cast<const UInt8*>(path.c_str()), static_cast<CFIndex>(path.size()), false);
    CGImageSourceRef source = CGImageSourceCreateWithURL(url, nullptr);
    CFRelease(url);
    if (source == nullptr) {
        std::cerr << std::format("texture: cannot open {} (run scripts/fetch-assets.sh)\n", path);
        return {};
    }
    CGImageRef image = CGImageSourceCreateImageAtIndex(source, 0, nullptr);
    CFRelease(source);
    if (image == nullptr) {
        std::cerr << std::format("texture: cannot decode {}\n", path);
        return {};
    }

    const uint32_t width = static_cast<uint32_t>(CGImageGetWidth(image));
    const uint32_t height = static_cast<uint32_t>(CGImageGetHeight(image));
    if (width != 2 * height) {
        std::cerr << std::format("texture: {} is {}x{}, expected a 2:1 world map\n", path, width, height);
        CGImageRelease(image);
        return {};
    }
    const size_t row_bytes = static_cast<size_t>(width) * 4;
    std::vector<uint8_t> pixels(row_bytes * height);
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef context = CGBitmapContextCreate(pixels.data(), width, height, 8, row_bytes, space,
                                                 static_cast<CGBitmapInfo>(kCGImageAlphaNoneSkipLast) |
                                                     kCGBitmapByteOrder32Big);
    CGContextDrawImage(context, CGRectMake(0, 0, width, height), image);
    CGContextRelease(context);
    CGColorSpaceRelease(space);
    CGImageRelease(image);

    const SliceLayout layout = slice_layout(width);
    const uint32_t levels = static_cast<uint32_t>(std::floor(std::log2(std::max(layout.width, height)))) + 1;
    NS::SharedPtr<MTL::TextureDescriptor> desc = NS::TransferPtr(MTL::TextureDescriptor::alloc()->init());
    desc->setTextureType(MTL::TextureType2DArray);
    desc->setPixelFormat(MTL::PixelFormatRGBA8Unorm_sRGB);
    desc->setWidth(layout.width);
    desc->setHeight(height);
    desc->setArrayLength(layout.count);
    desc->setMipmapLevelCount(levels);
    desc->setUsage(MTL::TextureUsageShaderRead);
    desc->setStorageMode(MTL::StorageModeShared);
    NS::SharedPtr<MTL::Texture> texture = NS::TransferPtr(device->newTexture(desc.get()));
    if (!texture) {
        std::cerr << std::format("texture: cannot allocate {}x{} x{} for {}\n", layout.width, height, layout.count, path);
        return {};
    }
    for (uint32_t i = 0; i < layout.count; ++i)
        for (const ColumnSpan& span : slice_columns(layout, i))
            texture->replaceRegion(MTL::Region::Make2D(span.target, 0, span.count, height), 0, i,
                                   pixels.data() + static_cast<size_t>(span.source) * 4, row_bytes, 0);

    MTL::CommandBuffer* cmd = queue->commandBuffer();
    MTL::BlitCommandEncoder* blit = cmd->blitCommandEncoder();
    blit->generateMipmaps(texture.get());
    blit->endEncoding();
    cmd->commit();
    cmd->waitUntilCompleted();
    return texture;
}

NS::SharedPtr<MTL::Texture> load_height_texture(MTL::Device* device, MTL::CommandQueue* queue,
                                                const geo::ElevationMap& map)
{
    const uint32_t width = map.width();
    const uint32_t height = map.height();
    const SliceLayout layout = slice_layout(width);
    const uint32_t levels = static_cast<uint32_t>(std::floor(std::log2(std::max(layout.width, height)))) + 1;
    NS::SharedPtr<MTL::TextureDescriptor> desc = NS::TransferPtr(MTL::TextureDescriptor::alloc()->init());
    desc->setTextureType(MTL::TextureType2DArray);
    desc->setPixelFormat(MTL::PixelFormatR16Snorm);
    desc->setWidth(layout.width);
    desc->setHeight(height);
    desc->setArrayLength(layout.count);
    desc->setMipmapLevelCount(levels);
    desc->setUsage(MTL::TextureUsageShaderRead | MTL::TextureUsageRenderTarget);
    desc->setStorageMode(MTL::StorageModePrivate);
    NS::SharedPtr<MTL::Texture> texture = NS::TransferPtr(device->newTexture(desc.get()));
    if (!texture) {
        std::cerr << std::format("texture: cannot allocate {}x{} x{} height texture\n", layout.width, height, layout.count);
        return {};
    }
    // Snorm 16 stores value / 32767, so the samples go up unchanged.
    const size_t bytes = map.samples().size() * sizeof(int16_t);
    NS::SharedPtr<MTL::Buffer> staging =
        NS::TransferPtr(device->newBuffer(map.samples().data(), bytes, MTL::ResourceStorageModeShared));
    MTL::CommandBuffer* cmd = queue->commandBuffer();
    MTL::BlitCommandEncoder* blit = cmd->blitCommandEncoder();
    for (uint32_t i = 0; i < layout.count; ++i)
        for (const ColumnSpan& span : slice_columns(layout, i))
            blit->copyFromBuffer(staging.get(), static_cast<NS::UInteger>(span.source) * sizeof(int16_t),
                                 static_cast<NS::UInteger>(width) * sizeof(int16_t), 0,
                                 MTL::Size(span.count, height, 1), texture.get(), i, 0,
                                 MTL::Origin(span.target, 0, 0));
    blit->generateMipmaps(texture.get());
    blit->endEncoding();
    cmd->commit();
    cmd->waitUntilCompleted();
    return texture;
}

} // namespace render

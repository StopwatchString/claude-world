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

    uint32_t slices = 1;
    while (width / slices > kMaxTextureSize || width % slices != 0)
        ++slices;
    const uint32_t slice_width = width / slices;
    const uint32_t levels = static_cast<uint32_t>(std::floor(std::log2(std::max(slice_width, height)))) + 1;
    NS::SharedPtr<MTL::TextureDescriptor> desc = NS::TransferPtr(MTL::TextureDescriptor::alloc()->init());
    desc->setTextureType(MTL::TextureType2DArray);
    desc->setPixelFormat(MTL::PixelFormatRGBA8Unorm_sRGB);
    desc->setWidth(slice_width);
    desc->setHeight(height);
    desc->setArrayLength(slices);
    desc->setMipmapLevelCount(levels);
    desc->setUsage(MTL::TextureUsageShaderRead);
    desc->setStorageMode(MTL::StorageModeShared);
    NS::SharedPtr<MTL::Texture> texture = NS::TransferPtr(device->newTexture(desc.get()));
    if (!texture) {
        std::cerr << std::format("texture: cannot allocate {}x{} x{} for {}\n", slice_width, height, slices, path);
        return {};
    }
    for (uint32_t i = 0; i < slices; ++i) {
        const uint8_t* origin = pixels.data() + static_cast<size_t>(i) * slice_width * 4;
        texture->replaceRegion(MTL::Region::Make2D(0, 0, slice_width, height), 0, i, origin, row_bytes, 0);
    }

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
    uint32_t slices = 1;
    while (width / slices > kMaxTextureSize || width % slices != 0)
        ++slices;
    const uint32_t slice_width = width / slices;
    const uint32_t levels = static_cast<uint32_t>(std::floor(std::log2(std::max(slice_width, height)))) + 1;
    NS::SharedPtr<MTL::TextureDescriptor> desc = NS::TransferPtr(MTL::TextureDescriptor::alloc()->init());
    desc->setTextureType(MTL::TextureType2DArray);
    desc->setPixelFormat(MTL::PixelFormatR16Snorm);
    desc->setWidth(slice_width);
    desc->setHeight(height);
    desc->setArrayLength(slices);
    desc->setMipmapLevelCount(levels);
    desc->setUsage(MTL::TextureUsageShaderRead | MTL::TextureUsageRenderTarget);
    desc->setStorageMode(MTL::StorageModePrivate);
    NS::SharedPtr<MTL::Texture> texture = NS::TransferPtr(device->newTexture(desc.get()));
    if (!texture) {
        std::cerr << std::format("texture: cannot allocate {}x{} x{} height texture\n", slice_width, height, slices);
        return {};
    }
    // Snorm 16 stores value / 32767, so the samples go up unchanged.
    const size_t bytes = map.samples().size() * sizeof(int16_t);
    NS::SharedPtr<MTL::Buffer> staging =
        NS::TransferPtr(device->newBuffer(map.samples().data(), bytes, MTL::ResourceStorageModeShared));
    MTL::CommandBuffer* cmd = queue->commandBuffer();
    MTL::BlitCommandEncoder* blit = cmd->blitCommandEncoder();
    for (uint32_t i = 0; i < slices; ++i) {
        blit->copyFromBuffer(staging.get(), static_cast<NS::UInteger>(i) * slice_width * sizeof(int16_t),
                             static_cast<NS::UInteger>(width) * sizeof(int16_t), 0,
                             MTL::Size(slice_width, height, 1), texture.get(), i, 0, MTL::Origin(0, 0, 0));
    }
    blit->generateMipmaps(texture.get());
    blit->endEncoding();
    cmd->commit();
    cmd->waitUntilCompleted();
    return texture;
}

} // namespace render

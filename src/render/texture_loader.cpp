#include "render/texture_loader.h"

#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>

#include <cassert>
#include <cmath>
#include <cstdint>
#include <format>
#include <iostream>
#include <vector>

namespace render {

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

    const uint32_t levels = static_cast<uint32_t>(std::floor(std::log2(std::max(width, height)))) + 1;
    MTL::TextureDescriptor* desc =
        MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatRGBA8Unorm_sRGB, width, height, true);
    desc->setMipmapLevelCount(levels);
    desc->setUsage(MTL::TextureUsageShaderRead);
    desc->setStorageMode(MTL::StorageModeShared);
    NS::SharedPtr<MTL::Texture> texture = NS::TransferPtr(device->newTexture(desc));
    if (!texture)
        return {};
    texture->replaceRegion(MTL::Region::Make2D(0, 0, width, height), 0, pixels.data(), row_bytes);

    MTL::CommandBuffer* cmd = queue->commandBuffer();
    MTL::BlitCommandEncoder* blit = cmd->blitCommandEncoder();
    blit->generateMipmaps(texture.get());
    blit->endEncoding();
    cmd->commit();
    cmd->waitUntilCompleted();
    return texture;
}

} // namespace render

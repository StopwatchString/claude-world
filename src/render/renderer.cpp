#include "render/renderer.h"

#include "render/math.h"
#include "render/shaders.h"
#include "render/sphere_mesh.h"

#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>

#include <format>
#include <iostream>
#include <string>
#include <vector>

namespace render {

namespace {

constexpr MTL::PixelFormat kColorFormat = MTL::PixelFormatBGRA8Unorm_sRGB;
constexpr MTL::PixelFormat kDepthFormat = MTL::PixelFormatDepth32Float;
constexpr uint32_t kLatSteps = 72;  // 2.5 degrees: graticule lines land on vertices
constexpr uint32_t kLonSteps = 144;

/// @brief Writes tightly packed BGRA8 sRGB pixels to a PNG via ImageIO.
bool write_png(const std::string& path, const std::vector<uint8_t>& bgra, const uint32_t width,
               const uint32_t height)
{
    const size_t row_bytes = static_cast<size_t>(width) * 4;
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGDataProviderRef provider = CGDataProviderCreateWithData(nullptr, bgra.data(), bgra.size(), nullptr);
    CGImageRef image = CGImageCreate(width, height, 8, 32, row_bytes, space,
                                     kCGBitmapByteOrder32Little | static_cast<CGBitmapInfo>(kCGImageAlphaNoneSkipFirst),
                                     provider, nullptr, false, kCGRenderingIntentDefault);
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(
        nullptr, reinterpret_cast<const UInt8*>(path.c_str()), static_cast<CFIndex>(path.size()), false);
    CGImageDestinationRef dest = CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, nullptr);
    bool ok = false;
    if (dest != nullptr && image != nullptr) {
        CGImageDestinationAddImage(dest, image, nullptr);
        ok = CGImageDestinationFinalize(dest);
    }
    if (dest != nullptr)
        CFRelease(dest);
    CFRelease(url);
    if (image != nullptr)
        CGImageRelease(image);
    CGDataProviderRelease(provider);
    CGColorSpaceRelease(space);
    return ok;
}

/// @brief Prints a Metal error with context.
void report(const std::string_view what, const NS::Error* error)
{
    const char* detail = error != nullptr ? error->localizedDescription()->utf8String() : "unknown error";
    std::cerr << std::format("renderer: {}: {}\n", what, detail);
}

/// @brief Builds a render pipeline from two functions in `library`.
NS::SharedPtr<MTL::RenderPipelineState> make_pipeline(MTL::Device* device, MTL::Library* library,
                                                      const char* vs, const char* fs, const bool depth)
{
    NS::SharedPtr<MTL::Function> vfn =
        NS::TransferPtr(library->newFunction(NS::String::string(vs, NS::UTF8StringEncoding)));
    NS::SharedPtr<MTL::Function> ffn =
        NS::TransferPtr(library->newFunction(NS::String::string(fs, NS::UTF8StringEncoding)));
    if (!vfn || !ffn) {
        std::cerr << std::format("renderer: missing shader function {} / {}\n", vs, fs);
        return {};
    }

    NS::SharedPtr<MTL::RenderPipelineDescriptor> desc =
        NS::TransferPtr(MTL::RenderPipelineDescriptor::alloc()->init());
    desc->setVertexFunction(vfn.get());
    desc->setFragmentFunction(ffn.get());
    desc->colorAttachments()->object(0)->setPixelFormat(kColorFormat);
    desc->setDepthAttachmentPixelFormat(depth ? kDepthFormat : MTL::PixelFormatInvalid);

    NS::Error* error = nullptr;
    NS::SharedPtr<MTL::RenderPipelineState> pipeline =
        NS::TransferPtr(device->newRenderPipelineState(desc.get(), &error));
    if (!pipeline)
        report(std::format("pipeline {}/{}", vs, fs), error);
    return pipeline;
}

/// @brief Builds a depth-stencil state.
NS::SharedPtr<MTL::DepthStencilState> make_depth_state(MTL::Device* device, const MTL::CompareFunction compare,
                                                       const bool write)
{
    NS::SharedPtr<MTL::DepthStencilDescriptor> desc =
        NS::TransferPtr(MTL::DepthStencilDescriptor::alloc()->init());
    desc->setDepthCompareFunction(compare);
    desc->setDepthWriteEnabled(write);
    return NS::TransferPtr(device->newDepthStencilState(desc.get()));
}

} // namespace

Renderer::Renderer() = default;
Renderer::~Renderer() = default;
Renderer::Renderer(Renderer&& other) noexcept = default;

Renderer& Renderer::operator=(Renderer&& other) noexcept
{
    if (this != &other) {
        m_device = std::move(other.m_device);
        m_queue = std::move(other.m_queue);
        m_layer = std::move(other.m_layer);
        m_sky_pipeline = std::move(other.m_sky_pipeline);
        m_sphere_pipeline = std::move(other.m_sphere_pipeline);
        m_sky_depth = std::move(other.m_sky_depth);
        m_sphere_depth = std::move(other.m_sphere_depth);
        m_vertices = std::move(other.m_vertices);
        m_indices = std::move(other.m_indices);
        m_depth = std::move(other.m_depth);
        m_index_count = other.m_index_count;
    }
    return *this;
}

std::optional<Renderer> Renderer::create()
{
    Renderer r;
    r.m_device = NS::TransferPtr(MTL::CreateSystemDefaultDevice());
    if (!r.m_device) {
        std::cerr << "renderer: no Metal device\n";
        return std::nullopt;
    }
    r.m_queue = NS::TransferPtr(r.m_device->newCommandQueue());

    r.m_layer = NS::RetainPtr(CA::MetalLayer::layer());
    r.m_layer->setDevice(r.m_device.get());
    r.m_layer->setPixelFormat(kColorFormat);
    r.m_layer->setFramebufferOnly(true);

    const std::string source(shader_source());
    NS::Error* error = nullptr;
    NS::SharedPtr<MTL::Library> library = NS::TransferPtr(r.m_device->newLibrary(
        NS::String::string(source.c_str(), NS::UTF8StringEncoding), nullptr, &error));
    if (!library) {
        report("shader compile", error);
        return std::nullopt;
    }

    r.m_sky_pipeline = make_pipeline(r.m_device.get(), library.get(), "sky_vs", "sky_fs", true);
    r.m_sphere_pipeline = make_pipeline(r.m_device.get(), library.get(), "sphere_vs", "sphere_fs", true);
    if (!r.m_sky_pipeline || !r.m_sphere_pipeline)
        return std::nullopt;
    r.m_sky_depth = make_depth_state(r.m_device.get(), MTL::CompareFunctionAlways, false);
    r.m_sphere_depth = make_depth_state(r.m_device.get(), MTL::CompareFunctionLess, true);

    const Mesh mesh = build_lat_lon_sphere(kLatSteps, kLonSteps);
    r.m_vertices = NS::TransferPtr(r.m_device->newBuffer(
        mesh.vertices.data(), mesh.vertices.size() * sizeof(Vertex), MTL::ResourceStorageModeShared));
    r.m_indices = NS::TransferPtr(r.m_device->newBuffer(
        mesh.indices.data(), mesh.indices.size() * sizeof(uint32_t), MTL::ResourceStorageModeShared));
    r.m_index_count = static_cast<uint32_t>(mesh.indices.size());
    return r;
}

CA::MetalLayer* Renderer::layer() const
{
    return m_layer.get();
}

void Renderer::ensure_depth(const uint32_t width, const uint32_t height)
{
    if (m_depth && m_depth->width() == width && m_depth->height() == height)
        return;
    MTL::TextureDescriptor* desc =
        MTL::TextureDescriptor::texture2DDescriptor(kDepthFormat, width, height, false);
    desc->setUsage(MTL::TextureUsageRenderTarget);
    desc->setStorageMode(MTL::StorageModePrivate);
    m_depth = NS::TransferPtr(m_device->newTexture(desc));
}

void Renderer::draw_frame(const FrameParams& params, const uint32_t width, const uint32_t height)
{
    if (width == 0 || height == 0)
        return;
    m_layer->setDrawableSize(CGSizeMake(width, height));
    CA::MetalDrawable* drawable = m_layer->nextDrawable();
    if (drawable == nullptr)
        return;

    MTL::CommandBuffer* cmd = m_queue->commandBuffer();
    encode_scene(cmd, drawable->texture(), params, width, height);
    cmd->presentDrawable(drawable);
    cmd->commit();
}

bool Renderer::capture_png(const FrameParams& params, const uint32_t width, const uint32_t height,
                           const std::string& path)
{
    MTL::TextureDescriptor* desc = MTL::TextureDescriptor::texture2DDescriptor(kColorFormat, width, height, false);
    desc->setUsage(MTL::TextureUsageRenderTarget);
    desc->setStorageMode(MTL::StorageModeShared);
    NS::SharedPtr<MTL::Texture> target = NS::TransferPtr(m_device->newTexture(desc));
    if (!target)
        return false;

    MTL::CommandBuffer* cmd = m_queue->commandBuffer();
    encode_scene(cmd, target.get(), params, width, height);
    cmd->commit();
    cmd->waitUntilCompleted();

    const size_t row_bytes = static_cast<size_t>(width) * 4;
    std::vector<uint8_t> pixels(row_bytes * height);
    target->getBytes(pixels.data(), row_bytes, MTL::Region::Make2D(0, 0, width, height), 0);
    return write_png(path, pixels, width, height);
}

void Renderer::encode_scene(MTL::CommandBuffer* cmd, MTL::Texture* color_target, const FrameParams& params,
                            const uint32_t width, const uint32_t height)
{
    ensure_depth(width, height);

    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    const simd_float4x4 proj = math::perspective(params.fov_y_radians, aspect, 0.05f, 100.0f);
    const simd_float4x4 view =
        math::look_at(params.camera_pos, simd_make_float3(0.0f, 0.0f, 0.0f), simd_make_float3(0.0f, 0.0f, 1.0f));
    const simd_float4x4 view_proj = simd_mul(proj, view);
    const FrameUniforms uniforms{
        .view_proj = view_proj,
        .inv_view_proj = simd_inverse(view_proj),
        .model = simd_matrix4x4(params.sphere_orientation),
        .sun_dir = simd_make_float4(simd_normalize(params.sun_dir), 0.0f),
        .camera_pos = simd_make_float4(params.camera_pos, 1.0f),
    };

    MTL::RenderPassDescriptor* pass = MTL::RenderPassDescriptor::renderPassDescriptor();
    MTL::RenderPassColorAttachmentDescriptor* color = pass->colorAttachments()->object(0);
    color->setTexture(color_target);
    color->setLoadAction(MTL::LoadActionDontCare); // the sky covers every pixel
    color->setStoreAction(MTL::StoreActionStore);
    MTL::RenderPassDepthAttachmentDescriptor* depth = pass->depthAttachment();
    depth->setTexture(m_depth.get());
    depth->setLoadAction(MTL::LoadActionClear);
    depth->setClearDepth(1.0);
    depth->setStoreAction(MTL::StoreActionDontCare);

    MTL::RenderCommandEncoder* enc = cmd->renderCommandEncoder(pass);

    enc->setRenderPipelineState(m_sky_pipeline.get());
    enc->setDepthStencilState(m_sky_depth.get());
    enc->setFragmentBytes(&uniforms, sizeof(uniforms), 1);
    enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));

    enc->setRenderPipelineState(m_sphere_pipeline.get());
    enc->setDepthStencilState(m_sphere_depth.get());
    enc->setFrontFacingWinding(MTL::WindingCounterClockwise);
    enc->setCullMode(MTL::CullModeBack);
    enc->setVertexBuffer(m_vertices.get(), 0, 0);
    enc->setVertexBytes(&uniforms, sizeof(uniforms), 1);
    enc->setFragmentBytes(&uniforms, sizeof(uniforms), 1);
    enc->drawIndexedPrimitives(MTL::PrimitiveTypeTriangle, m_index_count, MTL::IndexTypeUInt32,
                               m_indices.get(), 0);

    enc->endEncoding();
}

} // namespace render

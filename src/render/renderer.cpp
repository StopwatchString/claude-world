#include "render/renderer.h"

#include "render/shaders.h"
#include "render/texture_loader.h"
#include "geo/geo.h"

#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <iostream>
#include <string>
#include <vector>

namespace render {

namespace {

constexpr MTL::PixelFormat kColorFormat = MTL::PixelFormatBGRA8Unorm_sRGB;
constexpr double kEarthRadiusKm = 6371.0;
constexpr float kMoonRadiusKm = 1737.4f;
constexpr float kSunAngularRadius = 0.004654f; ///< rad (695,700 km at 1 AU)
constexpr float kNightLightGain = 0.45f;
constexpr uint32_t kTransmittanceW = 256;
constexpr uint32_t kTransmittanceH = 64;
constexpr uint32_t kMultiscatterSize = 32;
constexpr float kOverlayMarginPoints = 12.0f;
constexpr float kBorderHalfWidthPoints = 1.0f; ///< each country's side of a border line
constexpr float kBorderGlowPoints = 9.0f;      ///< reach of the color fading inland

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

/// @brief Looks up a function in `library`.
NS::SharedPtr<MTL::Function> function(MTL::Library* library, const char* name)
{
    NS::SharedPtr<MTL::Function> fn =
        NS::TransferPtr(library->newFunction(NS::String::string(name, NS::UTF8StringEncoding)));
    if (!fn)
        std::cerr << std::format("renderer: missing shader function {}\n", name);
    return fn;
}

/// @brief Builds a render pipeline; `blend` enables premultiplied alpha.
NS::SharedPtr<MTL::RenderPipelineState> make_pipeline(MTL::Device* device, MTL::Library* library, const char* vs,
                                                      const char* fs, const bool blend)
{
    NS::SharedPtr<MTL::Function> vfn = function(library, vs);
    NS::SharedPtr<MTL::Function> ffn = function(library, fs);
    if (!vfn || !ffn)
        return {};
    NS::SharedPtr<MTL::RenderPipelineDescriptor> desc =
        NS::TransferPtr(MTL::RenderPipelineDescriptor::alloc()->init());
    desc->setVertexFunction(vfn.get());
    desc->setFragmentFunction(ffn.get());
    MTL::RenderPipelineColorAttachmentDescriptor* color = desc->colorAttachments()->object(0);
    color->setPixelFormat(kColorFormat);
    if (blend) {
        color->setBlendingEnabled(true);
        color->setSourceRGBBlendFactor(MTL::BlendFactorOne);
        color->setSourceAlphaBlendFactor(MTL::BlendFactorOne);
        color->setDestinationRGBBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
        color->setDestinationAlphaBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
    }
    NS::Error* error = nullptr;
    NS::SharedPtr<MTL::RenderPipelineState> pipeline =
        NS::TransferPtr(device->newRenderPipelineState(desc.get(), &error));
    if (!pipeline)
        report(std::format("pipeline {}/{}", vs, fs), error);
    return pipeline;
}

/// @brief Creates a GPU-private float texture usable by compute writes.
NS::SharedPtr<MTL::Texture> make_lut(MTL::Device* device, const uint32_t width, const uint32_t height)
{
    MTL::TextureDescriptor* desc =
        MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatRGBA16Float, width, height, false);
    desc->setUsage(MTL::TextureUsageShaderRead | MTL::TextureUsageShaderWrite);
    desc->setStorageMode(MTL::StorageModePrivate);
    return NS::TransferPtr(device->newTexture(desc));
}

/// @brief Converts a double vector to float.
simd_float3 to_float(const simd_double3 v)
{
    return simd_make_float3(static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z));
}

/// @brief Copies `data` into a new shared buffer.
template <typename T>
NS::SharedPtr<MTL::Buffer> make_buffer(MTL::Device* device, const std::span<const T> data)
{
    return NS::TransferPtr(device->newBuffer(data.data(), data.size_bytes(), MTL::ResourceStorageModeShared));
}

/// @brief Uploads a coverage image; an empty image gives an empty pointer.
NS::SharedPtr<MTL::Texture> make_alpha_texture(MTL::Device* device, const AlphaImage& image)
{
    if (image.width == 0 || image.height == 0)
        return {};
    MTL::TextureDescriptor* desc =
        MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatR8Unorm, image.width, image.height, false);
    desc->setUsage(MTL::TextureUsageShaderRead);
    desc->setStorageMode(MTL::StorageModeShared);
    NS::SharedPtr<MTL::Texture> texture = NS::TransferPtr(device->newTexture(desc));
    if (texture)
        texture->replaceRegion(MTL::Region::Make2D(0, 0, image.width, image.height), 0, image.pixels.data(),
                               image.width);
    return texture;
}

/// @brief Border constants for a camera: the shader measures positions from
///        the point below it, so borders stay steady down to street level.
BorderUniforms border_uniforms(const FrameParams& params, const int32_t levels, const float ui_scale)
{
    const geo::LatLon below = geo::from_vector(params.camera_pos);
    const double lat = geo::to_radians(below.lat_deg);
    const double lon = geo::to_radians(below.lon_deg);
    const simd_double3 up = simd_normalize(params.camera_pos);
    const simd_double3 east = simd_make_double3(-std::sin(lon), std::cos(lon), 0.0);
    return BorderUniforms{
        .origin = simd_make_int4(geo::to_angle_units(below.lon_deg), geo::to_angle_units(below.lat_deg),
                                 params.borders ? levels : 0, 0),
        .east = simd_make_float4(to_float(east), kBorderHalfWidthPoints * ui_scale),
        .north = simd_make_float4(to_float(simd_cross(up, east)), static_cast<float>(simd_length(params.camera_pos))),
        .up = simd_make_float4(to_float(up), static_cast<float>(std::cos(lat))),
        .style = simd_make_float4(kBorderGlowPoints * ui_scale, 0.0f, 0.0f, 0.0f),
    };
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
        m_scene_pipeline = std::move(other.m_scene_pipeline);
        m_overlay_pipeline = std::move(other.m_overlay_pipeline);
        m_marker_pipeline = std::move(other.m_marker_pipeline);
        m_glyph_pipeline = std::move(other.m_glyph_pipeline);
        m_label_pipeline = std::move(other.m_label_pipeline);
        m_glyph_atlas = std::move(other.m_glyph_atlas);
        m_label_atlas = std::move(other.m_label_atlas);
        m_border_levels = std::move(other.m_border_levels);
        m_border_cells = std::move(other.m_border_cells);
        m_border_segments = std::move(other.m_border_segments);
        m_border_colors = std::move(other.m_border_colors);
        m_border_level_count = other.m_border_level_count;
        m_height = std::move(other.m_height);
        m_height_max = std::move(other.m_height_max);
        m_max_height_km = other.m_max_height_km;
        m_sampler = std::move(other.m_sampler);
        m_transmittance = std::move(other.m_transmittance);
        m_multiscatter = std::move(other.m_multiscatter);
        m_day = std::move(other.m_day);
        m_night = std::move(other.m_night);
        m_overlay = std::move(other.m_overlay);
    }
    return *this;
}

std::optional<Renderer> Renderer::create(const RendererAssets& assets)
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

    r.m_scene_pipeline = make_pipeline(r.m_device.get(), library.get(), "fullscreen_vs", "scene_fs", false);
    r.m_overlay_pipeline = make_pipeline(r.m_device.get(), library.get(), "overlay_vs", "overlay_fs", true);
    r.m_marker_pipeline = make_pipeline(r.m_device.get(), library.get(), "marker_vs", "marker_fs", true);
    r.m_glyph_pipeline = make_pipeline(r.m_device.get(), library.get(), "glyph_vs", "glyph_fs", true);
    r.m_label_pipeline = make_pipeline(r.m_device.get(), library.get(), "glyph_vs", "label_fs", true);
    if (!r.m_scene_pipeline || !r.m_overlay_pipeline || !r.m_marker_pipeline || !r.m_glyph_pipeline ||
        !r.m_label_pipeline || !r.build_luts(library.get()))
        return std::nullopt;

    NS::SharedPtr<MTL::SamplerDescriptor> sampler = NS::TransferPtr(MTL::SamplerDescriptor::alloc()->init());
    sampler->setMinFilter(MTL::SamplerMinMagFilterLinear);
    sampler->setMagFilter(MTL::SamplerMinMagFilterLinear);
    sampler->setMipFilter(MTL::SamplerMipFilterLinear);
    sampler->setMaxAnisotropy(8);
    sampler->setSAddressMode(MTL::SamplerAddressModeClampToEdge); // never reached: slices overlap
    sampler->setTAddressMode(MTL::SamplerAddressModeClampToEdge);
    r.m_sampler = NS::TransferPtr(r.m_device->newSamplerState(sampler.get()));

    r.m_day = load_texture(r.m_device.get(), r.m_queue.get(), assets.day_texture);
    r.m_night = load_texture(r.m_device.get(), r.m_queue.get(), assets.night_texture);
    if (!r.m_day || !r.m_night)
        return std::nullopt;
    return r;
}

bool Renderer::build_luts(MTL::Library* library)
{
    m_transmittance = make_lut(m_device.get(), kTransmittanceW, kTransmittanceH);
    m_multiscatter = make_lut(m_device.get(), kMultiscatterSize, kMultiscatterSize);
    NS::SharedPtr<MTL::Function> trans_fn = function(library, "transmittance_lut");
    NS::SharedPtr<MTL::Function> ms_fn = function(library, "multiscatter_lut");
    if (!m_transmittance || !m_multiscatter || !trans_fn || !ms_fn)
        return false;

    NS::Error* error = nullptr;
    NS::SharedPtr<MTL::ComputePipelineState> trans_pipe =
        NS::TransferPtr(m_device->newComputePipelineState(trans_fn.get(), &error));
    NS::SharedPtr<MTL::ComputePipelineState> ms_pipe =
        NS::TransferPtr(m_device->newComputePipelineState(ms_fn.get(), &error));
    if (!trans_pipe || !ms_pipe) {
        report("LUT pipelines", error);
        return false;
    }

    MTL::CommandBuffer* cmd = m_queue->commandBuffer();
    MTL::ComputeCommandEncoder* enc = cmd->computeCommandEncoder();
    const MTL::Size group(8, 8, 1);
    enc->setComputePipelineState(trans_pipe.get());
    enc->setTexture(m_transmittance.get(), 0);
    enc->dispatchThreads(MTL::Size(kTransmittanceW, kTransmittanceH, 1), group);
    enc->setComputePipelineState(ms_pipe.get());
    enc->setTexture(m_transmittance.get(), 0);
    enc->setTexture(m_multiscatter.get(), 1);
    enc->dispatchThreads(MTL::Size(kMultiscatterSize, kMultiscatterSize, 1), group);
    enc->endEncoding();
    cmd->commit();
    cmd->waitUntilCompleted();
    return true;
}

bool Renderer::set_day_texture(const std::string& path)
{
    NS::SharedPtr<MTL::Texture> texture = load_texture(m_device.get(), m_queue.get(), path);
    if (!texture)
        return false;
    m_day = std::move(texture);
    return true;
}

bool Renderer::set_elevation(const geo::ElevationMap& map)
{
    m_height = load_height_texture(m_device.get(), m_queue.get(), map);
    m_max_height_km = static_cast<float>(map.max_height_m()) * 0.001f;
    // x = max height (km), y = max slope; read unfiltered by the march.
    const std::vector<geo::CellBounds> bounds = map.coarse_bounds();
    std::vector<simd_float2> coarse;
    coarse.reserve(bounds.size());
    for (const geo::CellBounds& b : bounds)
        coarse.emplace_back(simd_make_float2(b.max_height_m * 0.001f, b.max_slope));
    MTL::TextureDescriptor* desc = MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatRG32Float, 360, 180, false);
    desc->setUsage(MTL::TextureUsageShaderRead);
    desc->setStorageMode(MTL::StorageModeShared);
    m_height_max = NS::TransferPtr(m_device->newTexture(desc));
    if (m_height_max)
        m_height_max->replaceRegion(MTL::Region::Make2D(0, 0, 360, 180), 0, coarse.data(), 360 * sizeof(simd_float2));
    return m_height && m_height_max;
}

bool Renderer::set_borders(const geo::BorderMap& map, const std::span<const simd_float3> colors)
{
    if (map.levels.empty() || map.segments.empty())
        return false;
    std::vector<simd_float4> table;
    table.reserve(colors.size() + 1);
    table.emplace_back(simd_make_float4(0.0f, 0.0f, 0.0f, 0.0f));
    for (const simd_float3 color : colors)
        table.emplace_back(simd_make_float4(color, 1.0f));
    m_border_levels = make_buffer<geo::BorderLevel>(m_device.get(), map.levels);
    m_border_cells = make_buffer<uint32_t>(m_device.get(), map.cell_starts);
    m_border_segments = make_buffer<geo::BorderSegment>(m_device.get(), map.segments);
    m_border_colors = make_buffer<simd_float4>(m_device.get(), table);
    const bool ok = m_border_levels && m_border_cells && m_border_segments && m_border_colors;
    m_border_level_count = ok ? static_cast<int32_t>(map.levels.size()) : 0;
    return ok;
}

void Renderer::set_label_atlas(const AlphaImage& atlas)
{
    m_label_atlas = make_alpha_texture(m_device.get(), atlas);
}

void Renderer::set_glyph_atlas(const AlphaImage& atlas)
{
    m_glyph_atlas = make_alpha_texture(m_device.get(), atlas);
}

void Renderer::set_overlay(const RgbaImage& image)
{
    if (image.width == 0 || image.height == 0) {
        m_overlay = {};
        return;
    }
    if (!m_overlay || m_overlay->width() != image.width || m_overlay->height() != image.height) {
        MTL::TextureDescriptor* desc = MTL::TextureDescriptor::texture2DDescriptor(
            MTL::PixelFormatRGBA8Unorm_sRGB, image.width, image.height, false);
        desc->setUsage(MTL::TextureUsageShaderRead);
        desc->setStorageMode(MTL::StorageModeShared);
        m_overlay = NS::TransferPtr(m_device->newTexture(desc));
    }
    m_overlay->replaceRegion(MTL::Region::Make2D(0, 0, image.width, image.height), 0, image.pixels.data(),
                             static_cast<NS::UInteger>(image.width) * 4);
}

CA::MetalLayer* Renderer::layer() const
{
    return m_layer.get();
}

void Renderer::draw_frame(const FrameParams& params, const Annotations& annotations, const uint32_t width,
                          const uint32_t height, const float ui_scale)
{
    if (width == 0 || height == 0)
        return;
    m_layer->setDrawableSize(CGSizeMake(width, height));
    CA::MetalDrawable* drawable = m_layer->nextDrawable();
    if (drawable == nullptr)
        return;
    MTL::CommandBuffer* cmd = m_queue->commandBuffer();
    encode(cmd, drawable->texture(), params, annotations, width, height, ui_scale);
    cmd->presentDrawable(drawable);
    cmd->commit();
}

bool Renderer::capture_png(const FrameParams& params, const Annotations& annotations, const uint32_t width,
                           const uint32_t height, const float ui_scale, const std::string& path)
{
    MTL::TextureDescriptor* desc = MTL::TextureDescriptor::texture2DDescriptor(kColorFormat, width, height, false);
    desc->setUsage(MTL::TextureUsageRenderTarget);
    desc->setStorageMode(MTL::StorageModeShared);
    NS::SharedPtr<MTL::Texture> target = NS::TransferPtr(m_device->newTexture(desc));
    if (!target)
        return false;
    MTL::CommandBuffer* cmd = m_queue->commandBuffer();
    encode(cmd, target.get(), params, annotations, width, height, ui_scale);
    cmd->commit();
    cmd->waitUntilCompleted();

    const size_t row_bytes = static_cast<size_t>(width) * 4;
    std::vector<uint8_t> pixels(row_bytes * height);
    target->getBytes(pixels.data(), row_bytes, MTL::Region::Make2D(0, 0, width, height), 0);
    return write_png(path, pixels, width, height);
}

double Renderer::benchmark(const FrameParams& params, const uint32_t width, const uint32_t height,
                           const uint32_t frames)
{
    MTL::TextureDescriptor* desc = MTL::TextureDescriptor::texture2DDescriptor(kColorFormat, width, height, false);
    desc->setUsage(MTL::TextureUsageRenderTarget);
    desc->setStorageMode(MTL::StorageModePrivate);
    NS::SharedPtr<MTL::Texture> target = NS::TransferPtr(m_device->newTexture(desc));
    double total_ms = 0.0;
    for (uint32_t i = 0; i < frames; ++i) {
        MTL::CommandBuffer* cmd = m_queue->commandBuffer();
        encode(cmd, target.get(), params, Annotations{}, width, height, 2.0f);
        cmd->commit();
        cmd->waitUntilCompleted();
        total_ms += (cmd->GPUEndTime() - cmd->GPUStartTime()) * 1000.0;
    }
    return frames > 0 ? total_ms / frames : 0.0;
}

void Renderer::encode(MTL::CommandBuffer* cmd, MTL::Texture* color_target, const FrameParams& params,
                      const Annotations& annotations, const uint32_t width, const uint32_t height,
                      const float ui_scale)
{
    const simd_double3 forward = simd_normalize(params.camera_forward);
    const simd_double3 right = simd_normalize(simd_cross(forward, params.camera_up));
    const simd_double3 up = simd_cross(right, forward);
    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    const float tan_y = std::tan(params.fov_y_radians * 0.5f);
    const double cam_r = simd_length(params.camera_pos);
    const double altitude = cam_r - kEarthRadiusKm;

    const simd_float3x3 sky = params.sky_from_world;
    const float exaggeration = m_height ? std::max(params.terrain_exaggeration, 0.0f) : 0.0f;
    const uint32_t crater_count =
        static_cast<uint32_t>(std::min<size_t>(params.craters.size() / 2, kMaxGpuCraters));
    std::array<simd_float4, 2 * kMaxGpuCraters> crater_data{};
    std::copy_n(params.craters.begin(), crater_count * 2, crater_data.begin());
    const uint32_t fish_count = static_cast<uint32_t>(std::min<size_t>(params.fish.size() / 3, kMaxGpuFish));
    const SceneUniforms u{
        .cam_pos = simd_make_float4(to_float(params.camera_pos), static_cast<float>(altitude)),
        .cam_right = simd_make_float4(to_float(right), tan_y * aspect),
        .cam_up = simd_make_float4(to_float(up), tan_y),
        .cam_forward = simd_make_float4(to_float(forward), params.exposure),
        .sun_dir = simd_make_float4(simd_normalize(params.sun_dir), kSunAngularRadius),
        .moon_pos = simd_make_float4(params.moon_pos, kMoonRadiusKm),
        .sky_from_world = simd_matrix(simd_make_float4(sky.columns[0], 0.0f), simd_make_float4(sky.columns[1], 0.0f),
                                      simd_make_float4(sky.columns[2], 0.0f), simd_make_float4(0.0f, 0.0f, 0.0f, 1.0f)),
        .grid = simd_make_float4(params.grid == GridMode::Degrees                 ? 1.0f
                                 : params.grid == GridMode::DegreesMinutesSeconds ? 2.0f
                                                                                  : 0.0f,
                                 static_cast<float>(width), static_cast<float>(height), ui_scale),
        // |cam|^2 - R^2 = h (2R + h), exact even when h is tiny.
        .misc = simd_make_float4(static_cast<float>(altitude * (2.0 * kEarthRadiusKm + altitude)), kNightLightGain,
                                 params.time_seconds, 0.0f),
        .terrain = simd_make_float4(exaggeration, m_max_height_km * exaggeration + 0.05f + params.crater_rim_km,
                                    static_cast<float>(crater_count), static_cast<float>(fish_count)),
        .light_dir = simd_make_float4(simd_normalize(params.sun_dir), params.always_day ? 2.0f : 1.0f),
        .aim = simd_make_float4((params.aim_ndc.x * 0.5f + 0.5f) * static_cast<float>(width),
                                (0.5f - params.aim_ndc.y * 0.5f) * static_cast<float>(height),
                                params.aim_detached ? 1.0f : 0.0f, 0.0f),
        // Relative to the camera in double: the horse is metres across.
        .horse = simd_make_float4(to_float(params.horse_pos - params.camera_pos), params.horse_scale),
        .horse_spin = simd_make_float4(params.horse_spin, params.horse_char),
    };

    MTL::RenderPassDescriptor* pass = MTL::RenderPassDescriptor::renderPassDescriptor();
    MTL::RenderPassColorAttachmentDescriptor* color = pass->colorAttachments()->object(0);
    color->setTexture(color_target);
    color->setLoadAction(MTL::LoadActionDontCare); // the scene covers every pixel
    color->setStoreAction(MTL::StoreActionStore);

    MTL::RenderCommandEncoder* enc = cmd->renderCommandEncoder(pass);
    enc->setRenderPipelineState(m_scene_pipeline.get());
    enc->setFragmentBytes(&u, sizeof(u), 0);
    enc->setFragmentBytes(crater_data.data(), sizeof(simd_float4) * 2 * std::max<uint32_t>(crater_count, 1), 1);
    // Too many for setFragmentBytes (4 KB).
    const simd_float4 no_fish{};
    const NS::SharedPtr<MTL::Buffer> fish = NS::TransferPtr(
        m_device->newBuffer(fish_count > 0 ? params.fish.data() : &no_fish,
                            sizeof(simd_float4) * std::max<uint32_t>(3 * fish_count, 1), MTL::ResourceStorageModeShared));
    enc->setFragmentBuffer(fish.get(), 0, 7);
    const BorderUniforms borders = border_uniforms(params, m_border_level_count, ui_scale);
    enc->setFragmentBytes(&borders, sizeof(borders), 2);
    if (m_border_level_count > 0) {
        enc->setFragmentBuffer(m_border_levels.get(), 0, 3);
        enc->setFragmentBuffer(m_border_cells.get(), 0, 4);
        enc->setFragmentBuffer(m_border_segments.get(), 0, 5);
        enc->setFragmentBuffer(m_border_colors.get(), 0, 6);
    }
    enc->setFragmentTexture(m_transmittance.get(), 0);
    enc->setFragmentTexture(m_multiscatter.get(), 1);
    enc->setFragmentTexture(m_day.get(), 2);
    enc->setFragmentTexture(m_night.get(), 3);
    if (m_height) {
        enc->setFragmentTexture(m_height.get(), 4);
        enc->setFragmentTexture(m_height_max.get(), 5);
    }
    enc->setFragmentSamplerState(m_sampler.get(), 0);
    enc->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));

    // Annotations: per-instance data in a fresh shared buffer each frame
    // (a few KB), drawn as instanced quads.
    const simd_float2 viewport = simd_make_float2(static_cast<float>(width), static_cast<float>(height));
    if (!annotations.markers.empty()) {
        NS::SharedPtr<MTL::Buffer> buffer = NS::TransferPtr(
            m_device->newBuffer(annotations.markers.data(), annotations.markers.size() * sizeof(MarkerQuad),
                                MTL::ResourceStorageModeShared));
        enc->setRenderPipelineState(m_marker_pipeline.get());
        enc->setVertexBuffer(buffer.get(), 0, 0);
        enc->setVertexBytes(&viewport, sizeof(viewport), 1);
        enc->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(0), NS::UInteger(4),
                            NS::UInteger(annotations.markers.size()));
    }
    const auto draw_text = [&](const std::vector<GlyphQuad>& quads, const NS::SharedPtr<MTL::Texture>& atlas,
                               const NS::SharedPtr<MTL::RenderPipelineState>& pipeline) {
        if (quads.empty() || !atlas)
            return;
        NS::SharedPtr<MTL::Buffer> buffer = make_buffer<GlyphQuad>(m_device.get(), quads);
        enc->setRenderPipelineState(pipeline.get());
        enc->setVertexBuffer(buffer.get(), 0, 0);
        enc->setVertexBytes(&viewport, sizeof(viewport), 1);
        enc->setFragmentTexture(atlas.get(), 0);
        enc->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(0), NS::UInteger(4),
                            NS::UInteger(quads.size()));
    };
    draw_text(annotations.labels, m_label_atlas, m_label_pipeline);
    draw_text(annotations.glyphs, m_glyph_atlas, m_glyph_pipeline);

    if (m_overlay) {
        const float margin = kOverlayMarginPoints * ui_scale;
        const simd_float4 rect = simd_make_float4(
            -1.0f + 2.0f * margin / static_cast<float>(width), 1.0f - 2.0f * margin / static_cast<float>(height),
            2.0f * static_cast<float>(m_overlay->width()) / static_cast<float>(width),
            2.0f * static_cast<float>(m_overlay->height()) / static_cast<float>(height));
        enc->setRenderPipelineState(m_overlay_pipeline.get());
        enc->setVertexBytes(&rect, sizeof(rect), 0);
        enc->setFragmentTexture(m_overlay.get(), 0);
        enc->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(0), NS::UInteger(4));
    }
    enc->endEncoding();
}

} // namespace render

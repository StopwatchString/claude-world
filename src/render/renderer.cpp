#include "render/renderer.h"

#include "geo/geo.h"
#include "render/shader_data.h"

#include "backends/imgui_impl_sdlgpu3.h"
#include "imgui.h"
#include "stb_image_write.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace render {

namespace {

/// The scene and annotations are drawn here in linear light, then copied to the window.
constexpr SDL_GPUTextureFormat kLinearFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
constexpr SDL_GPUTextureFormat kCaptureFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr SDL_GPUTextureFormat kLutFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
constexpr double kEarthRadiusKm = 6371.0;
constexpr float kMoonRadiusKm = 1737.4f;
constexpr float kSunAngularRadius = 0.004654f; ///< rad (695,700 km at 1 AU)
constexpr float kNightLightGain = 0.45f;
constexpr uint32_t kTransmittanceW = 256;
constexpr uint32_t kTransmittanceH = 64;
constexpr uint32_t kMultiscatterSize = 32;
constexpr float kBorderHalfWidthPoints = 1.0f; ///< each country's side of a border line
constexpr float kBorderGlowPoints = 9.0f;      ///< reach of the color fading inland
constexpr uint32_t kUploadBytes = 32u << 20;   ///< most map data sent to the GPU at once

/// @brief Prints an SDL error with context.
void report(const std::string_view what)
{
    std::cerr << std::format("renderer: {}: {}\n", what, SDL_GetError());
}

/// @brief Converts a double vector to float.
simd_float3 to_float(const simd_double3 v)
{
    return simd_make_float3(static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z));
}

/// @brief Border constants for a camera: the shader measures positions from
///        the point below it, so borders stay steady down to street level.
BorderUniforms border_uniforms(const FrameParams& params, const int32_t levels, const int32_t lists,
                                const float ui_scale)
{
    const geo::LatLon below = geo::from_vector(params.camera_pos);
    const double lat = geo::to_radians(below.lat_deg);
    const double lon = geo::to_radians(below.lon_deg);
    const simd_double3 up = simd_normalize(params.camera_pos);
    const simd_double3 east = simd_make_double3(-std::sin(lon), std::cos(lon), 0.0);
    return BorderUniforms{
        .origin = simd_make_int4(geo::to_angle_units(below.lon_deg), geo::to_angle_units(below.lat_deg),
                                 params.borders ? levels : 0, lists),
        .east = simd_make_float4(to_float(east), kBorderHalfWidthPoints * ui_scale),
        .north = simd_make_float4(to_float(simd_cross(up, east)), static_cast<float>(simd_length(params.camera_pos))),
        .up = simd_make_float4(to_float(up), static_cast<float>(std::cos(lat))),
        .style = simd_make_float4(kBorderGlowPoints * ui_scale, 0.0f, 0.0f, 0.0f),
    };
}

SDL_GPUTextureFormat texture_format(const MapFormat format)
{
    switch (format) {
    case MapFormat::Bc7Srgb: return SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM_SRGB;
    case MapFormat::Rgba8Srgb: return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
    case MapFormat::R16Snorm: return SDL_GPU_TEXTUREFORMAT_R16_SNORM;
    case MapFormat::R32Float: return SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
    case MapFormat::Unset:
    case MapFormat::Size: break;
    }
    return SDL_GPU_TEXTUREFORMAT_INVALID;
}

/// @brief What a shader reads; SDL has to be told.
struct ShaderResources {
    uint32_t samplers;
    uint32_t storage_buffers;
    uint32_t uniform_buffers;
};

/// @brief A storage buffer refilled every frame, growing as needed.
struct DynamicBuffer {
    SDL_GPUBuffer* buffer;
    SDL_GPUTransferBuffer* transfer;
    uint32_t capacity;
};

/// @brief A map texture and its size as the shader wants it.
struct MapTexture {
    SDL_GPUTexture* texture;
    simd_float4 dims;
};

/// @brief A map on its way to the GPU.
struct MapUpload {
    WorldMap map;
    MapTexture target;
    size_t image;
    uint32_t row; ///< of blocks
};

/// @brief An offscreen color image.
struct Target {
    SDL_GPUTexture* texture;
    uint32_t width;
    uint32_t height;
};

} // namespace

struct Renderer::Gpu {
    SDL_GPUDevice* device = nullptr;
    SDL_Window* window = nullptr; ///< set once claimed
    std::string driver;
    SDL_GPUTextureFormat output_format = kCaptureFormat;
    bool imgui = false;

    SDL_GPUGraphicsPipeline* scene_pipeline = nullptr;
    SDL_GPUGraphicsPipeline* marker_pipeline = nullptr;
    SDL_GPUGraphicsPipeline* glyph_pipeline = nullptr;
    SDL_GPUGraphicsPipeline* label_pipeline = nullptr;
    SDL_GPUGraphicsPipeline* stretch_pipeline = nullptr; ///< to kLinearFormat
    SDL_GPUGraphicsPipeline* output_pipeline = nullptr;  ///< to output_format
    SDL_GPUSampler* linear_sampler = nullptr;
    SDL_GPUSampler* map_sampler = nullptr;

    SDL_GPUTexture* transmittance = nullptr;
    SDL_GPUTexture* multiscatter = nullptr;
    MapTexture day{};
    MapTexture night{};
    MapTexture height{};
    SDL_GPUTexture* height_max = nullptr; ///< 1-degree dilated maxima (march acceleration)
    bool have_height = false;
    float max_height_km = 0.0f;
    SDL_GPUTexture* glyph_atlas = nullptr;
    SDL_GPUTexture* label_atlas = nullptr;

    std::array<SDL_GPUBuffer*, 4> borders{}; ///< levels, cells, segments, colors
    int32_t border_level_count = 0;
    int32_t border_lists = 0; ///< where the segment lists start in the cells buffer
    DynamicBuffer fish{};
    DynamicBuffer markers{};
    DynamicBuffer glyphs{};
    DynamicBuffer labels{};

    Target scene{};   ///< the scene when drawn below full resolution
    Target linear{};  ///< the whole picture, before the final copy
    std::optional<MapUpload> streaming;

    Gpu() = default;
    Gpu(const Gpu& other) = delete;
    Gpu& operator=(const Gpu& other) = delete;

    ~Gpu()
    {
        if (device == nullptr)
            return;
        SDL_WaitForGPUIdle(device);
        for (SDL_GPUGraphicsPipeline* p : {scene_pipeline, marker_pipeline, glyph_pipeline, label_pipeline,
                                           stretch_pipeline, output_pipeline})
            SDL_ReleaseGPUGraphicsPipeline(device, p);
        for (SDL_GPUSampler* s : {linear_sampler, map_sampler})
            SDL_ReleaseGPUSampler(device, s);
        for (SDL_GPUTexture* t : {transmittance, multiscatter, day.texture, night.texture, height.texture, height_max,
                                  glyph_atlas, label_atlas, scene.texture, linear.texture})
            SDL_ReleaseGPUTexture(device, t);
        if (streaming)
            SDL_ReleaseGPUTexture(device, streaming->target.texture);
        for (SDL_GPUBuffer* b : borders)
            SDL_ReleaseGPUBuffer(device, b);
        for (const DynamicBuffer& b : {fish, markers, glyphs, labels}) {
            SDL_ReleaseGPUBuffer(device, b.buffer);
            SDL_ReleaseGPUTransferBuffer(device, b.transfer);
        }
        if (window != nullptr)
            SDL_ReleaseWindowFromGPUDevice(device, window);
        SDL_DestroyGPUDevice(device);
    }

    [[nodiscard]] SDL_GPUShader* make_shader(const std::string_view name, const ShaderResources& resources) const
    {
        const std::span<const ShaderCode> table = shader_table();
        const std::span<const ShaderCode>::iterator code =
            std::find_if(table.begin(), table.end(), [&](const ShaderCode& c) { return c.name == name; });
        if (code == table.end())
            return nullptr;
        const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device);
        SDL_GPUShaderCreateInfo info{};
        std::span<const uint8_t> bytes = code->spirv;
        info.format = SDL_GPU_SHADERFORMAT_SPIRV;
        info.entrypoint = "main";
        if ((formats & SDL_GPU_SHADERFORMAT_DXIL) != 0) {
            bytes = code->dxil;
            info.format = SDL_GPU_SHADERFORMAT_DXIL;
        } else if ((formats & SDL_GPU_SHADERFORMAT_MSL) != 0) {
            bytes = code->msl;
            info.format = SDL_GPU_SHADERFORMAT_MSL;
            info.entrypoint = "main0";
        }
        info.code = bytes.data();
        info.code_size = bytes.size();
        info.stage = name.ends_with(".vert") ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
        info.num_samplers = resources.samplers;
        info.num_storage_buffers = resources.storage_buffers;
        info.num_uniform_buffers = resources.uniform_buffers;
        SDL_GPUShader* shader = SDL_CreateGPUShader(device, &info);
        if (shader == nullptr)
            report(name);
        return shader;
    }

    /// @brief Builds a pipeline; `blend` enables premultiplied alpha and draws strips.
    [[nodiscard]] SDL_GPUGraphicsPipeline* make_pipeline(const std::string_view vs, const ShaderResources& vs_res,
                                                         const std::string_view fs, const ShaderResources& fs_res,
                                                         const SDL_GPUTextureFormat format, const bool blend) const
    {
        SDL_GPUShader* vertex = make_shader(vs, vs_res);
        SDL_GPUShader* fragment = make_shader(fs, fs_res);
        SDL_GPUGraphicsPipeline* pipeline = nullptr;
        if (vertex != nullptr && fragment != nullptr) {
            SDL_GPUColorTargetDescription color{};
            color.format = format;
            if (blend) {
                color.blend_state.enable_blend = true;
                color.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                color.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                color.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
                color.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
                color.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
                color.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
            }
            SDL_GPUGraphicsPipelineCreateInfo info{};
            info.vertex_shader = vertex;
            info.fragment_shader = fragment;
            info.primitive_type = blend ? SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP : SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
            info.rasterizer_state.enable_depth_clip = true;
            info.target_info.color_target_descriptions = &color;
            info.target_info.num_color_targets = 1;
            pipeline = SDL_CreateGPUGraphicsPipeline(device, &info);
            if (pipeline == nullptr)
                report(std::format("pipeline {}/{}", vs, fs));
        }
        SDL_ReleaseGPUShader(device, vertex);
        SDL_ReleaseGPUShader(device, fragment);
        return pipeline;
    }

    [[nodiscard]] SDL_GPUTexture* make_texture(const SDL_GPUTextureFormat format, const SDL_GPUTextureUsageFlags usage,
                                               const uint32_t width, const uint32_t height_px) const
    {
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = format;
        info.usage = usage;
        info.width = width;
        info.height = height_px;
        info.layer_count_or_depth = 1;
        info.num_levels = 1;
        return SDL_CreateGPUTexture(device, &info);
    }

    /// @brief Resizes `target` if needed.
    [[nodiscard]] bool ensure_target(Target& target, const uint32_t width, const uint32_t height_px) const
    {
        if (target.texture != nullptr && target.width == width && target.height == height_px)
            return true;
        SDL_ReleaseGPUTexture(device, target.texture);
        target = Target{.texture = make_texture(kLinearFormat, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER,
                                                width, height_px),
                        .width = width,
                        .height = height_px};
        if (target.texture == nullptr)
            report("offscreen target");
        return target.texture != nullptr;
    }

    /// @brief Replaces a small texture's contents, all of it at once.
    [[nodiscard]] SDL_GPUTexture* make_filled_texture(const SDL_GPUTextureFormat format, const uint32_t width,
                                                      const uint32_t height_px, const std::span<const uint8_t> bytes) const
    {
        SDL_GPUTexture* texture = make_texture(format, SDL_GPU_TEXTUREUSAGE_SAMPLER, width, height_px);
        if (texture == nullptr)
            return nullptr;
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        info.size = static_cast<uint32_t>(bytes.size());
        SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device, &info);
        void* mapped = transfer != nullptr ? SDL_MapGPUTransferBuffer(device, transfer, false) : nullptr;
        if (mapped == nullptr) {
            SDL_ReleaseGPUTransferBuffer(device, transfer);
            SDL_ReleaseGPUTexture(device, texture);
            return nullptr;
        }
        std::memcpy(mapped, bytes.data(), bytes.size());
        SDL_UnmapGPUTransferBuffer(device, transfer);
        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
        SDL_GPUCopyPass* pass = SDL_BeginGPUCopyPass(cmd);
        const SDL_GPUTextureTransferInfo source{.transfer_buffer = transfer, .offset = 0, .pixels_per_row = 0, .rows_per_layer = 0};
        SDL_GPUTextureRegion region{};
        region.texture = texture;
        region.w = width;
        region.h = height_px;
        region.d = 1;
        SDL_UploadToGPUTexture(pass, &source, &region, false);
        SDL_EndGPUCopyPass(pass);
        SDL_SubmitGPUCommandBuffer(cmd);
        SDL_ReleaseGPUTransferBuffer(device, transfer);
        return texture;
    }

    [[nodiscard]] SDL_GPUBuffer* make_filled_buffer(const std::span<const uint8_t> bytes) const
    {
        SDL_GPUBufferCreateInfo info{};
        info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
        info.size = static_cast<uint32_t>(bytes.size());
        SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(device, &info);
        SDL_GPUTransferBufferCreateInfo transfer_info{};
        transfer_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        transfer_info.size = info.size;
        SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device, &transfer_info);
        void* mapped = transfer != nullptr ? SDL_MapGPUTransferBuffer(device, transfer, false) : nullptr;
        if (buffer == nullptr || mapped == nullptr) {
            SDL_ReleaseGPUTransferBuffer(device, transfer);
            SDL_ReleaseGPUBuffer(device, buffer);
            return nullptr;
        }
        std::memcpy(mapped, bytes.data(), bytes.size());
        SDL_UnmapGPUTransferBuffer(device, transfer);
        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
        SDL_GPUCopyPass* pass = SDL_BeginGPUCopyPass(cmd);
        const SDL_GPUTransferBufferLocation source{.transfer_buffer = transfer, .offset = 0};
        const SDL_GPUBufferRegion region{.buffer = buffer, .offset = 0, .size = info.size};
        SDL_UploadToGPUBuffer(pass, &source, &region, false);
        SDL_EndGPUCopyPass(pass);
        SDL_SubmitGPUCommandBuffer(cmd);
        SDL_ReleaseGPUTransferBuffer(device, transfer);
        return buffer;
    }

    /// @brief Queues new contents for a per-frame buffer. Empty data still
    ///        leaves a buffer that can be bound.
    template <typename T>
    [[nodiscard]] bool fill(DynamicBuffer& b, SDL_GPUCopyPass* pass, const std::vector<T>& data) const
    {
        const uint32_t bytes = static_cast<uint32_t>(data.size() * sizeof(T));
        if (b.buffer == nullptr || b.capacity < bytes) {
            SDL_ReleaseGPUBuffer(device, b.buffer);
            SDL_ReleaseGPUTransferBuffer(device, b.transfer);
            b.capacity = std::max(bytes + bytes / 2, 4096u) / 16 * 16 + 16;
            SDL_GPUBufferCreateInfo info{};
            info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
            info.size = b.capacity;
            b.buffer = SDL_CreateGPUBuffer(device, &info);
            SDL_GPUTransferBufferCreateInfo transfer_info{};
            transfer_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
            transfer_info.size = b.capacity;
            b.transfer = SDL_CreateGPUTransferBuffer(device, &transfer_info);
        }
        if (b.buffer == nullptr || b.transfer == nullptr)
            return false;
        if (bytes == 0)
            return true;
        void* mapped = SDL_MapGPUTransferBuffer(device, b.transfer, true);
        if (mapped == nullptr)
            return false;
        std::memcpy(mapped, data.data(), bytes);
        SDL_UnmapGPUTransferBuffer(device, b.transfer);
        const SDL_GPUTransferBufferLocation source{.transfer_buffer = b.transfer, .offset = 0};
        const SDL_GPUBufferRegion region{.buffer = b.buffer, .offset = 0, .size = bytes};
        SDL_UploadToGPUBuffer(pass, &source, &region, true);
        return true;
    }

    [[nodiscard]] MapTexture make_map_texture(const WorldMap& map) const
    {
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D_ARRAY;
        info.format = texture_format(map.format);
        info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        info.width = map.width;
        info.height = map.height;
        info.layer_count_or_depth = map.layers;
        info.num_levels = map.levels;
        MapTexture out{.texture = SDL_CreateGPUTexture(device, &info),
                       .dims = simd_make_float4(static_cast<float>(map.width), static_cast<float>(map.height),
                                                static_cast<float>(map.layers), 0.0f)};
        if (out.texture == nullptr)
            report(std::format("cannot allocate a {}x{} x{} map", map.width, map.height, map.layers));
        return out;
    }

    /// @brief Sends up to kUploadBytes more of a map.
    /// @return False if the GPU ran out of memory for it.
    [[nodiscard]] bool upload_piece(MapUpload& up) const
    {
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        info.size = kUploadBytes;
        SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device, &info);
        uint8_t* mapped = transfer != nullptr
                              ? static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(device, transfer, false))
                              : nullptr;
        if (mapped == nullptr) {
            report("map upload");
            SDL_ReleaseGPUTransferBuffer(device, transfer);
            return false;
        }
        struct Piece {
            SDL_GPUTextureTransferInfo source;
            SDL_GPUTextureRegion region;
        };
        const uint32_t block = up.map.format == MapFormat::Bc7Srgb ? 4 : 1;
        std::vector<Piece> pieces;
        pieces.reserve(16);
        uint32_t used = 0;
        while (up.image < up.map.images.size()) {
            const MapImage& image = up.map.images[up.image];
            const uint32_t block_rows = (image.height + block - 1) / block;
            const uint32_t row_bytes = static_cast<uint32_t>(image.bytes.size() / block_rows);
            const uint32_t rows = std::min(block_rows - up.row, (kUploadBytes - used) / row_bytes);
            if (rows == 0)
                break;
            std::memcpy(mapped + used, image.bytes.data() + static_cast<size_t>(up.row) * row_bytes,
                        static_cast<size_t>(rows) * row_bytes);
            Piece piece{};
            piece.source.transfer_buffer = transfer;
            piece.source.offset = used;
            piece.region.texture = up.target.texture;
            piece.region.layer = image.layer;
            piece.region.mip_level = image.level;
            piece.region.y = up.row * block;
            piece.region.w = image.width;
            piece.region.h = std::min(rows * block, image.height - up.row * block);
            piece.region.d = 1;
            if (block > 1 && driver == "direct3d12") {
                // Direct3D counts whole blocks, the others whole texels.
                piece.region.w = (piece.region.w + 3) / 4 * 4;
                piece.region.h = (piece.region.h + 3) / 4 * 4;
            }
            pieces.emplace_back(piece);
            used = (used + rows * row_bytes + 511) / 512 * 512; // Direct3D's placement alignment
            up.row += rows;
            if (up.row == block_rows) {
                up.row = 0;
                ++up.image;
            }
            if (used >= kUploadBytes)
                break;
        }
        SDL_UnmapGPUTransferBuffer(device, transfer);
        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
        SDL_GPUCopyPass* pass = SDL_BeginGPUCopyPass(cmd);
        for (const Piece& piece : pieces)
            SDL_UploadToGPUTexture(pass, &piece.source, &piece.region, false);
        SDL_EndGPUCopyPass(pass);
        const bool ok = SDL_SubmitGPUCommandBuffer(cmd);
        SDL_ReleaseGPUTransferBuffer(device, transfer);
        return ok;
    }

    /// @brief Uploads a whole map now and swaps it in.
    [[nodiscard]] bool replace_map(MapTexture& slot, WorldMap&& map)
    {
        MapUpload up{.map = {}, .target = make_map_texture(map), .image = 0, .row = 0};
        if (up.target.texture == nullptr)
            return false;
        up.map = std::move(map);
        while (up.image < up.map.images.size()) {
            if (!upload_piece(up)) {
                SDL_ReleaseGPUTexture(device, up.target.texture);
                return false;
            }
            SDL_WaitForGPUIdle(device); // frees the staging memory before the next piece
        }
        SDL_ReleaseGPUTexture(device, slot.texture);
        slot = up.target;
        return true;
    }

    /// @brief Draws a full-screen pass into `target`.
    void draw_fullscreen(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, SDL_GPUGraphicsPipeline* pipeline,
                         SDL_GPUTexture* input, const simd_float4 uniforms) const
    {
        SDL_GPUColorTargetInfo color{};
        color.texture = target;
        color.load_op = SDL_GPU_LOADOP_DONT_CARE;
        color.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr);
        SDL_BindGPUGraphicsPipeline(pass, pipeline);
        if (input != nullptr) {
            const SDL_GPUTextureSamplerBinding binding{.texture = input, .sampler = linear_sampler};
            SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
        }
        SDL_PushGPUFragmentUniformData(cmd, 0, &uniforms, sizeof(uniforms));
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        SDL_EndGPURenderPass(pass);
    }

    /// @brief Builds the transmittance and multiple-scattering tables.
    [[nodiscard]] bool build_luts()
    {
        const SDL_GPUTextureUsageFlags usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        transmittance = make_texture(kLutFormat, usage, kTransmittanceW, kTransmittanceH);
        multiscatter = make_texture(kLutFormat, usage, kMultiscatterSize, kMultiscatterSize);
        SDL_GPUGraphicsPipeline* first = make_pipeline("fullscreen.vert", {}, "transmittance.frag",
                                                       {.samplers = 0, .storage_buffers = 0, .uniform_buffers = 1},
                                                       kLutFormat, false);
        SDL_GPUGraphicsPipeline* second = make_pipeline("fullscreen.vert", {}, "multiscatter.frag",
                                                        {.samplers = 1, .storage_buffers = 0, .uniform_buffers = 1},
                                                        kLutFormat, false);
        const bool ok = transmittance != nullptr && multiscatter != nullptr && first != nullptr && second != nullptr;
        if (ok) {
            SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
            draw_fullscreen(cmd, transmittance, first, nullptr, simd_make_float4(kTransmittanceW, kTransmittanceH, 0, 0));
            draw_fullscreen(cmd, multiscatter, second, transmittance,
                            simd_make_float4(kMultiscatterSize, kMultiscatterSize, 0, 0));
            SDL_SubmitGPUCommandBuffer(cmd);
        }
        SDL_ReleaseGPUGraphicsPipeline(device, first);
        SDL_ReleaseGPUGraphicsPipeline(device, second);
        return ok;
    }

    /// @brief Creates everything that does not depend on the map data.
    [[nodiscard]] bool create_resources()
    {
        const ShaderResources none{};
        const ShaderResources quads{.samplers = 0, .storage_buffers = 1, .uniform_buffers = 1};
        const ShaderResources image{.samplers = 1, .storage_buffers = 0, .uniform_buffers = 0};
        const ShaderResources copy{.samplers = 1, .storage_buffers = 0, .uniform_buffers = 1};
        scene_pipeline = make_pipeline("fullscreen.vert", none, "scene.frag",
                                       {.samplers = 6, .storage_buffers = 5, .uniform_buffers = 3}, kLinearFormat, false);
        marker_pipeline = make_pipeline("marker.vert", quads, "marker.frag", none, kLinearFormat, true);
        glyph_pipeline = make_pipeline("glyph.vert", quads, "glyph.frag", image, kLinearFormat, true);
        label_pipeline = make_pipeline("glyph.vert", quads, "label.frag", image, kLinearFormat, true);
        stretch_pipeline = make_pipeline("fullscreen.vert", none, "copy.frag", copy, kLinearFormat, false);
        output_pipeline = make_pipeline("fullscreen.vert", none, "copy.frag", copy, output_format, false);
        if (scene_pipeline == nullptr || marker_pipeline == nullptr || glyph_pipeline == nullptr ||
            label_pipeline == nullptr || stretch_pipeline == nullptr || output_pipeline == nullptr)
            return false;

        SDL_GPUSamplerCreateInfo sampler{};
        sampler.min_filter = SDL_GPU_FILTER_LINEAR;
        sampler.mag_filter = SDL_GPU_FILTER_LINEAR;
        sampler.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
        sampler.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        sampler.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        sampler.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        sampler.max_lod = 32.0f;
        linear_sampler = SDL_CreateGPUSampler(device, &sampler);
        sampler.enable_anisotropy = true;
        sampler.max_anisotropy = 8.0f;
        map_sampler = SDL_CreateGPUSampler(device, &sampler);
        if (linear_sampler == nullptr || map_sampler == nullptr || !build_luts())
            return false;

        // Stand-ins until the real data arrives: the shader's inputs must all be bound.
        const WorldMap black{.format = MapFormat::Rgba8Srgb, .width = 2, .height = 1, .layers = 1, .levels = 1,
                             .images = {MapImage{.layer = 0, .level = 0, .width = 2, .height = 1,
                                                 .bytes = std::vector<uint8_t>(8, 0)}}};
        const std::vector<uint8_t> zeros(64, 0);
        for (MapTexture* slot : {&day, &night, &height})
            if (!replace_map(*slot, WorldMap(black)))
                return false;
        height_max = make_filled_texture(SDL_GPU_TEXTUREFORMAT_R32G32_FLOAT, 1, 1, std::span(zeros).first(8));
        for (SDL_GPUBuffer*& buffer : borders)
            buffer = make_filled_buffer(zeros);
        return height_max != nullptr &&
               std::all_of(borders.begin(), borders.end(), [](const SDL_GPUBuffer* b) { return b != nullptr; });
    }

    /// @brief Ray traces the scene into `target`.
    void encode_scene(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, const FrameParams& params,
                      const uint32_t width, const uint32_t height_px, const float ui_scale) const
    {
        const simd_double3 forward = simd_normalize(params.camera_forward);
        const simd_double3 right = simd_normalize(simd_cross(forward, params.camera_up));
        const simd_double3 up = simd_cross(right, forward);
        const float aspect = static_cast<float>(width) / static_cast<float>(height_px);
        const float tan_y = std::tan(params.fov_y_radians * 0.5f);
        const double altitude = simd_length(params.camera_pos) - kEarthRadiusKm;

        const simd_float3x3 sky = params.sky_from_world;
        const float exaggeration = have_height ? std::max(params.terrain_exaggeration, 0.0f) : 0.0f;
        const uint32_t crater_count = static_cast<uint32_t>(std::min<size_t>(params.craters.size() / 2, kMaxGpuCraters));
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
            .sky_from_world =
                simd_matrix(simd_make_float4(sky.columns[0], 0.0f), simd_make_float4(sky.columns[1], 0.0f),
                            simd_make_float4(sky.columns[2], 0.0f), simd_make_float4(0.0f, 0.0f, 0.0f, 1.0f)),
            .grid = simd_make_float4(params.grid == GridMode::Degrees                 ? 1.0f
                                     : params.grid == GridMode::DegreesMinutesSeconds ? 2.0f
                                                                                      : 0.0f,
                                     static_cast<float>(width), static_cast<float>(height_px), ui_scale),
            // |cam|^2 - R^2 = h (2R + h), exact even when h is tiny.
            .misc = simd_make_float4(static_cast<float>(altitude * (2.0 * kEarthRadiusKm + altitude)), kNightLightGain,
                                     params.time_seconds, 0.0f),
            .terrain = simd_make_float4(exaggeration, max_height_km * exaggeration + 0.05f + params.crater_rim_km,
                                        static_cast<float>(crater_count), static_cast<float>(fish_count)),
            .light_dir = simd_make_float4(simd_normalize(params.sun_dir), params.always_day ? 2.0f : 1.0f),
            .aim = simd_make_float4((params.aim_ndc.x * 0.5f + 0.5f) * static_cast<float>(width),
                                    (0.5f - params.aim_ndc.y * 0.5f) * static_cast<float>(height_px),
                                    params.aim_detached ? 1.0f : 0.0f, 0.0f),
            // Relative to the camera in double: the horse is metres across.
            .horse = simd_make_float4(to_float(params.horse_pos - params.camera_pos), params.horse_scale),
            .horse_spin = simd_make_float4(params.horse_spin, params.horse_char),
            .day_dims = day.dims,
            .night_dims = night.dims,
            .height_dims = height.dims,
        };
        const BorderUniforms border = border_uniforms(params, border_level_count, border_lists, ui_scale);

        SDL_GPUColorTargetInfo color{};
        color.texture = target;
        color.load_op = SDL_GPU_LOADOP_DONT_CARE; // the scene covers every pixel
        color.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr);
        SDL_BindGPUGraphicsPipeline(pass, scene_pipeline);
        const std::array<SDL_GPUTextureSamplerBinding, 6> textures = {{
            {.texture = transmittance, .sampler = linear_sampler},
            {.texture = multiscatter, .sampler = linear_sampler},
            {.texture = day.texture, .sampler = map_sampler},
            {.texture = night.texture, .sampler = map_sampler},
            {.texture = height.texture, .sampler = linear_sampler},
            {.texture = height_max, .sampler = linear_sampler},
        }};
        SDL_BindGPUFragmentSamplers(pass, 0, textures.data(), static_cast<uint32_t>(textures.size()));
        const std::array<SDL_GPUBuffer*, 5> buffers = {borders[0], borders[1], borders[2], borders[3], fish.buffer};
        SDL_BindGPUFragmentStorageBuffers(pass, 0, buffers.data(), static_cast<uint32_t>(buffers.size()));
        SDL_PushGPUFragmentUniformData(cmd, 0, &u, sizeof(u));
        SDL_PushGPUFragmentUniformData(cmd, 1, crater_data.data(), sizeof(crater_data));
        SDL_PushGPUFragmentUniformData(cmd, 2, &border, sizeof(border));
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        SDL_EndGPURenderPass(pass);
    }

    /// @brief Draws the annotations over the picture in `linear`.
    void encode_annotations(SDL_GPUCommandBuffer* cmd, const Annotations& annotations) const
    {
        const simd_float4 viewport =
            simd_make_float4(static_cast<float>(linear.width), static_cast<float>(linear.height), 0.0f, 0.0f);
        SDL_GPUColorTargetInfo color{};
        color.texture = linear.texture;
        color.load_op = SDL_GPU_LOADOP_LOAD;
        color.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr);
        SDL_PushGPUVertexUniformData(cmd, 0, &viewport, sizeof(viewport));
        const auto draw = [&](SDL_GPUGraphicsPipeline* pipeline, const DynamicBuffer& quads, const size_t count,
                              SDL_GPUTexture* atlas) {
            if (count == 0)
                return;
            SDL_BindGPUGraphicsPipeline(pass, pipeline);
            SDL_BindGPUVertexStorageBuffers(pass, 0, &quads.buffer, 1);
            if (atlas != nullptr) {
                const SDL_GPUTextureSamplerBinding binding{.texture = atlas, .sampler = linear_sampler};
                SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
            }
            SDL_DrawGPUPrimitives(pass, 4, static_cast<uint32_t>(count), 0, 0);
        };
        draw(marker_pipeline, markers, annotations.markers.size(), nullptr);
        if (label_atlas != nullptr)
            draw(label_pipeline, labels, annotations.labels.size(), label_atlas);
        if (glyph_atlas != nullptr)
            draw(glyph_pipeline, glyphs, annotations.glyphs.size(), glyph_atlas);
        SDL_EndGPURenderPass(pass);
    }

    /// @brief Encodes a whole frame into `target`, which is in output_format.
    [[nodiscard]] bool encode(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, const FrameParams& params,
                              const Annotations& annotations, const FrameSize& size)
    {
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        std::vector<simd_float4> fish_data = params.fish;
        fish_data.resize(std::min<size_t>(fish_data.size(), size_t{3} * kMaxGpuFish));
        const bool filled = fill(fish, copy, fish_data) && fill(markers, copy, annotations.markers) &&
                            fill(labels, copy, annotations.labels) && fill(glyphs, copy, annotations.glyphs);
        SDL_EndGPUCopyPass(copy);
        if (!filled || !ensure_target(linear, size.width, size.height))
            return false;

        const uint32_t scene_w = std::max(static_cast<uint32_t>(static_cast<float>(size.width) * size.scene_scale), 1u);
        const uint32_t scene_h = std::max(static_cast<uint32_t>(static_cast<float>(size.height) * size.scene_scale), 1u);
        const simd_float4 whole =
            simd_make_float4(static_cast<float>(size.width), static_cast<float>(size.height), 0.0f, 0.0f);
        if (scene_w >= size.width && scene_h >= size.height) {
            encode_scene(cmd, linear.texture, params, size.width, size.height, size.ui_scale);
        } else {
            if (!ensure_target(scene, scene_w, scene_h))
                return false;
            encode_scene(cmd, scene.texture, params, scene_w, scene_h, size.ui_scale * size.scene_scale);
            draw_fullscreen(cmd, linear.texture, stretch_pipeline, scene.texture, whole);
        }
        encode_annotations(cmd, annotations);
        draw_fullscreen(cmd, target, output_pipeline, linear.texture,
                        simd_make_float4(whole.x, whole.y, 1.0f, 0.0f));
        encode_imgui(cmd, target, SDL_GPU_LOADOP_LOAD);
        return true;
    }

    /// @brief Draws Dear ImGui's current draw data, if any.
    void encode_imgui(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, const SDL_GPULoadOp load) const
    {
        ImDrawData* data = imgui ? ImGui::GetDrawData() : nullptr;
        if (data == nullptr && load == SDL_GPU_LOADOP_LOAD)
            return;
        if (data != nullptr)
            ImGui_ImplSDLGPU3_PrepareDrawData(data, cmd);
        SDL_GPUColorTargetInfo color{};
        color.texture = target;
        color.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 1.0f};
        color.load_op = load;
        color.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr);
        if (data != nullptr)
            ImGui_ImplSDLGPU3_RenderDrawData(data, cmd, pass);
        SDL_EndGPURenderPass(pass);
    }

    /// @brief Sends the next piece of a streamed day map, swapping it in when complete.
    void stream()
    {
        if (!streaming)
            return;
        if (!upload_piece(*streaming)) {
            SDL_ReleaseGPUTexture(device, streaming->target.texture);
            streaming.reset();
        } else if (streaming->image == streaming->map.images.size()) {
            SDL_ReleaseGPUTexture(device, day.texture);
            day = streaming->target;
            streaming.reset();
        }
    }
};

Renderer::Renderer(std::unique_ptr<Gpu>&& gpu) : m_gpu(std::move(gpu)) {}
Renderer::~Renderer() = default;
Renderer::Renderer(Renderer&& other) noexcept = default;
Renderer& Renderer::operator=(Renderer&& other) noexcept = default;

std::optional<Renderer> Renderer::create(SDL_Window* window)
{
    // SDL's choice first (or SDL_GPU_DRIVER's), then every other API: an old
    // graphics driver may fail with one and work with another.
    std::vector<std::string> names = {""};
    if (SDL_GetHint(SDL_HINT_GPU_DRIVER) == nullptr)
        for (int32_t i = 0; i < SDL_GetNumGPUDrivers(); ++i)
            names.emplace_back(SDL_GetGPUDriver(i));
    std::string failed;
    for (const std::string& name : names) {
        if (!name.empty() && name == failed)
            continue;
        const SDL_PropertiesID props = SDL_CreateProperties();
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXIL_BOOLEAN, true);
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_MSL_BOOLEAN, true);
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN,
                               SDL_getenv("CLAUDE_WORLD_GPU_DEBUG") != nullptr);
        // Not used here, so do not demand them of the GPU.
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN, false);
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN, false);
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_D3D12_ALLOW_FEWER_RESOURCE_SLOTS_BOOLEAN, true);
        if (!name.empty())
            SDL_SetStringProperty(props, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, name.c_str());
        std::unique_ptr<Gpu> gpu = std::make_unique<Gpu>();
        gpu->device = SDL_CreateGPUDeviceWithProperties(props);
        SDL_DestroyProperties(props);
        if (gpu->device == nullptr) {
            report(name.empty() ? "no usable GPU" : name);
            continue;
        }
        gpu->driver = SDL_GetGPUDeviceDriver(gpu->device);
        failed = gpu->driver;
        if (window != nullptr) {
            if (!SDL_ClaimWindowForGPUDevice(gpu->device, window)) {
                report("cannot draw to the window");
                continue;
            }
            gpu->window = window;
            gpu->output_format = SDL_GetGPUSwapchainTextureFormat(gpu->device, window);
        }
        if (gpu->create_resources())
            return Renderer(std::move(gpu));
    }
    return std::nullopt;
}

std::string_view Renderer::driver() const
{
    return m_gpu->driver;
}

bool Renderer::compressed_maps() const
{
    return SDL_GPUTextureSupportsFormat(m_gpu->device, SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM_SRGB,
                                        SDL_GPU_TEXTURETYPE_2D_ARRAY, SDL_GPU_TEXTUREUSAGE_SAMPLER);
}

bool Renderer::init_imgui()
{
    ImGui_ImplSDLGPU3_InitInfo info{};
    info.Device = m_gpu->device;
    info.ColorTargetFormat = m_gpu->output_format;
    m_gpu->imgui = ImGui_ImplSDLGPU3_Init(&info);
    return m_gpu->imgui;
}

void Renderer::shutdown_imgui()
{
    if (!m_gpu->imgui)
        return;
    SDL_WaitForGPUIdle(m_gpu->device);
    ImGui_ImplSDLGPU3_Shutdown();
    m_gpu->imgui = false;
}

void Renderer::begin_imgui_frame()
{
    if (m_gpu->imgui)
        ImGui_ImplSDLGPU3_NewFrame();
}

bool Renderer::set_night_map(WorldMap&& map)
{
    return m_gpu->replace_map(m_gpu->night, std::move(map));
}

bool Renderer::set_day_map(WorldMap&& map)
{
    if (m_gpu->streaming) {
        SDL_ReleaseGPUTexture(m_gpu->device, m_gpu->streaming->target.texture);
        m_gpu->streaming.reset();
    }
    return m_gpu->replace_map(m_gpu->day, std::move(map));
}

void Renderer::stream_day_map(WorldMap&& map)
{
    if (m_gpu->streaming)
        SDL_ReleaseGPUTexture(m_gpu->device, m_gpu->streaming->target.texture);
    m_gpu->streaming.reset();
    const MapTexture target = m_gpu->make_map_texture(map);
    if (target.texture != nullptr)
        m_gpu->streaming = MapUpload{.map = std::move(map), .target = target, .image = 0, .row = 0};
}

bool Renderer::streaming() const
{
    return m_gpu->streaming.has_value();
}

bool Renderer::set_elevation(const geo::ElevationMap& map)
{
    const bool snorm = SDL_GPUTextureSupportsFormat(m_gpu->device, SDL_GPU_TEXTUREFORMAT_R16_SNORM,
                                                    SDL_GPU_TEXTURETYPE_2D_ARRAY, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    const MapFormat format = snorm ? MapFormat::R16Snorm : MapFormat::R32Float;
    if (!m_gpu->replace_map(m_gpu->height, make_height_map(map.width(), map.height(), map.samples(), format))) {
        // Every other sample is a valid grid too, a quarter of the size.
        const uint32_t width = map.width() / 2;
        const uint32_t height = (map.height() + 1) / 2;
        std::vector<int16_t> coarse;
        coarse.reserve(static_cast<size_t>(width) * height);
        for (uint32_t y = 0; y < height; ++y)
            for (uint32_t x = 0; x < width; ++x)
                coarse.emplace_back(map.samples()[size_t{2} * y * map.width() + 2 * x]);
        if (!m_gpu->replace_map(m_gpu->height, make_height_map(width, height, coarse, format)))
            return false;
    }
    m_gpu->max_height_km = static_cast<float>(map.max_height_m()) * 0.001f;

    // x = max height (km), y = max slope; read unfiltered by the march.
    std::vector<simd_float2> bounds;
    bounds.reserve(size_t{360} * 180);
    for (const geo::CellBounds& b : map.coarse_bounds())
        bounds.emplace_back(simd_make_float2(b.max_height_m * 0.001f, b.max_slope));
    SDL_GPUTexture* texture = m_gpu->make_filled_texture(
        SDL_GPU_TEXTUREFORMAT_R32G32_FLOAT, 360, 180,
        {reinterpret_cast<const uint8_t*>(bounds.data()), bounds.size() * sizeof(simd_float2)});
    if (texture == nullptr)
        return false;
    SDL_ReleaseGPUTexture(m_gpu->device, m_gpu->height_max);
    m_gpu->height_max = texture;
    m_gpu->have_height = true;
    return true;
}

bool Renderer::set_borders(const geo::BorderMap& map, const std::span<const simd_float3> colors)
{
    if (map.levels.empty() || map.segments.empty())
        return false;
    std::vector<simd_float4> table; // entry 0 = no country (transparent)
    table.reserve(colors.size() + 1);
    table.emplace_back(simd_make_float4(0.0f, 0.0f, 0.0f, 0.0f));
    for (const simd_float3 color : colors)
        table.emplace_back(simd_make_float4(color, 1.0f));
    std::vector<uint32_t> cells;
    cells.reserve(map.cell_starts.size() + map.cell_segments.size());
    cells.insert(cells.end(), map.cell_starts.begin(), map.cell_starts.end());
    cells.insert(cells.end(), map.cell_segments.begin(), map.cell_segments.end());
    const auto bytes = [](const auto& v) {
        return std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(v.data()), v.size() * sizeof(v[0]));
    };
    const std::array<SDL_GPUBuffer*, 4> buffers = {
        m_gpu->make_filled_buffer(bytes(map.levels)), m_gpu->make_filled_buffer(bytes(cells)),
        m_gpu->make_filled_buffer(bytes(map.segments)), m_gpu->make_filled_buffer(bytes(table))};
    if (std::any_of(buffers.begin(), buffers.end(), [](const SDL_GPUBuffer* b) { return b == nullptr; })) {
        report("country borders");
        for (SDL_GPUBuffer* buffer : buffers)
            SDL_ReleaseGPUBuffer(m_gpu->device, buffer);
        return false;
    }
    for (SDL_GPUBuffer* buffer : m_gpu->borders)
        SDL_ReleaseGPUBuffer(m_gpu->device, buffer);
    m_gpu->borders = buffers;
    m_gpu->border_level_count = static_cast<int32_t>(map.levels.size());
    m_gpu->border_lists = static_cast<int32_t>(map.cell_starts.size());
    return true;
}

void Renderer::set_label_atlas(const AlphaImage& atlas)
{
    SDL_ReleaseGPUTexture(m_gpu->device, m_gpu->label_atlas);
    m_gpu->label_atlas = m_gpu->make_filled_texture(SDL_GPU_TEXTUREFORMAT_R8_UNORM, atlas.width, atlas.height, atlas.pixels);
}

void Renderer::set_glyph_atlas(const AlphaImage& atlas)
{
    SDL_ReleaseGPUTexture(m_gpu->device, m_gpu->glyph_atlas);
    m_gpu->glyph_atlas = m_gpu->make_filled_texture(SDL_GPU_TEXTUREFORMAT_R8_UNORM, atlas.width, atlas.height, atlas.pixels);
}

void Renderer::draw_frame(const FrameParams& params, const Annotations& annotations, const FrameSize& size)
{
    m_gpu->stream();
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_gpu->device);
    if (cmd == nullptr)
        return;
    SDL_GPUTexture* target = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, m_gpu->window, &target, &width, &height) || target == nullptr ||
        size.width == 0 || size.height == 0) {
        SDL_SubmitGPUCommandBuffer(cmd); // e.g. minimized
        return;
    }
    const FrameSize actual{.width = width, .height = height, .ui_scale = size.ui_scale, .scene_scale = size.scene_scale};
    if (!m_gpu->encode(cmd, target, params, annotations, actual))
        report("frame");
    SDL_SubmitGPUCommandBuffer(cmd);
}

void Renderer::draw_ui_only()
{
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_gpu->device);
    SDL_GPUTexture* target = nullptr;
    if (cmd == nullptr)
        return;
    if (SDL_WaitAndAcquireGPUSwapchainTexture(cmd, m_gpu->window, &target, nullptr, nullptr) && target != nullptr)
        m_gpu->encode_imgui(cmd, target, SDL_GPU_LOADOP_CLEAR);
    SDL_SubmitGPUCommandBuffer(cmd);
}

bool Renderer::capture_png(const FrameParams& params, const Annotations& annotations, const FrameSize& size,
                           const std::string& path)
{
    SDL_GPUTexture* target =
        m_gpu->make_texture(m_gpu->output_format, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, size.width, size.height);
    SDL_GPUTransferBufferCreateInfo info{};
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    info.size = size.width * size.height * 4;
    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(m_gpu->device, &info);
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_gpu->device);
    bool ok = target != nullptr && transfer != nullptr && cmd != nullptr &&
              m_gpu->encode(cmd, target, params, annotations, size);
    if (ok) {
        SDL_GPUCopyPass* pass = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureRegion region{};
        region.texture = target;
        region.w = size.width;
        region.h = size.height;
        region.d = 1;
        const SDL_GPUTextureTransferInfo destination{.transfer_buffer = transfer, .offset = 0, .pixels_per_row = 0, .rows_per_layer = 0};
        SDL_DownloadFromGPUTexture(pass, &region, &destination);
        SDL_EndGPUCopyPass(pass);
    }
    if (cmd != nullptr)
        ok = SDL_SubmitGPUCommandBuffer(cmd) && ok;
    SDL_WaitForGPUIdle(m_gpu->device);
    if (ok) {
        const uint8_t* mapped = static_cast<const uint8_t*>(SDL_MapGPUTransferBuffer(m_gpu->device, transfer, false));
        ok = mapped != nullptr;
        if (ok) {
            std::vector<uint8_t> pixels(mapped, mapped + info.size);
            SDL_UnmapGPUTransferBuffer(m_gpu->device, transfer);
            for (size_t i = 0; i < pixels.size(); i += 4) {
                if (m_gpu->output_format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM)
                    std::swap(pixels[i], pixels[i + 2]);
                pixels[i + 3] = 255;
            }
            ok = stbi_write_png(path.c_str(), static_cast<int>(size.width), static_cast<int>(size.height), 4,
                                pixels.data(), static_cast<int>(size.width * 4)) != 0;
        }
    } else {
        report("capture");
    }
    SDL_ReleaseGPUTransferBuffer(m_gpu->device, transfer);
    SDL_ReleaseGPUTexture(m_gpu->device, target);
    return ok;
}

double Renderer::benchmark(const FrameParams& params, const FrameSize& size, const uint32_t frames)
{
    SDL_GPUTexture* target =
        m_gpu->make_texture(m_gpu->output_format, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, size.width, size.height);
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i <= frames && target != nullptr; ++i) {
        if (i == 1)
            start = std::chrono::steady_clock::now(); // the first frame warms up
        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_gpu->device);
        static_cast<void>(m_gpu->encode(cmd, target, params, Annotations{}, size));
        SDL_SubmitGPUCommandBuffer(cmd);
        SDL_WaitForGPUIdle(m_gpu->device);
    }
    const std::chrono::duration<double, std::milli> elapsed = std::chrono::steady_clock::now() - start;
    SDL_ReleaseGPUTexture(m_gpu->device, target);
    return frames > 0 ? elapsed.count() / frames : 0.0;
}

} // namespace render

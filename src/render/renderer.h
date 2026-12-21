#ifndef WORLD_RENDERER_RENDER_RENDERER_H
#define WORLD_RENDERER_RENDER_RENDERER_H

#include "Foundation/Foundation.hpp"
#include "Metal/Metal.hpp"
#include "QuartzCore/QuartzCore.hpp"

#include <simd/simd.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace render {

/// @brief Per-frame constants. Layout matches `SceneUniforms` in the shader.
struct SceneUniforms {
    simd_float4 cam_pos;     ///< km, Earth-fixed; w = camera altitude
    simd_float4 cam_right;   ///< w = tan(fov_x / 2)
    simd_float4 cam_up;      ///< w = tan(fov_y / 2)
    simd_float4 cam_forward; ///< w = exposure
    simd_float4 sun_dir;     ///< w = sun angular radius (rad)
    simd_float4 moon_pos;    ///< km; w = moon radius (km)
    simd_float4x4 sky_from_world;
    simd_float4 grid;        ///< x = mode, y = width px, z = height px, w = UI scale
    simd_float4 misc;        ///< x = |cam|^2 - R^2 (km^2, precise), y = night light gain
};

/// @brief Grid display mode.
enum class GridMode : int8_t {
    Unset = 0,
    Off,
    Degrees,
    DegreesMinutesSeconds,
    Size,
};

/// @brief Lowercase name of a grid mode.
constexpr std::string_view enum_to_string(const GridMode mode)
{
    switch (mode) {
    case GridMode::Unset: return "unset";
    case GridMode::Off: return "off";
    case GridMode::Degrees: return "degrees";
    case GridMode::DegreesMinutesSeconds: return "dms";
    case GridMode::Size: break;
    }
    return "size";
}

/// @brief Parses a grid mode name from enum_to_string().
constexpr std::optional<GridMode> string_to_enum(const std::string_view s)
{
    for (int8_t i = static_cast<int8_t>(GridMode::Off); i < static_cast<int8_t>(GridMode::Size); ++i) {
        if (enum_to_string(static_cast<GridMode>(i)) == s)
            return static_cast<GridMode>(i);
    }
    return std::nullopt;
}

/// @brief What the app wants drawn this frame, in the Earth-fixed world
///        frame of geo.h with distances in km.
struct FrameParams {
    simd_double3 camera_pos;
    simd_double3 camera_forward;
    simd_double3 camera_up;
    float fov_y_radians;
    simd_float3 sun_dir;    ///< toward the Sun
    simd_float3 moon_pos;   ///< Moon centre, km
    simd_float3x3 sky_from_world;
    GridMode grid;
    float exposure;
};

/// @brief A CPU-side RGBA8 image, premultiplied alpha, sRGB, top row first.
struct RgbaImage {
    uint32_t width;
    uint32_t height;
    std::vector<uint8_t> pixels;
};

/// @brief Image files the renderer needs.
struct RendererAssets {
    std::string day_texture;   ///< equirectangular Earth surface
    std::string night_texture; ///< equirectangular city lights
};

/// @brief Owns the Metal objects; ray traces the Earth, Moon, sky and
///        atmosphere in one full-screen pass and draws a text overlay.
class Renderer final {
public:
    /// @brief Creates the device, layer, pipelines, LUTs and textures.
    /// @return nullopt (with a message on stderr) if setup fails.
    [[nodiscard]] static std::optional<Renderer> create(const RendererAssets& assets);

    ~Renderer();

    Renderer(const Renderer& other) = delete;
    Renderer& operator=(const Renderer& other) = delete;

    Renderer(Renderer&& other) noexcept;
    Renderer& operator=(Renderer&& other) noexcept;

    /// @brief Replaces the day-side surface texture (e.g. on a month change).
    /// @return false (keeping the old texture) if the file cannot be loaded.
    [[nodiscard]] bool set_day_texture(const std::string& path);

    /// @brief Replaces the overlay panel image (drawn at the top-left).
    void set_overlay(const RgbaImage& image);

    /// @brief The layer to attach to a window's content view.
    [[nodiscard]] CA::MetalLayer* layer() const;

    /// @brief Draws one frame at the given drawable size (pixels). Waits for
    ///        the next drawable, so it paces to the display.
    /// @param ui_scale Backing scale factor (pixels per point).
    void draw_frame(const FrameParams& params, uint32_t width, uint32_t height, float ui_scale);

    /// @brief Renders one frame offscreen and writes it as a PNG.
    /// @return true if the file was written.
    [[nodiscard]] bool capture_png(const FrameParams& params, uint32_t width, uint32_t height, float ui_scale,
                                   const std::string& path);

    /// @brief Renders `frames` offscreen frames and returns the average GPU
    ///        time per frame in milliseconds.
    [[nodiscard]] double benchmark(const FrameParams& params, uint32_t width, uint32_t height, uint32_t frames);

private:
    Renderer(); ///< only create() builds a Renderer

    /// @brief Builds the transmittance and multiple-scattering LUTs.
    [[nodiscard]] bool build_luts(MTL::Library* library);

    /// @brief Encodes the scene and overlay into `cmd`, targeting `color`.
    void encode(MTL::CommandBuffer* cmd, MTL::Texture* color, const FrameParams& params, uint32_t width,
                uint32_t height, float ui_scale);

    NS::SharedPtr<MTL::Device> m_device;
    NS::SharedPtr<MTL::CommandQueue> m_queue;
    NS::SharedPtr<CA::MetalLayer> m_layer;
    NS::SharedPtr<MTL::RenderPipelineState> m_scene_pipeline;
    NS::SharedPtr<MTL::RenderPipelineState> m_overlay_pipeline;
    NS::SharedPtr<MTL::SamplerState> m_sampler;
    NS::SharedPtr<MTL::Texture> m_transmittance;
    NS::SharedPtr<MTL::Texture> m_multiscatter;
    NS::SharedPtr<MTL::Texture> m_day;
    NS::SharedPtr<MTL::Texture> m_night;
    NS::SharedPtr<MTL::Texture> m_overlay;
};

} // namespace render

#endif // WORLD_RENDERER_RENDER_RENDERER_H

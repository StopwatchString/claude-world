#ifndef WORLD_RENDERER_RENDER_RENDERER_H
#define WORLD_RENDERER_RENDER_RENDERER_H

#include "Foundation/Foundation.hpp"
#include "Metal/Metal.hpp"
#include "QuartzCore/QuartzCore.hpp"

#include <simd/simd.h>

#include <cstdint>
#include <optional>
#include <string>

namespace render {

/// @brief Per-frame constants. Layout matches `FrameUniforms` in the shader.
struct FrameUniforms {
    simd_float4x4 view_proj;
    simd_float4x4 inv_view_proj;
    simd_float4x4 sky_from_world; ///< Earth-fixed -> J2000 celestial rotation
    simd_float4 sun_dir;          ///< world, normalized
    simd_float4 moon_pos;         ///< world, Earth radii; w = Moon radius
    simd_float4 camera_pos;       ///< world, Earth radii
    simd_float4 grid;             ///< x = on, y = step (deg), z = sun angular radius (rad)
};

/// @brief Per-draw constants. Layout matches `ObjectUniforms` in the shader.
struct ObjectUniforms {
    simd_float4x4 model;
};

/// @brief What the app wants drawn this frame. The world frame is the
///        Earth-fixed frame of geo.h; distances are in Earth radii.
struct FrameParams {
    simd_float3 camera_pos;   ///< the camera looks at the origin
    simd_float3 camera_up;
    float fov_y_radians;
    float near_z;
    float far_z;
    simd_float3 sun_dir;      ///< toward the Sun
    simd_float3 moon_pos;     ///< Moon centre
    simd_float3x3 sky_from_world;
    bool grid_on;
    float grid_step_deg;
};

/// @brief Image files the renderer needs.
struct RendererAssets {
    std::string day_texture;   ///< equirectangular Earth surface
    std::string night_texture; ///< equirectangular city lights
};

/// @brief Owns the Metal device objects and draws the sky, Earth and Moon.
class Renderer final {
public:
    /// @brief Creates the device, layer, pipelines, meshes and textures.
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

    /// @brief The layer to attach to a window's content view.
    [[nodiscard]] CA::MetalLayer* layer() const;

    /// @brief Draws one frame at the given drawable size (pixels). Waits for
    ///        the next drawable, so it paces to the display.
    void draw_frame(const FrameParams& params, uint32_t width, uint32_t height);

    /// @brief Renders one frame offscreen and writes it as a PNG (for
    ///        checking output without a screen capture).
    /// @return true if the file was written.
    [[nodiscard]] bool capture_png(const FrameParams& params, uint32_t width, uint32_t height,
                                   const std::string& path);

private:
    Renderer(); ///< only create() builds a Renderer

    /// @brief Recreates the depth texture if the drawable size changed.
    void ensure_depth(uint32_t width, uint32_t height);

    /// @brief Encodes the sky, Earth and Moon into `cmd`, targeting `color`.
    void encode_scene(MTL::CommandBuffer* cmd, MTL::Texture* color, const FrameParams& params,
                      uint32_t width, uint32_t height);

    NS::SharedPtr<MTL::Device> m_device;
    NS::SharedPtr<MTL::CommandQueue> m_queue;
    NS::SharedPtr<CA::MetalLayer> m_layer;
    NS::SharedPtr<MTL::RenderPipelineState> m_sky_pipeline;
    NS::SharedPtr<MTL::RenderPipelineState> m_earth_pipeline;
    NS::SharedPtr<MTL::RenderPipelineState> m_moon_pipeline;
    NS::SharedPtr<MTL::DepthStencilState> m_sky_depth;
    NS::SharedPtr<MTL::DepthStencilState> m_solid_depth;
    NS::SharedPtr<MTL::SamplerState> m_sampler;
    NS::SharedPtr<MTL::Texture> m_day;
    NS::SharedPtr<MTL::Texture> m_night;
    NS::SharedPtr<MTL::Buffer> m_vertices;
    NS::SharedPtr<MTL::Buffer> m_indices;
    NS::SharedPtr<MTL::Texture> m_depth;
    uint32_t m_index_count = 0;
};

} // namespace render

#endif // WORLD_RENDERER_RENDER_RENDERER_H

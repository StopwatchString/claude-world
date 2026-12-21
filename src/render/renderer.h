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
    simd_float4x4 model;
    simd_float4 sun_dir;    ///< world space, normalized
    simd_float4 camera_pos; ///< world space
};

/// @brief What the app wants drawn this frame.
struct FrameParams {
    simd_float4x4 planet_model; ///< places the planet in the world (identity for now; GMST later)
    simd_float3 camera_pos;     ///< world space; the camera looks at the origin
    simd_float3 camera_up;      ///< world space, roughly perpendicular to camera_pos
    simd_float3 sun_dir;           ///< world space, toward the sun
    float fov_y_radians;
};

/// @brief Owns the Metal device objects and draws the sky and the sphere.
class Renderer final {
public:
    /// @brief Creates the device, layer, pipelines and sphere mesh.
    /// @return nullopt (with a message on stderr) if Metal setup fails.
    [[nodiscard]] static std::optional<Renderer> create();

    ~Renderer();

    Renderer(const Renderer& other) = delete;
    Renderer& operator=(const Renderer& other) = delete;

    Renderer(Renderer&& other) noexcept;
    Renderer& operator=(Renderer&& other) noexcept;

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

    /// @brief Encodes the sky and sphere passes into `cmd`, targeting `color`.
    void encode_scene(MTL::CommandBuffer* cmd, MTL::Texture* color, const FrameParams& params,
                      uint32_t width, uint32_t height);

    NS::SharedPtr<MTL::Device> m_device;
    NS::SharedPtr<MTL::CommandQueue> m_queue;
    NS::SharedPtr<CA::MetalLayer> m_layer;
    NS::SharedPtr<MTL::RenderPipelineState> m_sky_pipeline;
    NS::SharedPtr<MTL::RenderPipelineState> m_sphere_pipeline;
    NS::SharedPtr<MTL::DepthStencilState> m_sky_depth;
    NS::SharedPtr<MTL::DepthStencilState> m_sphere_depth;
    NS::SharedPtr<MTL::Buffer> m_vertices;
    NS::SharedPtr<MTL::Buffer> m_indices;
    NS::SharedPtr<MTL::Texture> m_depth;
    uint32_t m_index_count = 0;
};

} // namespace render

#endif // WORLD_RENDERER_RENDER_RENDERER_H

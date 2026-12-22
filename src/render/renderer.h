#ifndef WORLD_RENDERER_RENDER_RENDERER_H
#define WORLD_RENDERER_RENDER_RENDERER_H

#include "Foundation/Foundation.hpp"
#include "Metal/Metal.hpp"
#include "QuartzCore/QuartzCore.hpp"

#include "geo/borders.h"
#include "geo/elevation.h"

#include <simd/simd.h>

#include <cstdint>
#include <optional>
#include <span>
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
    simd_float4 terrain;     ///< x = height exaggeration (0 = sea-level sphere), y = top of terrain (km), z = craters, w = fish
    simd_float4 light_dir;   ///< the Sun; w = 2 for always-day lighting, else 1
    simd_float4 aim;         ///< crosshair xy (pixels), z = 1 when detached from the centre
    simd_float4 horse;       ///< horse base relative to the camera (km), w = scale (0 = none)
    simd_float4 horse_spin;  ///< xyz = rotation axis * angle (radians), w = char 0..1
};

/// @brief Most craters sent to the GPU per frame (the visible ones).
constexpr uint32_t kMaxGpuCraters = 32;

/// @brief Most fish sent to the GPU per frame.
constexpr uint32_t kMaxGpuFish = 1024;

/// @brief Per-frame constants for country borders. Layout matches
///        `BorderUniforms` in the shader.
struct BorderUniforms {
    simd_int4 origin;  ///< point below the camera: lon, lat (geo::to_angle_units); z = levels, 0 = borders off
    simd_float4 east;  ///< local axes at that point; w = line half width (pixels)
    simd_float4 north; ///< w = camera distance from the Earth's centre (km)
    simd_float4 up;    ///< w = cos(latitude)
    simd_float4 style; ///< x = reach of the tint inside a border (pixels)
};

/// @brief Reach of the label atlas' distance field around a glyph's edge.
constexpr float kLabelSpreadTexels = 12.0f;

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
    float terrain_exaggeration; ///< 0 draws the Earth as a sea-level sphere
    bool always_day;            ///< light every point from a fixed local sun; no night, no Sun disc
    simd_float2 aim_ndc;        ///< crosshair position, -1..1 (y up)
    bool aim_detached;
    /// Craters, two float4 each: (centre unit direction, radius km) and
    /// (depth km, scorch radius km, ground height at the centre km, 0).
    /// At most kMaxGpuCraters.
    std::vector<simd_float4> craters;
    float crater_rim_km;        ///< highest crater rim, added to the top of the terrain
    simd_double3 horse_pos;     ///< world position of the horse's feet (km)
    float horse_scale;          ///< 0 hides the horse
    simd_float3 horse_spin;     ///< rotation axis * angle (radians), world frame
    float horse_char;           ///< 0 pristine .. 1 burnt
    /// Fish, three float4 each: (unit direction, length km), (unit tangent
    /// toward the head, tail beat phase) and (linear albedo, koi patches 0..1).
    /// At most kMaxGpuFish.
    std::vector<simd_float4> fish;
    float time_seconds;         ///< animation clock
    bool borders;               ///< draw country borders (needs set_borders())
};

/// @brief A CPU-side RGBA8 image, premultiplied alpha, sRGB, top row first.
struct RgbaImage {
    uint32_t width;
    uint32_t height;
    std::vector<uint8_t> pixels;
};

/// @brief A CPU-side 8-bit coverage image, top row first.
struct AlphaImage {
    uint32_t width;
    uint32_t height;
    std::vector<uint8_t> pixels;
};

/// @brief One glyph to draw from the glyph atlas. Layout matches the shader.
struct GlyphQuad {
    simd_float4 rect;  ///< x, y (top-left, pixels from the screen's top-left), width, height
    simd_float4 uv;    ///< u0, v0, u1, v1 in the atlas
    simd_float4 color; ///< sRGB, straight alpha
};

/// @brief Shapes the marker pass can draw.
enum class MarkerShape : int8_t {
    Unset = 0,
    Ring,   ///< circle outline of radius `radius`
    Dashed, ///< dashed circle outline (e.g. a body hidden behind the Earth)
    Dot,    ///< filled circle
    Arrow,  ///< filled triangle pointing along `angle`
    Puff,   ///< soft smoke disc, lit from above
    Glow,   ///< additive radial glow; style.z = intensity
    Line,   ///< straight line through the centre along `angle`, `radius` to each side
    Size,
};

/// @brief Lowercase name of a marker shape.
constexpr std::string_view enum_to_string(const MarkerShape shape)
{
    switch (shape) {
    case MarkerShape::Unset: return "unset";
    case MarkerShape::Ring: return "ring";
    case MarkerShape::Dashed: return "dashed";
    case MarkerShape::Dot: return "dot";
    case MarkerShape::Arrow: return "arrow";
    case MarkerShape::Puff: return "puff";
    case MarkerShape::Glow: return "glow";
    case MarkerShape::Line: return "line";
    case MarkerShape::Size: break;
    }
    return "size";
}

/// @brief Parses a name from enum_to_string() for any enum in this
///        namespace that follows the Unset..Size convention.
template <typename E>
constexpr std::optional<E> string_to_enum(const std::string_view s)
{
    for (int8_t i = 1; i < static_cast<int8_t>(E::Size); ++i) {
        if (enum_to_string(static_cast<E>(i)) == s)
            return static_cast<E>(i);
    }
    return std::nullopt;
}

/// @brief One marker shape. Layout matches the shader.
struct MarkerQuad {
    simd_float4 geometry; ///< centre x, y (pixels), radius (pixels), angle (rad, screen-space, y down)
    simd_float4 color;    ///< sRGB, straight alpha
    simd_float4 style;    ///< x = MarkerShape, y = line width (pixels), z = glow intensity
};

/// @brief Screen-space annotations drawn over the scene each frame.
struct Annotations {
    std::vector<MarkerQuad> markers;
    std::vector<GlyphQuad> labels; ///< from the label atlas, drawn under `glyphs`
    std::vector<GlyphQuad> glyphs;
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

    /// @brief Uploads ground heights for terrain rendering.
    /// @return false if the texture cannot be created.
    [[nodiscard]] bool set_elevation(const geo::ElevationMap& map);

    /// @brief Uploads country borders.
    /// @param colors Linear RGB, one per country.
    /// @return false if the buffers cannot be created.
    [[nodiscard]] bool set_borders(const geo::BorderMap& map, std::span<const simd_float3> colors);

    /// @brief Replaces the distance-field atlas used by Annotations::labels.
    void set_label_atlas(const AlphaImage& atlas);

    /// @brief Replaces the glyph atlas used by annotation text.
    void set_glyph_atlas(const AlphaImage& atlas);

    /// @brief Replaces the overlay panel image (drawn at the top-left).
    void set_overlay(const RgbaImage& image);

    /// @brief The layer to attach to a window's content view.
    [[nodiscard]] CA::MetalLayer* layer() const;

    /// @brief Draws one frame at the given drawable size (pixels). Waits for
    ///        the next drawable, so it paces to the display.
    /// @param ui_scale Backing scale factor (pixels per point).
    void draw_frame(const FrameParams& params, const Annotations& annotations, uint32_t width, uint32_t height,
                    float ui_scale);

    /// @brief Renders one frame offscreen and writes it as a PNG.
    /// @return true if the file was written.
    [[nodiscard]] bool capture_png(const FrameParams& params, const Annotations& annotations, uint32_t width,
                                   uint32_t height, float ui_scale, const std::string& path);

    /// @brief Renders `frames` offscreen frames and returns the average GPU
    ///        time per frame in milliseconds.
    [[nodiscard]] double benchmark(const FrameParams& params, uint32_t width, uint32_t height, uint32_t frames);

private:
    Renderer(); ///< only create() builds a Renderer

    /// @brief Builds the transmittance and multiple-scattering LUTs.
    [[nodiscard]] bool build_luts(MTL::Library* library);

    /// @brief Encodes the scene, annotations and overlay into `cmd`,
    ///        targeting `color`.
    void encode(MTL::CommandBuffer* cmd, MTL::Texture* color, const FrameParams& params,
                const Annotations& annotations, uint32_t width, uint32_t height, float ui_scale);

    NS::SharedPtr<MTL::Device> m_device;
    NS::SharedPtr<MTL::CommandQueue> m_queue;
    NS::SharedPtr<CA::MetalLayer> m_layer;
    NS::SharedPtr<MTL::RenderPipelineState> m_scene_pipeline;
    NS::SharedPtr<MTL::RenderPipelineState> m_overlay_pipeline;
    NS::SharedPtr<MTL::RenderPipelineState> m_marker_pipeline;
    NS::SharedPtr<MTL::RenderPipelineState> m_glyph_pipeline;
    NS::SharedPtr<MTL::RenderPipelineState> m_label_pipeline;
    NS::SharedPtr<MTL::Texture> m_glyph_atlas;
    NS::SharedPtr<MTL::Texture> m_label_atlas;
    NS::SharedPtr<MTL::Buffer> m_border_levels;
    NS::SharedPtr<MTL::Buffer> m_border_cells;
    NS::SharedPtr<MTL::Buffer> m_border_segments;
    NS::SharedPtr<MTL::Buffer> m_border_colors; ///< entry 0 = no country (transparent)
    int32_t m_border_level_count = 0;
    NS::SharedPtr<MTL::Texture> m_height;
    NS::SharedPtr<MTL::Texture> m_height_max; ///< 1-degree dilated maxima (march acceleration)
    float m_max_height_km = 0.0f;
    NS::SharedPtr<MTL::SamplerState> m_sampler;
    NS::SharedPtr<MTL::Texture> m_transmittance;
    NS::SharedPtr<MTL::Texture> m_multiscatter;
    NS::SharedPtr<MTL::Texture> m_day;
    NS::SharedPtr<MTL::Texture> m_night;
    NS::SharedPtr<MTL::Texture> m_overlay;
};

} // namespace render

#endif // WORLD_RENDERER_RENDER_RENDERER_H

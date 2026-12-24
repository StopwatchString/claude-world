#ifndef CLAUDE_WORLD_RENDER_RENDERER_H
#define CLAUDE_WORLD_RENDER_RENDERER_H

#include "geo/borders.h"
#include "geo/elevation.h"
#include "render/world_map.h"

#include <simd/simd.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct SDL_Window;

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
    simd_float4 day_dims;    ///< map texture sizes: x = slice width, y = height, z = slices
    simd_float4 night_dims;
    simd_float4 height_dims;
};

/// @brief Most craters sent to the GPU per frame (the visible ones).
constexpr uint32_t kMaxGpuCraters = 32;

/// @brief Most fish sent to the GPU per frame.
constexpr uint32_t kMaxGpuFish = 1024;

/// @brief Per-frame constants for country borders. Layout matches
///        `BorderUniforms` in the shader.
struct BorderUniforms {
    simd_int4 origin;  ///< point below the camera: lon, lat (geo::to_angle_units); z = levels, 0 = borders off; w = where border_cells' segment lists start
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

/// @brief Size and scale of a frame.
struct FrameSize {
    uint32_t width;    ///< pixels
    uint32_t height;
    float ui_scale;    ///< pixels per point
    float scene_scale; ///< resolution of the ray-traced scene, 0..1 of the frame's; text and markers stay sharp
};

/// @brief Draws with SDL's GPU API (Direct3D 12, Vulkan or Metal): ray traces
///        the Earth, Moon, sky and atmosphere in one full-screen pass, then
///        annotations, then Dear ImGui's draw data if there is any.
class Renderer final {
public:
    /// @brief Creates the device, pipelines and atmosphere tables.
    /// @param window Window to draw to; null to only capture() and benchmark().
    ///        Must outlive the renderer.
    /// @return nullopt (with a message on stderr) if setup fails.
    [[nodiscard]] static std::optional<Renderer> create(SDL_Window* window);

    ~Renderer();

    Renderer(const Renderer& other) = delete;
    Renderer& operator=(const Renderer& other) = delete;

    Renderer(Renderer&& other) noexcept;
    Renderer& operator=(Renderer&& other) noexcept;

    /// @brief Name of the graphics API in use, e.g. "vulkan".
    [[nodiscard]] std::string_view driver() const;

    /// @brief True if color maps should be built compressed.
    [[nodiscard]] bool compressed_maps() const;

    /// @brief Hooks Dear ImGui up to this renderer. Call shutdown_imgui()
    ///        before destroying either.
    [[nodiscard]] bool init_imgui();
    void shutdown_imgui();
    void begin_imgui_frame();

    /// @brief Uploads the city lights.
    /// @return false if the texture cannot be created.
    [[nodiscard]] bool set_night_map(WorldMap&& map);

    /// @brief Replaces the day-side surface at once.
    /// @return false (keeping the old map) if the texture cannot be created.
    [[nodiscard]] bool set_day_map(WorldMap&& map);

    /// @brief Replaces the day-side surface over the next frames, a piece per
    ///        draw_frame(), so the picture does not stutter. The old map stays
    ///        until the new one is complete.
    void stream_day_map(WorldMap&& map);

    /// @brief True while stream_day_map() is still at work.
    [[nodiscard]] bool streaming() const;

    /// @brief Uploads ground heights for terrain rendering, at half the detail
    ///        if the GPU is short of memory.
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

    /// @brief Draws one frame to the window. Waits for the display, so it
    ///        paces to it.
    void draw_frame(const FrameParams& params, const Annotations& annotations, const FrameSize& size);

    /// @brief Draws a black window with only Dear ImGui on it.
    void draw_ui_only();

    /// @brief Renders one frame offscreen and writes it as a PNG.
    /// @return true if the file was written.
    [[nodiscard]] bool capture_png(const FrameParams& params, const Annotations& annotations, const FrameSize& size,
                                   const std::string& path);

    /// @brief Renders `frames` offscreen frames and returns the average time
    ///        per frame in milliseconds.
    [[nodiscard]] double benchmark(const FrameParams& params, const FrameSize& size, uint32_t frames);

private:
    struct Gpu; ///< all SDL objects

    explicit Renderer(std::unique_ptr<Gpu>&& gpu);

    std::unique_ptr<Gpu> m_gpu;
};

} // namespace render

#endif // CLAUDE_WORLD_RENDER_RENDERER_H

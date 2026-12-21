#include "app/annotations.h"
#include "app/surface_camera.h"
#include "app/window.h"
#include "astro/spk.h"
#include "astro/sun_moon.h"
#include "geo/dms.h"
#include "geo/elevation.h"
#include "geo/geo.h"
#include "input/controller_input.h"
#include "render/renderer.h"
#include "ui/glyph_atlas.h"
#include "ui/text_panel.h"

#include "Foundation/Foundation.hpp"

#include <simd/simd.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <format>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr float kFovYDegrees = 40.0f;
constexpr float kExposure = 6.0f;
constexpr double kDefaultRangeKm = 15300.0;
constexpr double kPanScreensPerSec = 0.8;   ///< right stick: fraction of the range per second
constexpr double kHeadingDegPerSec = 90.0;  ///< left stick x
constexpr double kTiltDegPerSec = 45.0;     ///< left stick y
constexpr double kZoomPerSecond = 1.6;      ///< log-scale rate at full trigger
constexpr double kTickGroundFraction = 0.02; ///< one pad detent ~ 2% of the range
constexpr double kKmPerDegree = 111.195;
constexpr double kPanelRefreshSeconds = 0.1;
constexpr float kPanelMarginPoints = 12.0f; ///< matches the renderer's overlay margin
constexpr std::string_view kEphemerisPath = "assets/de440s.bsp";
constexpr std::string_view kElevationPath = "assets/etopo1_ice_g_i2.bin";
/// @brief Terrain exaggeration cycle for the View button (0 = sea-level sphere).
constexpr double kTerrainLevels[] = {1.0, 2.0, 5.0, 10.0, 0.0};

/// @brief Time per left-trackpad detent, selected with the D-pad.
struct TimeStep {
    std::chrono::seconds size;
    std::string_view label;
};
constexpr TimeStep kTimeSteps[] = {
    {std::chrono::seconds(60), "1 min"},       {std::chrono::seconds(600), "10 min"},
    {std::chrono::seconds(3600), "1 hour"},    {std::chrono::seconds(6 * 3600), "6 hours"},
    {std::chrono::seconds(86400), "1 day"},    {std::chrono::seconds(7 * 86400), "1 week"},
    {std::chrono::seconds(30 * 86400), "30 days"},
};
constexpr int32_t kTimeStepCount = static_cast<int32_t>(std::size(kTimeSteps));
constexpr int32_t kDefaultTimeStep = 1;

/// @brief Command-line options.
struct Options {
    std::optional<std::string> capture_path;
    bool bench;
    std::optional<std::chrono::system_clock::time_point> utc;
    std::optional<app::SurfaceCamera> camera;
    render::GridMode grid;
    bool help;
    bool labels;
    bool sky_markers;
    double terrain; ///< exaggeration, 0 = off
};

/// @brief Parses "YYYY-MM-DDTHH:MM:SSZ" as UTC.
std::optional<std::chrono::system_clock::time_point> parse_utc(const std::string& text)
{
    std::tm tm{};
    if (std::sscanf(text.c_str(), "%d-%d-%dT%d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour,
                    &tm.tm_min, &tm.tm_sec) != 6)
        return std::nullopt;
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    return std::chrono::system_clock::from_time_t(timegm(&tm));
}

/// @brief Parses: [--capture out.png] [--utc ISO] [--view lat lon range_km heading tilt]
///        [--grid off|degrees|dms] [--no-help] [--no-labels] [--no-markers]
///        [--terrain exaggeration].
std::optional<Options> parse_options(const int argc, const char* const argv[])
{
    Options options{.capture_path = std::nullopt,
                    .bench = false,
                    .utc = std::nullopt,
                    .camera = std::nullopt,
                    .grid = render::GridMode::Off,
                    .help = true,
                    .labels = true,
                    .sky_markers = true,
                    .terrain = 1.0};
    for (int32_t i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--capture" && i + 1 < argc) {
            options.capture_path = argv[++i];
        } else if (arg == "--utc" && i + 1 < argc) {
            options.utc = parse_utc(argv[++i]);
            if (!options.utc)
                return std::nullopt;
        } else if (arg == "--view" && i + 5 < argc) {
            options.camera = app::SurfaceCamera{
                .focus = {.lat_deg = std::strtod(argv[i + 1], nullptr), .lon_deg = std::strtod(argv[i + 2], nullptr)},
                .heading_deg = std::strtod(argv[i + 4], nullptr),
                .tilt_deg = std::strtod(argv[i + 5], nullptr),
                .range_km = std::strtod(argv[i + 3], nullptr),
                .focus_ground_km = 0.0,
            };
            i += 5;
        } else if (arg == "--grid" && i + 1 < argc) {
            const std::optional<render::GridMode> mode = render::string_to_enum<render::GridMode>(argv[++i]);
            if (!mode)
                return std::nullopt;
            options.grid = *mode;
        } else if (arg == "--bench") {
            options.bench = true;
        } else if (arg == "--no-help") {
            options.help = false;
        } else if (arg == "--no-labels") {
            options.labels = false;
        } else if (arg == "--no-markers") {
            options.sky_markers = false;
        } else if (arg == "--terrain" && i + 1 < argc) {
            options.terrain = std::max(std::strtod(argv[++i], nullptr), 0.0);
        } else {
            return std::nullopt;
        }
    }
    return options;
}

/// @brief Formats a UTC instant as "YYYY-MM-DD HH:MM:SS UTC".
std::string format_utc(const std::chrono::system_clock::time_point utc)
{
    return std::format("{:%Y-%m-%d %H:%M:%S} UTC", std::chrono::floor<std::chrono::seconds>(utc));
}

/// @brief Formats an offset from live time, e.g. "live" or "+2d 03:10".
std::string format_offset(const std::chrono::system_clock::duration offset)
{
    const int64_t total = std::chrono::duration_cast<std::chrono::seconds>(offset).count();
    if (std::llabs(total) < 30)
        return "live";
    const int64_t minutes = std::llabs(total) / 60;
    const int64_t days = minutes / 1440;
    const std::string sign = total < 0 ? "-" : "+";
    if (days > 0)
        return std::format("{}{}d {:02d}:{:02d}", sign, days, (minutes / 60) % 24, minutes % 60);
    return std::format("{}{:02d}:{:02d}", sign, minutes / 60, minutes % 60);
}

/// @brief Formats a distance with sensible units.
std::string format_km(const double km)
{
    if (km < 1.0)
        return std::format("{:.0f} m", km * 1000.0);
    if (km < 100.0)
        return std::format("{:.2f} km", km);
    return std::format("{:.0f} km", km);
}

/// @brief The day texture for the UTC month (Blue Marble is monthly),
///        preferring the 21600x10800 version when it has been downloaded.
std::string day_texture_for(const std::chrono::system_clock::time_point utc)
{
    const std::chrono::year_month_day ymd{std::chrono::floor<std::chrono::days>(utc)};
    const uint32_t month = static_cast<uint32_t>(ymd.month());
    const std::string hires = std::format("assets/earth_day_{:02d}_hires.jpg", month);
    if (std::filesystem::exists(hires))
        return hires;
    return std::format("assets/earth_day_{:02d}.jpg", month);
}

/// @brief Next grid mode in the Y-button cycle.
render::GridMode next_grid(const render::GridMode mode)
{
    switch (mode) {
    case render::GridMode::Off: return render::GridMode::Degrees;
    case render::GridMode::Degrees: return render::GridMode::DegreesMinutesSeconds;
    case render::GridMode::DegreesMinutesSeconds:
    case render::GridMode::Unset:
    case render::GridMode::Size: break;
    }
    return render::GridMode::Off;
}

/// @brief Angle per right-trackpad detent at the current zoom.
double tick_step_deg(const app::SurfaceCamera& camera)
{
    return geo::nice_step(camera.range_km * kTickGroundFraction / kKmPerDegree);
}

/// @brief Builds the frame description from the camera and the sky state.
render::FrameParams make_frame_params(const app::SurfaceCamera& camera, const astro::SunMoon& sky,
                                      const render::GridMode grid, const app::Terrain& terrain)
{
    const app::CameraPose p = app::pose(camera);
    const simd_double3 sun = simd_normalize(sky.sun_km);
    const simd_double3x3 to_sky = simd_transpose(sky.celestial_to_world);
    simd_float3x3 sky_from_world;
    for (int32_t c = 0; c < 3; ++c)
        sky_from_world.columns[c] = simd_make_float3(static_cast<float>(to_sky.columns[c].x),
                                                     static_cast<float>(to_sky.columns[c].y),
                                                     static_cast<float>(to_sky.columns[c].z));
    return render::FrameParams{
        .camera_pos = p.position,
        .camera_forward = p.forward,
        .camera_up = p.up,
        .fov_y_radians = static_cast<float>(geo::to_radians(kFovYDegrees)),
        .sun_dir = simd_make_float3(static_cast<float>(sun.x), static_cast<float>(sun.y), static_cast<float>(sun.z)),
        .moon_pos = simd_make_float3(static_cast<float>(sky.moon_km.x), static_cast<float>(sky.moon_km.y),
                                     static_cast<float>(sky.moon_km.z)),
        .sky_from_world = sky_from_world,
        .grid = grid,
        .exposure = kExposure,
        .terrain_exaggeration = terrain.map != nullptr ? static_cast<float>(terrain.exaggeration) : 0.0f,
    };
}

/// @brief Everything the on-screen panel shows.
struct PanelState {
    std::chrono::system_clock::time_point utc;
    std::chrono::system_clock::duration offset;
    std::string_view time_step;
    app::SurfaceCamera camera;
    render::GridMode grid;
    bool connected;
    uint32_t ticks_across_pad;
    double fps;
    geo::LatLon subsolar;
    geo::LatLon sublunar;
    bool help;
    bool labels;
    bool sky_markers;
    double terrain;        ///< exaggeration, 0 = off
    bool have_terrain;     ///< elevation data loaded
    double clearance_km;   ///< camera height above the ground below it
};

/// @brief Builds the on-screen panel text.
std::vector<ui::PanelLine> panel_lines(const PanelState& s)
{
    const simd_float3 title = simd_make_float3(1.0f, 0.78f, 0.35f);
    const simd_float3 text = simd_make_float3(0.92f, 0.94f, 0.97f);
    const simd_float3 dim = simd_make_float3(0.62f, 0.66f, 0.72f);
    const std::string_view grid = s.grid == render::GridMode::DegreesMinutesSeconds ? "degrees + minutes + seconds"
                                                                                    : render::enum_to_string(s.grid);
    const double tick = tick_step_deg(s.camera);

    std::vector<ui::PanelLine> lines;
    lines.reserve(32);
    lines.emplace_back(ui::PanelLine{"WORLD RENDERER", title, true});
    lines.emplace_back(ui::PanelLine{std::format("Time    {}  ({})", format_utc(s.utc), format_offset(s.offset)), text, false});
    lines.emplace_back(ui::PanelLine{std::format("Focus   {}  {}", geo::format_dms(s.camera.focus.lat_deg, true),
                                                 geo::format_dms(s.camera.focus.lon_deg, false)),
                                     text, false});
    lines.emplace_back(ui::PanelLine{std::format("Range   {}   camera {} above ground", format_km(s.camera.range_km),
                                                 format_km(s.clearance_km)),
                                     text, false});
    const std::string relief = !s.have_terrain    ? std::string("no elevation data (scripts/fetch-assets.sh)")
                               : s.terrain <= 0.0 ? std::string("off (sea-level sphere)")
                                                  : std::format("{:g}x", s.terrain);
    lines.emplace_back(ui::PanelLine{std::format("Terrain {}   ground {:.0f} m", relief,
                                                 s.camera.focus_ground_km * 1000.0 / std::max(s.terrain, 1.0)),
                                     text, false});
    lines.emplace_back(ui::PanelLine{std::format("View    heading {:.0f}°  tilt {:.0f}°", s.camera.heading_deg,
                                                 s.camera.tilt_deg),
                                     text, false});
    lines.emplace_back(ui::PanelLine{std::format("Steps   pad tick {} (≈{})   time {}", geo::format_step(tick),
                                                 format_km(tick * kKmPerDegree), s.time_step),
                                     text, false});
    lines.emplace_back(ui::PanelLine{std::format("Grid    {}   labels {}", grid, s.labels ? "on" : "off"), text,
                                     false});
    lines.emplace_back(ui::PanelLine{std::format("Sky     Sun/Moon highlights {}   pad {} ticks", 
                                                 s.sky_markers ? "on" : "off", s.ticks_across_pad),
                                     text, false});
    lines.emplace_back(ui::PanelLine{std::format("Sun ☉   {}  {}", geo::format_dms(s.subsolar.lat_deg, true),
                                                 geo::format_dms(s.subsolar.lon_deg, false)),
                                     dim, false});
    lines.emplace_back(ui::PanelLine{std::format("Moon ☾  {}  {}", geo::format_dms(s.sublunar.lat_deg, true),
                                                 geo::format_dms(s.sublunar.lon_deg, false)),
                                     dim, false});
    lines.emplace_back(ui::PanelLine{std::format("Status  controller {}   {:.0f} fps",
                                                 s.connected ? "connected" : "not found", s.fps),
                                     dim, false});
    if (!s.help) {
        lines.emplace_back(ui::PanelLine{"Menu ≡  show controls", dim, false});
        return lines;
    }
    lines.emplace_back(ui::PanelLine{"", text, false});
    lines.emplace_back(ui::PanelLine{"CONTROLS", title, true});
    lines.emplace_back(ui::PanelLine{"R stick / R pad   pan the focus (pad: 1 tick = 1 step)", text, false});
    lines.emplace_back(ui::PanelLine{"L stick           orbit focus: ←→ heading, ↑↓ tilt", text, false});
    lines.emplace_back(ui::PanelLine{"Triggers          zoom: R in, L out", text, false});
    lines.emplace_back(ui::PanelLine{"L pad ←→          time; D-pad ←→ time step", text, false});
    lines.emplace_back(ui::PanelLine{"D-pad ↑↓          pad sensitivity", text, false});
    lines.emplace_back(ui::PanelLine{"Y   grid  off → degrees → + minutes + seconds", text, false});
    lines.emplace_back(ui::PanelLine{"X   north up, look straight down", text, false});
    lines.emplace_back(ui::PanelLine{"LB  Sun/Moon highlights   RB  grid labels", text, false});
    lines.emplace_back(ui::PanelLine{"View  terrain relief 1x → 2x → 5x → 10x → off", text, false});
    lines.emplace_back(ui::PanelLine{"A   reset view      B   back to live time", text, false});
    lines.emplace_back(ui::PanelLine{"≡   hide this help  Esc quit", text, false});
    lines.emplace_back(ui::PanelLine{"Grid colors: degrees white, minutes cyan, seconds pink, 0° gold", dim, false});
    return lines;
}

/// @brief What to annotate, keeping labels clear of the panel.
app::AnnotationSettings annotation_settings(const app::SurfaceCamera& camera, const app::Terrain& terrain,
                                            const PanelState& panel, const render::RgbaImage& panel_image,
                                            const app::Viewport& viewport)
{
    const float margin = kPanelMarginPoints * viewport.scale;
    std::vector<app::ScreenRect> reserved;
    reserved.reserve(1);
    reserved.emplace_back(app::ScreenRect{
        .x0 = 0.0f,
        .y0 = 0.0f,
        .x1 = margin + static_cast<float>(panel_image.width),
        .y1 = margin + static_cast<float>(panel_image.height),
    });
    return app::AnnotationSettings{
        .grid_labels = panel.labels,
        .sky_markers = panel.sky_markers,
        .focus = camera.focus,
        .terrain = terrain,
        .reserved = std::move(reserved),
    };
}

} // namespace

int main(const int argc, const char* const argv[])
{
    NS::SharedPtr<NS::AutoreleasePool> startup_pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());

    const std::optional<Options> options = parse_options(argc, argv);
    if (!options) {
        std::cerr << "usage: world-renderer [--capture out.png] [--utc YYYY-MM-DDTHH:MM:SSZ] "
                     "[--view lat lon range_km heading_deg tilt_deg] [--grid off|degrees|dms] [--no-help] "
                     "[--no-labels] [--no-markers] [--terrain 0|1|2|5|10]\n";
        return 2;
    }

    const std::optional<astro::SpkFile> ephemeris = astro::SpkFile::open(std::string(kEphemerisPath));
    if (!ephemeris)
        return 1;
    const std::chrono::system_clock::time_point start_utc = options->utc.value_or(std::chrono::system_clock::now());
    std::optional<astro::SunMoon> sky = astro::sun_moon(*ephemeris, start_utc);
    if (!sky) {
        std::cerr << std::format("ephemeris does not cover {}\n", format_utc(start_utc));
        return 1;
    }

    std::string day_texture = day_texture_for(start_utc);
    std::optional<render::Renderer> renderer = render::Renderer::create(render::RendererAssets{
        .day_texture = day_texture,
        .night_texture = "assets/earth_night.jpg",
    });
    if (!renderer)
        return 1;

    // Ground heights are optional: without them the Earth is a sea-level sphere.
    const std::optional<geo::ElevationMap> elevation = geo::ElevationMap::load_etopo1(std::string(kElevationPath));
    if (elevation && !renderer->set_elevation(*elevation))
        return 1;
    app::Terrain terrain{.map = elevation ? &*elevation : nullptr, .exaggeration = options->terrain};

    // Start above the sub-solar longitude so the first view is in daylight.
    const geo::LatLon subsolar = geo::from_vector(sky->sun_km);
    const app::SurfaceCamera initial = app::constrain(options->camera.value_or(app::SurfaceCamera{
        .focus = {.lat_deg = 20.0, .lon_deg = subsolar.lon_deg},
        .heading_deg = 0.0,
        .tilt_deg = 0.0,
        .range_km = kDefaultRangeKm,
        .focus_ground_km = 0.0,
    }), terrain);

    input::ControllerInput input;
    PanelState panel{
        .utc = start_utc,
        .offset = std::chrono::system_clock::duration::zero(),
        .time_step = kTimeSteps[kDefaultTimeStep].label,
        .camera = initial,
        .grid = options->grid,
        .connected = false,
        .ticks_across_pad = input.ticks_across_pad(),
        .fps = 0.0,
        .subsolar = subsolar,
        .sublunar = geo::from_vector(sky->moon_km),
        .help = options->help,
        .labels = options->labels,
        .sky_markers = options->sky_markers,
        .terrain = options->terrain,
        .have_terrain = elevation.has_value(),
        .clearance_km = app::camera_clearance_km(initial, terrain),
    };

    if (options->bench) {
        const double ms = renderer->benchmark(make_frame_params(initial, *sky, options->grid, terrain), 2560, 1600, 120);
        std::cout << std::format("GPU time at 2560x1600: {:.2f} ms/frame\n", ms);
        return 0;
    }

    if (options->capture_path) {
        const float scale = 2.0f;
        const app::Viewport viewport{.width = 2560, .height = 1600, .scale = scale};
        const render::RgbaImage panel_image = ui::render_panel(panel_lines(panel), scale);
        const ui::GlyphAtlas atlas = ui::build_glyph_atlas(scale);
        renderer->set_overlay(panel_image);
        renderer->set_glyph_atlas(atlas.image);
        const render::FrameParams frame = make_frame_params(initial, *sky, options->grid, terrain);
        const render::Annotations notes = app::build_annotations(
            frame, viewport, annotation_settings(initial, terrain, panel, panel_image, viewport), atlas);
        const bool ok =
            renderer->capture_png(frame, notes, viewport.width, viewport.height, scale, *options->capture_path);
        std::cout << std::format("capture {}: {}\n", *options->capture_path, ok ? "written" : "FAILED");
        return ok ? 0 : 1;
    }

    std::optional<app::Window> window = app::Window::create("World Renderer", 1280, 800, renderer->layer());
    if (!window) {
        std::cerr << "main: failed to create window\n";
        return 1;
    }

    app::SurfaceCamera camera = initial;
    render::GridMode grid = options->grid;
    bool help = options->help;
    bool labels = options->labels;
    bool sky_markers = options->sky_markers;
    ui::GlyphAtlas atlas{};
    render::RgbaImage panel_image{};
    // Displayed time = wall clock + offset. --utc and the left trackpad move
    // the offset; B (live) zeroes it. The clock always keeps running.
    std::chrono::system_clock::duration clock_offset = start_utc - std::chrono::system_clock::now();
    int32_t time_step = kDefaultTimeStep;
    std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
    double panel_timer = kPanelRefreshSeconds;
    double fps_timer = 0.0;
    uint32_t frames = 0;
    double fps = 0.0;

    while (!window->should_close()) {
        NS::SharedPtr<NS::AutoreleasePool> pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
        window->poll_events();

        const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
        const double dt = std::chrono::duration<double>(now - last).count();
        last = now;

        const input::FrameInput in = input.update(static_cast<float>(dt));
        time_step = std::clamp(time_step + in.time_scale_change, 0, kTimeStepCount - 1);
        if (in.live_time)
            clock_offset = std::chrono::system_clock::duration::zero();
        clock_offset += kTimeSteps[time_step].size * in.time_steps;
        if (in.cycle_grid)
            grid = next_grid(grid);
        if (in.toggle_help)
            help = !help;
        if (in.toggle_grid_labels)
            labels = !labels;
        if (in.toggle_sky_markers)
            sky_markers = !sky_markers;
        if (in.cycle_terrain && elevation) {
            const size_t count = std::size(kTerrainLevels);
            size_t next = 0;
            for (size_t i = 0; i < count; ++i)
                if (kTerrainLevels[i] == terrain.exaggeration)
                    next = (i + 1) % count;
            terrain.exaggeration = kTerrainLevels[next];
        }

        // Camera. Grab semantics: pushing right/up moves the ground right/up,
        // so the focus moves left/down.
        if (in.reset)
            camera = initial;
        if (in.level_view) {
            camera.heading_deg = 0.0;
            camera.tilt_deg = 0.0;
        }
        const double pan = camera.range_km * kPanScreensPerSec * dt;
        camera = app::pan_km(camera, -in.stick.x * pan, -in.stick.y * pan);
        camera = app::step_grid(camera, -in.pad_steps_x, -in.pad_steps_y, tick_step_deg(camera));
        camera.heading_deg -= in.left_stick.x * kHeadingDegPerSec * dt;
        camera.tilt_deg += in.left_stick.y * kTiltDegPerSec * dt;
        camera.range_km *= std::exp(-in.zoom * kZoomPerSecond * dt);
        camera = app::constrain(camera, terrain);

        const std::chrono::system_clock::time_point utc = std::chrono::system_clock::now() + clock_offset;
        if (std::optional<astro::SunMoon> current = astro::sun_moon(*ephemeris, utc))
            sky = current;
        if (const std::string wanted = day_texture_for(utc); wanted != day_texture) {
            if (renderer->set_day_texture(wanted))
                day_texture = wanted;
        }

        const app::PixelSize size = window->pixel_size();
        const float scale = window->backing_scale();

        ++frames;
        fps_timer += dt;
        if (fps_timer >= 0.5) {
            fps = frames / fps_timer;
            frames = 0;
            fps_timer = 0.0;
        }
        panel_timer += dt;
        if (panel_timer >= kPanelRefreshSeconds) {
            panel_timer = 0.0;
            panel = PanelState{
                .utc = utc,
                .offset = clock_offset,
                .time_step = kTimeSteps[time_step].label,
                .camera = camera,
                .grid = grid,
                .connected = input.connected(),
                .ticks_across_pad = input.ticks_across_pad(),
                .fps = fps,
                .subsolar = geo::from_vector(sky->sun_km),
                .sublunar = geo::from_vector(sky->moon_km),
                .help = help,
                .labels = labels,
                .sky_markers = sky_markers,
                .terrain = terrain.exaggeration,
                .have_terrain = elevation.has_value(),
                .clearance_km = app::camera_clearance_km(camera, terrain),
            };
            panel_image = ui::render_panel(panel_lines(panel), scale);
            renderer->set_overlay(panel_image);
        }
        if (atlas.scale != scale) {
            atlas = ui::build_glyph_atlas(scale);
            renderer->set_glyph_atlas(atlas.image);
        }

        const app::Viewport viewport{.width = size.width, .height = size.height, .scale = scale};
        const render::FrameParams frame = make_frame_params(camera, *sky, grid, terrain);
        const render::Annotations notes =
            app::build_annotations(frame, viewport, annotation_settings(camera, terrain, panel, panel_image, viewport), atlas);
        renderer->draw_frame(frame, notes, size.width, size.height, scale);
    }
    return 0;
}

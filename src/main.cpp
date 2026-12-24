#include "app/annotations.h"
#include "app/blasts.h"
#include "app/countries.h"
#include "app/day_maps.h"
#include "app/fish.h"
#include "app/horse.h"
#include "app/render_scale.h"
#include "app/surface_camera.h"
#include "app/window.h"
#include "assets/assets.h"
#include "astro/spk.h"
#include "astro/sun_moon.h"
#include "geo/dms.h"
#include "geo/elevation.h"
#include "geo/geo.h"
#include "input/input.h"
#include "render/renderer.h"
#include "ui/glyph_atlas.h"
#include "ui/overlay.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <simd/simd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <iostream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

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
constexpr double kWheelZoom = 0.16; ///< log-scale zoom per mouse wheel notch
// Power: a still picture is redrawn only often enough for the clock and the sky.
constexpr double kSettleSeconds = 0.5;       ///< full rate for this long after the last change
constexpr double kIdleRedrawSeconds = 0.25;  ///< redraw interval of a still picture
constexpr double kHorseIdleKm = 0.5;         ///< its breathing is visible from closer than this
constexpr std::chrono::milliseconds kIdlePoll{8}; ///< input poll interval while nothing is drawn
/// @brief Terrain exaggeration cycle (0 = sea-level sphere).
constexpr double kTerrainLevels[] = {1.0, 2.0, 5.0, 10.0, 0.0};
constexpr double kAimSpeed = 1.2;        ///< crosshair, screen halves per second at full stick
constexpr float kHorseScale = 1.5f;      ///< the North Pole horse, ~4 m tall
constexpr size_t kMaxEdits = 500;

/// @brief What the on-screen panel shows, cycled with the Menu button or H.
enum class PanelMode : int8_t {
    Unset = 0,
    Full,   ///< status and a picture of the controls
    Status, ///< status only
    Hidden,
    Size,
};

/// @brief Next panel mode in the Menu-button cycle.
constexpr PanelMode next_panel(const PanelMode mode)
{
    return mode == PanelMode::Full     ? PanelMode::Status
           : mode == PanelMode::Status ? PanelMode::Hidden
                                       : PanelMode::Full;
}

/// @brief Everything loaded at startup.
struct WorldData {
    std::optional<astro::SpkFile> ephemeris;
    std::optional<geo::ElevationMap> elevation; ///< optional: without it the Earth is a sea-level sphere
    std::optional<app::Countries> countries;    ///< optional too
    std::optional<render::WorldMap> day;
    std::optional<render::WorldMap> night;
    std::vector<app::FishLoop> fish;
};

/// @brief Per-frame scene state beyond the camera and the sky.
struct SceneExtras {
    bool always_day;
    simd_float2 aim_ndc;
    bool aim_detached;
    bool borders;     ///< country borders and names
    double now_s;     ///< app clock
    std::span<const app::FishLoop> fish;
    double shake_rad; ///< camera shake amplitude this frame
};

/// @brief Everything that changes the picture other than the passing of time.
struct ViewState {
    app::SurfaceCamera camera;
    std::chrono::system_clock::duration clock_offset;
    simd_double3 horse_pos;
    simd_float2 aim_ndc;
    app::PixelSize size;
    float exaggeration;
    size_t edits_applied;
    int32_t time_step;
    uint32_t ticks_across_pad;
    uint32_t input_revision; ///< for the pictures of the controls
    render::GridMode grid;
    PanelMode panel;
    bool labels;
    bool sky_markers;
    bool borders;
    bool always_day;
    bool aim_detached;
    bool north_lock;
    bool visible;
};

/// @brief True if both states show the same picture.
bool same_view(const ViewState& a, const ViewState& b)
{
    return a.camera.focus.lat_deg == b.camera.focus.lat_deg && a.camera.focus.lon_deg == b.camera.focus.lon_deg &&
           a.camera.heading_deg == b.camera.heading_deg && a.camera.tilt_deg == b.camera.tilt_deg &&
           a.camera.range_km == b.camera.range_km && a.camera.focus_ground_km == b.camera.focus_ground_km &&
           a.clock_offset == b.clock_offset && simd_equal(a.horse_pos, b.horse_pos) &&
           simd_equal(a.aim_ndc, b.aim_ndc) && a.size.width == b.size.width && a.size.height == b.size.height &&
           a.exaggeration == b.exaggeration && a.edits_applied == b.edits_applied && a.time_step == b.time_step &&
           a.ticks_across_pad == b.ticks_across_pad && a.grid == b.grid && a.panel == b.panel &&
           a.labels == b.labels && a.sky_markers == b.sky_markers && a.borders == b.borders &&
           a.always_day == b.always_day && a.aim_detached == b.aim_detached && a.north_lock == b.north_lock &&
           a.input_revision == b.input_revision && a.visible == b.visible;
}

/// @brief Time per step, cycled with "time step size".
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
    PanelMode panel;
    bool labels;
    bool sky_markers;
    double terrain; ///< exaggeration, 0 = off
    bool borders;
    bool always_day;
    simd_float2 aim;                  ///< --aim: crosshair position (NDC)
    std::optional<app::Weapon> fire;  ///< --fire: set one off at the crosshair (capture)
    double blast_age;                 ///< --blast-age: seconds after the blast to capture
    input::Device controls;           ///< --controls: whose controls to show; Unset = the device in use
    bool shifted;                     ///< --shifted: capture them as if LB was held
    float render_scale;               ///< --render-scale: fixed scene resolution; 0 = automatic
};

/// @brief Parses "YYYY-MM-DDTHH:MM:SSZ" as UTC.
std::optional<std::chrono::system_clock::time_point> parse_utc(const std::string& text)
{
    int year = 0;
    unsigned month = 0;
    unsigned day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;
    if (std::sscanf(text.c_str(), "%d-%u-%uT%d:%d:%d", &year, &month, &day, &hour, &minute, &second) != 6)
        return std::nullopt;
    const std::chrono::year_month_day date{std::chrono::year(year), std::chrono::month(month), std::chrono::day(day)};
    if (!date.ok())
        return std::nullopt;
    return std::chrono::sys_days(date) + std::chrono::hours(hour) + std::chrono::minutes(minute) +
           std::chrono::seconds(second);
}

/// @brief Parses the command line (see usage()).
std::optional<Options> parse_options(const int argc, const char* const argv[])
{
    Options options{.capture_path = std::nullopt,
                    .bench = false,
                    .utc = std::nullopt,
                    .camera = std::nullopt,
                    .grid = render::GridMode::Off,
                    .panel = PanelMode::Full,
                    .labels = true,
                    .sky_markers = true,
                    .terrain = 1.0,
                    .borders = false,
                    .always_day = false,
                    .aim = simd_make_float2(0.0f, 0.0f),
                    .fire = std::nullopt,
                    .blast_age = 0.4,
                    .controls = input::Device::Unset,
                    .shifted = false,
                    .render_scale = 0.0f};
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
            options.panel = PanelMode::Status;
        } else if (arg == "--no-panel") {
            options.panel = PanelMode::Hidden;
        } else if (arg == "--no-labels") {
            options.labels = false;
        } else if (arg == "--no-markers") {
            options.sky_markers = false;
        } else if (arg == "--borders") {
            options.borders = true;
        } else if (arg == "--always-day") {
            options.always_day = true;
        } else if (arg == "--aim" && i + 2 < argc) {
            options.aim = simd_make_float2(static_cast<float>(std::strtod(argv[i + 1], nullptr)),
                                           static_cast<float>(std::strtod(argv[i + 2], nullptr)));
            i += 2;
        } else if (arg == "--fire" && i + 1 < argc) {
            options.fire = render::string_to_enum<app::Weapon>(argv[++i]);
            if (!options.fire)
                return std::nullopt;
        } else if (arg == "--blast-age" && i + 1 < argc) {
            options.blast_age = std::strtod(argv[++i], nullptr);
        } else if (arg == "--controls" && i + 1 < argc) {
            const std::optional<input::Device> device = input::string_to_device(argv[++i]);
            if (!device)
                return std::nullopt;
            options.controls = *device;
        } else if (arg == "--shifted") {
            options.shifted = true;
        } else if (arg == "--render-scale" && i + 1 < argc) {
            options.render_scale = std::clamp(static_cast<float>(std::strtod(argv[++i], nullptr)), 0.1f, 1.0f);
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

/// @brief The UTC month, 1..12 (Blue Marble is monthly).
uint32_t month_of(const std::chrono::system_clock::time_point utc)
{
    const std::chrono::year_month_day ymd{std::chrono::floor<std::chrono::days>(utc)};
    return static_cast<uint32_t>(ymd.month());
}

/// @brief Next grid mode in the cycle.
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
                                      const render::GridMode grid, const app::Terrain& terrain,
                                      const SceneExtras& extras)
{
    app::CameraPose p = app::pose(camera);
    if (extras.shake_rad > 0.0) {
        // Jitter the view direction (explosion shock).
        const simd_double3 right = simd_normalize(simd_cross(p.forward, p.up));
        const double a = extras.shake_rad;
        p.forward = simd_normalize(p.forward + right * (a * std::sin(extras.now_s * 53.1)) +
                                   p.up * (a * std::sin(extras.now_s * 61.7 + 1.0)));
        p.up = simd_normalize(simd_cross(right, p.forward));
    }

    const app::HorseState horse = app::horse_state(terrain, extras.now_s, kHorseScale);

    // Craters for the GPU: the nearest ones, bowls growing in after the blast.
    const app::Terrain bare{.map = terrain.map, .exaggeration = terrain.exaggeration, .craters = {}};
    std::vector<const app::Crater*> nearest;
    nearest.reserve(terrain.craters.size());
    for (const app::Crater& c : terrain.craters)
        nearest.emplace_back(&c);
    std::sort(nearest.begin(), nearest.end(), [&](const app::Crater* a, const app::Crater* b) {
        return simd_distance(a->dir * app::kEarthRadiusKm, p.position) <
               simd_distance(b->dir * app::kEarthRadiusKm, p.position);
    });
    std::vector<simd_float4> craters;
    craters.reserve(2 * render::kMaxGpuCraters);
    float rim_km = 0.0f;
    for (size_t i = 0; i < nearest.size() && i < render::kMaxGpuCraters; ++i) {
        const app::Crater& c = *nearest[i];
        const double grow = std::clamp((extras.now_s - c.created_s) / std::max(c.grow_s, 1e-3), 0.0, 1.0);
        const double depth = c.depth_km * grow * grow * (3.0 - 2.0 * grow);
        craters.emplace_back(simd_make_float4(static_cast<float>(c.dir.x), static_cast<float>(c.dir.y),
                                              static_cast<float>(c.dir.z), static_cast<float>(c.radius_km)));
        craters.emplace_back(simd_make_float4(static_cast<float>(depth), static_cast<float>(c.scorch_km),
                                              static_cast<float>(app::ground_km(bare, geo::from_vector(c.dir))),
                                              0.0f));
        rim_km = std::max(rim_km, static_cast<float>(0.2 * depth));
    }
    std::vector<simd_float4> fish;
    fish.reserve(3 * extras.fish.size());
    for (const app::Fish& f : app::school_of_fish(extras.fish, extras.now_s)) {
        if (!app::fish_above_horizon(f, p.position))
            continue;
        fish.emplace_back(simd_make_float4(static_cast<float>(f.dir.x), static_cast<float>(f.dir.y),
                                           static_cast<float>(f.dir.z), static_cast<float>(f.length_km)));
        fish.emplace_back(simd_make_float4(static_cast<float>(f.forward.x), static_cast<float>(f.forward.y),
                                           static_cast<float>(f.forward.z), static_cast<float>(f.beat_rad)));
        fish.emplace_back(simd_make_float4(f.color, f.patches));
    }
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
        .always_day = extras.always_day,
        .aim_ndc = extras.aim_ndc,
        .aim_detached = extras.aim_detached,
        .craters = std::move(craters),
        .crater_rim_km = rim_km,
        .horse_pos = horse.position,
        .horse_scale = kHorseScale,
        .horse_spin = simd_make_float3(static_cast<float>(horse.spin.x), static_cast<float>(horse.spin.y),
                                       static_cast<float>(horse.spin.z)),
        .horse_char = static_cast<float>(horse.char_amount),
        .fish = std::move(fish),
        .time_seconds = static_cast<float>(std::fmod(extras.now_s, 3600.0)),
        .borders = extras.borders,
    };
}

/// @brief Everything the on-screen panel shows.
struct PanelState {
    std::chrono::system_clock::time_point utc;
    std::chrono::system_clock::duration offset;
    std::string_view time_step;
    app::SurfaceCamera camera;
    render::GridMode grid;
    uint32_t ticks_across_pad; ///< Steam Controller only; 0 = none
    double fps;
    bool idle; ///< still picture, redrawn only now and then
    float scene_scale; ///< of full resolution
    std::string_view gpu_api;
    geo::LatLon subsolar;
    geo::LatLon sublunar;
    PanelMode mode;
    bool labels;
    bool sky_markers;
    bool borders;
    bool have_borders;     ///< country data loaded
    double terrain;        ///< exaggeration, 0 = off
    bool have_terrain;     ///< elevation data loaded
    double clearance_km;   ///< camera height above the ground below it
    size_t edits_applied;
    size_t edits_total;
    bool always_day;
    bool north_lock;
    bool aim_detached;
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
    lines.emplace_back(ui::PanelLine{"CLAUDE WORLD", title, true});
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
    lines.emplace_back(ui::PanelLine{
        s.ticks_across_pad > 0 ? std::format("Steps   time {}   pad tick {} (≈{}), {} across", s.time_step,
                                             geo::format_step(tick), format_km(tick * kKmPerDegree), s.ticks_across_pad)
                               : std::format("Steps   time {}", s.time_step),
        text, false});
    lines.emplace_back(ui::PanelLine{std::format("Grid    {}   labels {}", grid, s.labels ? "on" : "off"), text,
                                     false});
    lines.emplace_back(ui::PanelLine{std::format("Borders {}", !s.have_borders ? "no country data (scripts/fetch-assets.sh)"
                                                             : s.borders    ? "on"
                                                                            : "off"),
                                     text, false});
    lines.emplace_back(ui::PanelLine{std::format("Sky     Sun/Moon markers {}", s.sky_markers ? "on" : "off"),
                                     text, false});
    lines.emplace_back(ui::PanelLine{std::format("Mode    light {}   north {}   crosshair {}",
                                                 s.always_day ? "always day" : "real sun",
                                                 s.north_lock ? "locked" : "free",
                                                 s.aim_detached ? "detached" : "centred"),
                                     text, false});
    lines.emplace_back(ui::PanelLine{std::format("Craters {}   (undo {}, redo {})", s.edits_applied, s.edits_applied,
                                                 s.edits_total - s.edits_applied),
                                     text, false});
    lines.emplace_back(ui::PanelLine{std::format("Sun     {} {}   Moon {} {}", geo::format_dms(s.subsolar.lat_deg, true),
                                                 geo::format_dms(s.subsolar.lon_deg, false),
                                                 geo::format_dms(s.sublunar.lat_deg, true),
                                                 geo::format_dms(s.sublunar.lon_deg, false)),
                                     dim, false});
    const std::string quality = s.scene_scale < 1.0f ? std::format("   detail {:.0f}%", s.scene_scale * 100.0f) : "";
    lines.emplace_back(ui::PanelLine{std::format("Status  {}   {}{}", s.gpu_api,
                                                 s.idle ? "idle" : std::format("{:.0f} fps", s.fps), quality),
                                     dim, false});
    return lines;
}

/// @brief World direction of the view ray through the crosshair.
simd_double3 aim_direction(const render::FrameParams& frame, const app::Viewport& viewport, const simd_float2 aim_ndc)
{
    const simd_double3 forward = simd_normalize(frame.camera_forward);
    const simd_double3 right = simd_normalize(simd_cross(forward, frame.camera_up));
    const simd_double3 up = simd_cross(right, forward);
    const double tan_y = std::tan(static_cast<double>(frame.fov_y_radians) * 0.5);
    const double tan_x = tan_y * static_cast<double>(viewport.width) / static_cast<double>(viewport.height);
    return simd_normalize(forward + right * (aim_ndc.x * tan_x) + up * (aim_ndc.y * tan_y));
}

/// @brief True if any fish can be seen swimming in this frame.
bool fish_swimming(const render::FrameParams& frame, const app::Viewport& viewport, const SceneExtras& extras)
{
    const simd_double3 forward = simd_normalize(frame.camera_forward);
    const simd_double3 corner = aim_direction(frame, viewport, simd_make_float2(1.0f, 1.0f));
    const double half_fov = std::acos(std::clamp(simd_dot(forward, corner), -1.0, 1.0));
    const std::vector<app::Fish> school = app::school_of_fish(extras.fish, extras.now_s);
    return std::any_of(school.begin(), school.end(), [&](const app::Fish& f) {
        return app::fish_in_view(f, frame.camera_pos, forward, half_fov);
    });
}

/// @brief What to annotate, keeping labels clear of the user interface.
app::AnnotationSettings annotation_settings(const app::SurfaceCamera& camera, const app::Terrain& terrain,
                                            const PanelState& panel, const std::span<const ui::Area> covered,
                                            const render::FrameParams& frame,
                                            const std::span<const app::CountryLabel> countries)
{
    std::vector<app::ScreenRect> reserved;
    reserved.reserve(covered.size());
    for (const ui::Area& area : covered)
        reserved.emplace_back(app::ScreenRect{.x0 = area.x0, .y0 = area.y0, .x1 = area.x1, .y1 = area.y1});
    return app::AnnotationSettings{
        .grid_labels = panel.labels,
        .sky_markers = panel.sky_markers,
        .focus = camera.focus,
        .terrain = terrain,
        .reserved = std::move(reserved),
        .world_labels = {app::WorldLabel{
            .position = frame.horse_pos + simd_normalize(frame.horse_pos) * 0.006,
            .text = frame.horse_char > 0.0f ? "North Pole horse (dead)" : "North Pole horse",
            .color = simd_make_float4(1.0f, 0.78f, 0.55f, 1.0f),
        }},
        .countries = countries,
    };
}

/// @brief Loads everything there is, several files at a time. Runs on any thread.
WorldData load_world(const app::DayMapKey& day, const bool compress)
{
    WorldData data{};
    std::thread day_thread([&]() { data.day = app::load_day_map(day, compress); });
    std::thread night_thread([&]() {
        if (const std::optional<assets::Blob> file = assets::load("earth_night.jpg"))
            data.night = render::make_color_map("earth_night.jpg", file->bytes(), false); // small; compression shifts its colors
    });
    if (const std::optional<assets::Blob> file = assets::load("de440s.bsp"))
        data.ephemeris = astro::SpkFile::parse(file->bytes());
    if (std::optional<std::vector<int16_t>> heights = assets::load_heights())
        data.elevation = geo::ElevationMap::from_samples(21600, 10801, std::move(*heights));
    const geo::ElevationMap* elevation = data.elevation ? &*data.elevation : nullptr;
    data.countries = app::load_countries(elevation);
    data.fish = app::stock_oceans(elevation);
    day_thread.join();
    night_thread.join();
    return data;
}

/// @brief Sends the loaded data to the GPU.
/// @return What went wrong, or nothing.
std::optional<std::string> upload_world(render::Renderer& renderer, WorldData& data)
{
    const std::string_view hint = assets::bundled() ? "The file may be damaged: download it again."
                                                    : "Run scripts/fetch-assets.sh, and start this from the folder with assets/.";
    if (!data.ephemeris || !data.day || !data.night)
        return std::format("The map data is missing. {}", hint);
    if (!renderer.set_day_map(std::move(*data.day)) || !renderer.set_night_map(std::move(*data.night)) ||
        (data.elevation && !renderer.set_elevation(*data.elevation)))
        return "The graphics card ran out of memory.";
    if (data.countries) {
        if (!renderer.set_borders(data.countries->borders, data.countries->colors))
            return "The graphics card ran out of memory.";
        renderer.set_label_atlas(data.countries->label_atlas);
    }
    return std::nullopt;
}

/// @brief Reports a fatal error: on the terminal, and in a dialog if the
///        program was not started for the terminal.
int fail(const std::string& message, const bool dialog)
{
    std::cerr << message << '\n';
    if (dialog)
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Claude World", message.c_str(), nullptr);
    return 1;
}

/// @brief Lets a Windows program without a console print to the one it was
///        started from.
void attach_console()
{
#ifdef _WIN32
    if (GetStdHandle(STD_OUTPUT_HANDLE) != nullptr) // redirected, or has one
        return;
    if (AttachConsole(ATTACH_PARENT_PROCESS) != 0) {
        static_cast<void>(std::freopen("CONOUT$", "w", stdout));
        static_cast<void>(std::freopen("CONOUT$", "w", stderr));
    }
#endif
}

} // namespace

int main(int argc, char* argv[])
{
    attach_console();
    if (argc == 2 && std::string_view(argv[1]) == "--licenses") {
        std::cout << assets::notices();
        return 0;
    }

    const std::optional<Options> options = parse_options(argc, argv);
    if (!options) {
        std::cerr << "usage: claude-world [--capture out.png] [--utc YYYY-MM-DDTHH:MM:SSZ] "
                     "[--view lat lon range_km heading_deg tilt_deg] [--grid off|degrees|dms] [--no-help] [--no-panel] "
                     "[--no-labels] [--no-markers] [--terrain 0|1|2|5|10]\n"
                     "       [--borders] [--always-day] [--aim x y] [--fire charge|nuke] [--blast-age seconds]\n"
                     "       [--controls keyboard|gamepad|steam] [--shifted] [--render-scale 0.1..1] [--bench] [--licenses]\n";
        return 2;
    }

    const bool windowed = !options->bench && !options->capture_path;
    const std::chrono::system_clock::time_point start_utc = options->utc.value_or(std::chrono::system_clock::now());
    const std::optional<app::SdlSession> sdl = app::SdlSession::create(windowed);
    if (!sdl)
        return fail("Cannot open a window on this computer.", windowed);
    std::optional<app::Window> window;
    if (windowed) {
        window = app::Window::create("Claude World", 1280, 800);
        if (!window)
            return fail("Cannot open a window on this computer.", true);
    }
    std::optional<render::Renderer> renderer = render::Renderer::create(window ? window->handle() : nullptr);
    if (!renderer)
        return fail("No usable graphics card was found.\n\nClaude World needs Direct3D 12, Vulkan or Metal. "
                    "Updating the graphics driver may help.",
                    windowed);
    std::optional<ui::Overlay> overlay = ui::Overlay::create(*renderer, window ? window->handle() : nullptr);
    if (!overlay)
        return fail("Cannot set up the user interface.", windowed);

    // Load in the background, so that the window stays responsive. Start with
    // the small surface map; DayMaps then gets the sharp one.
    const app::DayMapKey first_map{.month = month_of(start_utc), .hires = !windowed && app::hires_day_maps_usable()};
    WorldData data{};
    {
        std::atomic<bool> loaded{false};
        std::thread loader([&, compress = renderer->compressed_maps()]() {
            data = load_world(first_map, compress);
            loaded = true;
        });
        bool closed = false;
        while (window && !loaded && !closed) {
            overlay->handle_events(window->poll_events());
            closed = window->should_close();
            const app::PixelSize size = window->pixel_size();
            overlay->build_loading("Loading the world", size.width, size.height, window->ui_scale());
            renderer->draw_ui_only();
            SDL_Delay(10);
        }
        loader.join();
        if (closed)
            return 0;
    }
    if (const std::optional<std::string> error = upload_world(*renderer, data))
        return fail(*error, windowed);
    const astro::SpkFile& ephemeris = *data.ephemeris;
    const std::optional<geo::ElevationMap>& elevation = data.elevation;
    const std::optional<app::Countries>& countries = data.countries;
    std::optional<astro::SunMoon> sky = astro::sun_moon(ephemeris, start_utc);
    if (!sky)
        return fail(std::format("The ephemeris does not cover {}.", format_utc(start_utc)), windowed);

    const auto country_labels = [&countries](const bool shown) {
        return shown && countries ? std::span<const app::CountryLabel>(countries->labels)
                                  : std::span<const app::CountryLabel>();
    };
    app::EditTimeline timeline{.edits = {}, .applied = 0};
    timeline.edits.reserve(kMaxEdits);
    app::Terrain terrain{.map = elevation ? &*elevation : nullptr, .exaggeration = options->terrain, .craters = {}};

    // Start above the sub-solar longitude so the first view is in daylight.
    const geo::LatLon subsolar = geo::from_vector(sky->sun_km);
    const app::SurfaceCamera initial = app::constrain(options->camera.value_or(app::SurfaceCamera{
        .focus = {.lat_deg = 20.0, .lon_deg = subsolar.lon_deg},
        .heading_deg = 0.0,
        .tilt_deg = 0.0,
        .range_km = kDefaultRangeKm,
        .focus_ground_km = 0.0,
    }), terrain);
    SceneExtras extras{
        .always_day = options->always_day,
        .aim_ndc = options->aim,
        .aim_detached = simd_length(options->aim) > 0.0f,
        .borders = options->borders,
        .now_s = 0.0,
        .fish = data.fish,
        .shake_rad = 0.0,
    };

    PanelState panel{
        .utc = start_utc,
        .offset = std::chrono::system_clock::duration::zero(),
        .time_step = kTimeSteps[kDefaultTimeStep].label,
        .camera = initial,
        .grid = options->grid,
        .ticks_across_pad = 0,
        .fps = 0.0,
        .idle = false,
        .scene_scale = 1.0f,
        .gpu_api = renderer->driver(),
        .subsolar = subsolar,
        .sublunar = geo::from_vector(sky->moon_km),
        .mode = options->panel,
        .labels = options->labels,
        .sky_markers = options->sky_markers,
        .borders = options->borders,
        .have_borders = countries.has_value(),
        .terrain = options->terrain,
        .have_terrain = elevation.has_value(),
        .clearance_km = app::camera_clearance_km(initial, terrain),
        .edits_applied = 0,
        .edits_total = 0,
        .always_day = options->always_day,
        .north_lock = false,
        .aim_detached = extras.aim_detached,
    };

    if (options->bench) {
        const double ms = renderer->benchmark(make_frame_params(initial, *sky, options->grid, terrain, extras),
                                              render::FrameSize{.width = 2560, .height = 1600, .ui_scale = 2.0f, .scene_scale = options->render_scale > 0.0f ? options->render_scale : 1.0f}, 120);
        std::cout << std::format("{}: {:.2f} ms/frame at 2560x1600\n", renderer->driver(), ms);
        return 0;
    }

    if (options->capture_path) {
        const float scale = 2.0f;
        const app::Viewport viewport{.width = 2560, .height = 1600, .scale = scale};
        std::vector<app::Blast> capture_blasts;
        capture_blasts.reserve(1);
        if (options->fire) {
            // Fire at the crosshair, then capture `blast_age` seconds later.
            const render::FrameParams aim_frame = make_frame_params(initial, *sky, options->grid, terrain, extras);
            const std::optional<simd_double3> hit = app::raycast_ground(
                terrain, aim_frame.camera_pos, aim_direction(aim_frame, viewport, options->aim));
            if (!hit) {
                std::cerr << "capture: the crosshair does not hit the ground\n";
                return 1;
            }
            const app::Crater crater = app::make_crater(*options->fire, *hit, simd_distance(*hit, aim_frame.camera_pos), 0.0);
            app::push_edit(timeline, crater);
            terrain.craters = app::applied_edits(timeline);
            app::Blast blast = app::make_blast(*options->fire, crater, *hit, 7);
            blast.age_s = options->blast_age;
            capture_blasts.emplace_back(blast);
            extras.now_s = options->blast_age;
            panel.edits_applied = panel.edits_total = 1;
        }
        const ui::GlyphAtlas atlas = ui::build_glyph_atlas(scale);
        input::InputView controls{};
        controls.device = options->controls != input::Device::Unset ? options->controls : input::Device::Gamepad;
        controls.gamepad.connected = true;
        if (options->shifted)
            controls.gamepad.held = input::control_bit(input::Control::LeftBumper);
        const std::vector<ui::PanelLine> lines =
            panel.mode == PanelMode::Hidden ? std::vector<ui::PanelLine>() : panel_lines(panel);
        const ui::OverlayContent content{.status = lines,
                                         .help = panel.mode == PanelMode::Full,
                                         .hints = panel.mode == PanelMode::Status,
                                         .device = options->controls,
                                         .input = &controls};
        // Twice: windows get their size from the frame before.
        static_cast<void>(overlay->build(content, viewport.width, viewport.height, scale));
        const std::vector<ui::Area> covered = overlay->build(content, viewport.width, viewport.height, scale);
        renderer->set_glyph_atlas(atlas.image);
        const render::FrameParams frame = make_frame_params(initial, *sky, options->grid, terrain, extras);
        render::Annotations notes = app::build_annotations(
            frame, viewport, annotation_settings(initial, terrain, panel, covered, frame,
                                                  country_labels(extras.borders)), atlas);
        for (const app::Blast& blast : capture_blasts) {
            std::vector<render::MarkerQuad> fx = app::blast_markers(blast, frame, viewport);
            notes.markers.insert(notes.markers.begin(), fx.begin(), fx.end());
        }
        const bool ok =
            renderer->capture_png(frame, notes,
                                  render::FrameSize{.width = viewport.width, .height = viewport.height, .ui_scale = scale,
                                                    .scene_scale = options->render_scale > 0.0f ? options->render_scale : 1.0f},
                                  *options->capture_path);
        std::cout << std::format("capture {}: {}\n", *options->capture_path, ok ? "written" : "FAILED");
        return ok ? 0 : 1;
    }

    input::Input input;
    app::DayMaps day_maps(first_map);
    app::SurfaceCamera camera = initial;
    render::GridMode grid = options->grid;
    PanelMode panel_mode = options->panel;
    bool labels = options->labels;
    bool sky_markers = options->sky_markers;
    ui::GlyphAtlas atlas{};
    // Displayed time = wall clock + offset. --utc and the time controls
    // move the offset; "live time" zeroes it. The clock always keeps running.
    std::chrono::system_clock::duration clock_offset = start_utc - std::chrono::system_clock::now();
    int32_t time_step = kDefaultTimeStep;
    std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
    double fps_timer = 0.0;
    uint32_t frames = 0;
    double fps = 0.0;
    std::vector<app::Blast> blasts;
    blasts.reserve(16);
    bool north_lock = false;
    uint32_t blast_seed = 1;
    std::optional<ViewState> last_view;
    double since_change = 0.0;
    double since_draw = 0.0;
    app::RenderScale render_scale{};
    bool drew_last = false; ///< the loop has not slept since the last frame

    while (!window->should_close()) {
        const std::vector<SDL_Event>& events = window->poll_events();
        overlay->handle_events(events);

        const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
        const double dt = std::chrono::duration<double>(now - last).count();
        last = now;

        const input::FrameInput in = input.update(events, overlay->wants_mouse(), static_cast<float>(dt));
        if (in.quit && !window->is_fullscreen())
            break;
        if (in.toggle_fullscreen || in.quit)
            window->toggle_fullscreen();
        time_step = (time_step + in.time_scale_change % kTimeStepCount + kTimeStepCount) % kTimeStepCount;
        if (in.live_time)
            clock_offset = std::chrono::system_clock::duration::zero();
        clock_offset += kTimeSteps[time_step].size * in.time_steps;
        if (in.cycle_grid)
            grid = next_grid(grid);
        if (in.cycle_panel)
            panel_mode = next_panel(panel_mode);
        if (in.toggle_grid_labels)
            labels = !labels;
        if (in.toggle_sky_markers)
            sky_markers = !sky_markers;
        if (in.toggle_borders)
            extras.borders = !extras.borders;
        extras.now_s += dt;
        if (in.toggle_always_day)
            extras.always_day = !extras.always_day;
        if (in.toggle_north_lock)
            north_lock = !north_lock;
        if (in.edit_steps != 0 && app::step_timeline(timeline, in.edit_steps) != 0)
            blasts.clear(); // effects of undone/redone blasts would float over nothing
        terrain.craters = app::applied_edits(timeline);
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
        if (in.centre_aim) {
            extras.aim_ndc = simd_make_float2(0.0f, 0.0f);
            extras.aim_detached = false;
        }
        // Aim (L4 or LB held): the right stick moves the crosshair, or a finger on
        // the right pad points it directly; the camera stays put.
        const std::optional<double> max_turn_deg =
            north_lock ? std::optional<double>(kHeadingDegPerSec * dt) : std::nullopt;
        if (in.aim_held) {
            if (in.aim_pad_touched)
                extras.aim_ndc = in.aim_pad;
            else
                extras.aim_ndc += in.stick * static_cast<float>(kAimSpeed * dt);
            extras.aim_ndc = simd_clamp(extras.aim_ndc, simd_make_float2(-0.97f, -0.95f), simd_make_float2(0.97f, 0.95f));
            extras.aim_detached = simd_length(extras.aim_ndc) > 1e-3f;
        } else {
            const double pan = camera.range_km * kPanScreensPerSec * dt;
            camera = app::pan_km(camera, -in.stick.x * pan, -in.stick.y * pan, max_turn_deg);
        }
        // The mouse drags the ground at the focus along with it.
        const double window_km = 2.0 * std::tan(geo::to_radians(kFovYDegrees) * 0.5) * camera.range_km;
        const double foreshortening = std::max(std::cos(geo::to_radians(camera.tilt_deg)), 0.25);
        camera = app::pan_km(camera, -in.drag_pan.x * window_km, -in.drag_pan.y * window_km / foreshortening,
                             max_turn_deg);
        camera = app::step_grid(camera, -in.pad_steps_x, -in.pad_steps_y, tick_step_deg(camera));
        if (!north_lock)
            camera.heading_deg -= in.left_stick.x * kHeadingDegPerSec * dt + in.drag_orbit.x;
        camera.tilt_deg += in.left_stick.y * kTiltDegPerSec * dt + in.drag_orbit.y;
        camera.range_km *= std::exp(-in.zoom * kZoomPerSecond * dt - in.zoom_steps * kWheelZoom);
        if (north_lock)
            camera.heading_deg = 0.0;
        camera = app::constrain(camera, terrain);

        // Fire at the crosshair, or fly there.
        const app::Viewport viewport{.width = window->pixel_size().width, .height = window->pixel_size().height,
                                     .scale = window->ui_scale()};
        if (in.fire_charge || in.fire_nuke || in.fly_to_aim) {
            const render::FrameParams aim_frame = make_frame_params(camera, *sky, grid, terrain, extras);
            const std::optional<simd_double3> hit = app::raycast_ground(
                terrain, aim_frame.camera_pos, aim_direction(aim_frame, viewport, in.pointer.value_or(extras.aim_ndc)));
            if (hit && in.fly_to_aim && (extras.aim_detached || in.pointer)) {
                camera.focus = geo::from_vector(*hit);
                extras.aim_ndc = simd_make_float2(0.0f, 0.0f);
                extras.aim_detached = false;
                camera = app::constrain(camera, terrain);
            } else if (hit && (in.fire_charge || in.fire_nuke) && timeline.applied < kMaxEdits) {
                const app::Weapon weapon = in.fire_nuke ? app::Weapon::Nuke : app::Weapon::Charge;
                const app::Crater crater =
                    app::make_crater(weapon, *hit, simd_distance(*hit, aim_frame.camera_pos), extras.now_s);
                app::push_edit(timeline, crater);
                terrain.craters = app::applied_edits(timeline);
                blasts.emplace_back(app::make_blast(weapon, crater, *hit, blast_seed++));
                input.rumble(weapon == app::Weapon::Nuke);
                camera = app::constrain(camera, terrain); // the ground may have dropped away
            }
        }
        extras.shake_rad = 0.0;
        for (app::Blast& blast : blasts) {
            blast.age_s += dt;
            extras.shake_rad += app::blast_shake(blast, app::pose(camera).position);
        }
        std::erase_if(blasts, [](const app::Blast& b) { return app::blast_finished(b); });

        const std::chrono::system_clock::time_point utc = std::chrono::system_clock::now() + clock_offset;
        if (std::optional<astro::SunMoon> current = astro::sun_moon(ephemeris, utc))
            sky = current;
        const bool map_changed = day_maps.update(*renderer, month_of(utc));

        const app::PixelSize size = window->pixel_size();
        const float scale = window->ui_scale();
        const render::FrameParams frame = make_frame_params(camera, *sky, grid, terrain, extras);

        // Full frame rate while anything moves; a still picture is kept.
        const ViewState view{
            .camera = camera,
            .clock_offset = clock_offset,
            .horse_pos = frame.horse_pos,
            .aim_ndc = extras.aim_ndc,
            .size = size,
            .exaggeration = static_cast<float>(terrain.exaggeration),
            .edits_applied = timeline.applied,
            .time_step = time_step,
            .ticks_across_pad = input.ticks_across_pad(),
            .input_revision = input.view().revision,
            .grid = grid,
            .panel = panel_mode,
            .labels = labels,
            .sky_markers = sky_markers,
            .borders = extras.borders,
            .always_day = extras.always_day,
            .aim_detached = extras.aim_detached,
            .north_lock = north_lock,
            .visible = window->is_visible(),
        };
        const bool horse_breathes =
            frame.horse_char <= 0.0f && simd_distance(frame.horse_pos, frame.camera_pos) < kHorseIdleKm;
        const bool changed = !last_view || !same_view(view, *last_view) || !blasts.empty() || horse_breathes || map_changed ||
                             overlay->wants_mouse() ||
                             fish_swimming(frame, viewport, extras);
        last_view = view;
        since_change = changed ? 0.0 : since_change + dt;
        since_draw += dt;
        const bool active = since_change < kSettleSeconds;
        if (!view.visible || (!active && since_draw < kIdleRedrawSeconds)) {
            drew_last = false;
            std::this_thread::sleep_for(kIdlePoll);
            continue;
        }
        if (active && drew_last)
            app::update_render_scale(render_scale, since_draw);
        drew_last = active;
        // A picture that holds still gets every pixel.
        const float scene_scale = options->render_scale > 0.0f ? options->render_scale
                                  : active                     ? app::kRenderScales[render_scale.level]
                                                               : 1.0f;
        fps_timer += since_draw;
        since_draw = 0.0;

        ++frames;
        if (fps_timer >= 0.5) {
            fps = frames / fps_timer;
            frames = 0;
            fps_timer = 0.0;
        }
        panel = PanelState{
            .utc = utc,
            .offset = clock_offset,
            .time_step = kTimeSteps[time_step].label,
            .camera = camera,
            .grid = grid,
            .ticks_across_pad = input.view().steam.connected ? input.ticks_across_pad() : 0,
            .fps = fps,
            .idle = !active,
            .scene_scale = scene_scale,
            .gpu_api = renderer->driver(),
            .subsolar = geo::from_vector(sky->sun_km),
            .sublunar = geo::from_vector(sky->moon_km),
            .mode = panel_mode,
            .labels = labels,
            .sky_markers = sky_markers,
            .borders = extras.borders,
            .have_borders = countries.has_value(),
            .terrain = terrain.exaggeration,
            .have_terrain = elevation.has_value(),
            .clearance_km = app::camera_clearance_km(camera, terrain),
            .edits_applied = timeline.applied,
            .edits_total = timeline.edits.size(),
            .always_day = extras.always_day,
            .north_lock = north_lock,
            .aim_detached = extras.aim_detached,
        };
        const std::vector<ui::PanelLine> lines =
            panel_mode == PanelMode::Hidden ? std::vector<ui::PanelLine>() : panel_lines(panel);
        const std::vector<ui::Area> covered =
            overlay->build(ui::OverlayContent{.status = lines,
                                              .help = panel_mode == PanelMode::Full,
                                              .hints = panel_mode == PanelMode::Status,
                                              .device = options->controls,
                                              .input = &input.view()},
                           size.width, size.height, scale);
        if (atlas.scale != scale) {
            atlas = ui::build_glyph_atlas(scale);
            renderer->set_glyph_atlas(atlas.image);
        }

        render::Annotations notes =
            app::build_annotations(frame, viewport,
                                   annotation_settings(camera, terrain, panel, covered, frame,
                                                       country_labels(extras.borders)),
                                   atlas);
        for (const app::Blast& blast : blasts) {
            std::vector<render::MarkerQuad> fx = app::blast_markers(blast, frame, viewport);
            notes.markers.insert(notes.markers.begin(), fx.begin(), fx.end());
        }
        renderer->draw_frame(frame, notes,
                             render::FrameSize{.width = size.width, .height = size.height, .ui_scale = scale, .scene_scale = scene_scale});
    }
    return 0;
}

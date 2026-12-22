#include "app/annotations.h"
#include "app/blasts.h"
#include "app/countries.h"
#include "app/fish.h"
#include "app/horse.h"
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

#include <algorithm>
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
#include <span>
#include <string>
#include <string_view>
#include <thread>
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
// Power: a still picture is redrawn only often enough for the clock and the sky.
constexpr double kSettleSeconds = 0.5;       ///< full rate for this long after the last change
constexpr double kIdleRedrawSeconds = 0.25;  ///< redraw interval of a still picture
constexpr double kHorseIdleKm = 0.5;         ///< its breathing is visible from closer than this
constexpr std::chrono::milliseconds kIdlePoll{8}; ///< input poll interval while nothing is drawn
constexpr float kPanelMarginPoints = 12.0f; ///< matches the renderer's overlay margin
constexpr std::string_view kEphemerisPath = "assets/de440s.bsp";
constexpr std::string_view kElevationPath = "assets/etopo1_ice_g_i2.bin";
constexpr std::string_view kCountriesPath = "assets/ne_10m_admin_0_countries"; ///< .shp and .dbf
/// @brief Terrain exaggeration cycle for the View button (0 = sea-level sphere).
constexpr double kTerrainLevels[] = {1.0, 2.0, 5.0, 10.0, 0.0};
constexpr double kAimSpeed = 1.2;        ///< crosshair, screen halves per second at full stick
constexpr float kHorseScale = 1.5f;      ///< the North Pole horse, ~4 m tall
constexpr size_t kMaxEdits = 500;

/// @brief What the on-screen panel shows, cycled with the Menu button.
enum class PanelMode : int8_t {
    Unset = 0,
    Full,   ///< status and controls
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
    render::GridMode grid;
    PanelMode panel;
    bool labels;
    bool sky_markers;
    bool borders;
    bool always_day;
    bool aim_detached;
    bool north_lock;
    bool connected;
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
           a.connected == b.connected && a.visible == b.visible;
}

/// @brief Time per left-trackpad detent, cycled with D-pad left.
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
///        [--terrain exaggeration] [--borders].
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
                    .blast_age = 0.4};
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
    bool connected;
    uint32_t ticks_across_pad;
    double fps;
    bool idle; ///< still picture, redrawn only now and then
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
    lines.emplace_back(ui::PanelLine{std::format("Borders {}", !s.have_borders ? "no country data (scripts/fetch-assets.sh)"
                                                             : s.borders    ? "on"
                                                                            : "off"),
                                     text, false});
    lines.emplace_back(ui::PanelLine{std::format("Sky     Sun/Moon highlights {}   pad {} ticks", 
                                                 s.sky_markers ? "on" : "off", s.ticks_across_pad),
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
    lines.emplace_back(ui::PanelLine{std::format("Status  controller {}   {}",
                                                 s.connected ? "connected" : "not found",
                                                 s.idle ? "idle" : std::format("{:.0f} fps", s.fps)),
                                     dim, false});
    if (s.mode != PanelMode::Full) {
        lines.emplace_back(ui::PanelLine{"Menu ≡  hide this panel, again for controls", dim, false});
        return lines;
    }
    lines.emplace_back(ui::PanelLine{"", text, false});
    lines.emplace_back(ui::PanelLine{"CONTROLS", title, true});
    lines.emplace_back(ui::PanelLine{"R stick / R pad   pan the focus (pad: 1 tick = 1 step)", text, false});
    lines.emplace_back(ui::PanelLine{"L stick           orbit focus: ←→ heading, ↑↓ tilt", text, false});
    lines.emplace_back(ui::PanelLine{"Triggers          zoom: R in, L out", text, false});
    lines.emplace_back(ui::PanelLine{"L pad ←→          time; D-pad ← time step size", text, false});
    lines.emplace_back(ui::PanelLine{"D-pad →           country borders and names", text, false});
    lines.emplace_back(ui::PanelLine{"D-pad ↑↓          pad sensitivity", text, false});
    lines.emplace_back(ui::PanelLine{"Y   grid  off → degrees → + minutes + seconds", text, false});
    lines.emplace_back(ui::PanelLine{"X   north up, look straight down", text, false});
    lines.emplace_back(ui::PanelLine{"LB  Sun/Moon highlights   RB  grid labels", text, false});
    lines.emplace_back(ui::PanelLine{"View  terrain relief 1x → 2x → 5x → 10x → off", text, false});
    lines.emplace_back(ui::PanelLine{"R4  demolition charge   R5  tactical nuke (at the crosshair)", text, false});
    lines.emplace_back(ui::PanelLine{"L4 hold  aim: R stick moves / R pad points   L5  fly there", text, false});
    lines.emplace_back(ui::PanelLine{"L pad ↓↑  undo / redo craters", text, false});
    lines.emplace_back(ui::PanelLine{"L3  always day   R3  north lock", text, false});
    lines.emplace_back(ui::PanelLine{"A   reset view      B   back to live time", text, false});
    lines.emplace_back(ui::PanelLine{"≡   hide controls, then this panel   Esc quit", text, false});
    lines.emplace_back(ui::PanelLine{"Grid colors: degrees white, minutes cyan, seconds pink, 0° gold", dim, false});
    return lines;
}

/// @brief Renders the panel; an empty image when it is hidden.
render::RgbaImage panel_image_for(const PanelState& s, const float scale)
{
    if (s.mode == PanelMode::Hidden)
        return render::RgbaImage{.width = 0, .height = 0, .pixels = {}};
    return ui::render_panel(panel_lines(s), scale);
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

/// @brief What to annotate, keeping labels clear of the panel.
app::AnnotationSettings annotation_settings(const app::SurfaceCamera& camera, const app::Terrain& terrain,
                                            const PanelState& panel, const render::RgbaImage& panel_image,
                                            const app::Viewport& viewport, const render::FrameParams& frame,
                                            const std::span<const app::CountryLabel> countries)
{
    const float margin = kPanelMarginPoints * viewport.scale;
    std::vector<app::ScreenRect> reserved;
    reserved.reserve(1);
    if (panel_image.width > 0)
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
        .world_labels = {app::WorldLabel{
            .position = frame.horse_pos + simd_normalize(frame.horse_pos) * 0.006,
            .text = frame.horse_char > 0.0f ? "North Pole horse (dead)" : "North Pole horse",
            .color = simd_make_float4(1.0f, 0.78f, 0.55f, 1.0f),
        }},
        .countries = countries,
    };
}

} // namespace

int main(const int argc, const char* const argv[])
{
    NS::SharedPtr<NS::AutoreleasePool> startup_pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());

    const std::optional<Options> options = parse_options(argc, argv);
    if (!options) {
        std::cerr << "usage: world-renderer [--capture out.png] [--utc YYYY-MM-DDTHH:MM:SSZ] "
                     "[--view lat lon range_km heading_deg tilt_deg] [--grid off|degrees|dms] [--no-help] [--no-panel] "
                     "[--no-labels] [--no-markers] [--terrain 0|1|2|5|10]\n"
                     "       [--borders] [--always-day] [--aim x y] [--fire charge|nuke] [--blast-age seconds]\n";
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
    // So are country borders.
    const std::optional<app::Countries> countries = app::load_countries(std::string(kCountriesPath), elevation ? &*elevation : nullptr);
    if (countries) {
        if (!renderer->set_borders(countries->borders, countries->colors))
            return 1;
        renderer->set_label_atlas(countries->label_atlas);
    }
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
    const std::vector<app::FishLoop> fish = app::stock_oceans(terrain.map);
    SceneExtras extras{
        .always_day = options->always_day,
        .aim_ndc = options->aim,
        .aim_detached = simd_length(options->aim) > 0.0f,
        .borders = options->borders,
        .now_s = 0.0,
        .fish = fish,
        .shake_rad = 0.0,
    };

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
        .idle = false,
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
        const double ms = renderer->benchmark(make_frame_params(initial, *sky, options->grid, terrain, extras), 2560, 1600, 120);
        std::cout << std::format("GPU time at 2560x1600: {:.2f} ms/frame\n", ms);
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
        const render::RgbaImage panel_image = panel_image_for(panel, scale);
        const ui::GlyphAtlas atlas = ui::build_glyph_atlas(scale);
        renderer->set_overlay(panel_image);
        renderer->set_glyph_atlas(atlas.image);
        const render::FrameParams frame = make_frame_params(initial, *sky, options->grid, terrain, extras);
        render::Annotations notes = app::build_annotations(
            frame, viewport, annotation_settings(initial, terrain, panel, panel_image, viewport, frame,
                                                  country_labels(extras.borders)), atlas);
        for (const app::Blast& blast : capture_blasts) {
            std::vector<render::MarkerQuad> fx = app::blast_markers(blast, frame, viewport);
            notes.markers.insert(notes.markers.begin(), fx.begin(), fx.end());
        }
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
    PanelMode panel_mode = options->panel;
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
    std::vector<app::Blast> blasts;
    blasts.reserve(16);
    bool north_lock = false;
    uint32_t blast_seed = 1;
    std::optional<ViewState> last_view;
    double since_change = 0.0;
    double since_draw = 0.0;

    while (!window->should_close()) {
        NS::SharedPtr<NS::AutoreleasePool> pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
        window->poll_events();

        const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
        const double dt = std::chrono::duration<double>(now - last).count();
        last = now;

        const input::FrameInput in = input.update(static_cast<float>(dt));
        time_step = (time_step + in.time_scale_change) % kTimeStepCount;
        if (in.live_time)
            clock_offset = std::chrono::system_clock::duration::zero();
        clock_offset += kTimeSteps[time_step].size * in.time_steps;
        if (in.cycle_grid)
            grid = next_grid(grid);
        if (in.cycle_panel) {
            panel_mode = next_panel(panel_mode);
            panel_timer = kPanelRefreshSeconds; // redraw it now
        }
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
        // Aim (L4 held): the right stick moves the crosshair, or a finger on
        // the right pad points it directly; the camera stays put.
        if (in.aim_held) {
            if (in.aim_pad_touched)
                extras.aim_ndc = in.aim_pad;
            else
                extras.aim_ndc += in.stick * static_cast<float>(kAimSpeed * dt);
            extras.aim_ndc = simd_clamp(extras.aim_ndc, simd_make_float2(-0.97f, -0.95f), simd_make_float2(0.97f, 0.95f));
            extras.aim_detached = simd_length(extras.aim_ndc) > 1e-3f;
        } else {
            const double pan = camera.range_km * kPanScreensPerSec * dt;
            camera = app::pan_km(camera, -in.stick.x * pan, -in.stick.y * pan);
        }
        camera = app::step_grid(camera, -in.pad_steps_x, -in.pad_steps_y, tick_step_deg(camera));
        if (!north_lock)
            camera.heading_deg -= in.left_stick.x * kHeadingDegPerSec * dt;
        camera.tilt_deg += in.left_stick.y * kTiltDegPerSec * dt;
        camera.range_km *= std::exp(-in.zoom * kZoomPerSecond * dt);
        if (north_lock)
            camera.heading_deg = 0.0;
        camera = app::constrain(camera, terrain);

        // Fire at the crosshair, or fly there.
        const app::Viewport viewport{.width = window->pixel_size().width, .height = window->pixel_size().height,
                                     .scale = window->backing_scale()};
        if (in.fire_charge || in.fire_nuke || in.fly_to_aim) {
            const render::FrameParams aim_frame = make_frame_params(camera, *sky, grid, terrain, extras);
            const std::optional<simd_double3> hit = app::raycast_ground(
                terrain, aim_frame.camera_pos, aim_direction(aim_frame, viewport, extras.aim_ndc));
            if (hit && in.fly_to_aim && extras.aim_detached) {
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
                if (weapon == app::Weapon::Nuke)
                    input.rumble(9000, 1000, 250);
                else
                    input.rumble(4000, 2000, 25);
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
        if (std::optional<astro::SunMoon> current = astro::sun_moon(*ephemeris, utc))
            sky = current;
        if (const std::string wanted = day_texture_for(utc); wanted != day_texture) {
            if (renderer->set_day_texture(wanted))
                day_texture = wanted;
        }

        const app::PixelSize size = window->pixel_size();
        const float scale = window->backing_scale();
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
            .grid = grid,
            .panel = panel_mode,
            .labels = labels,
            .sky_markers = sky_markers,
            .borders = extras.borders,
            .always_day = extras.always_day,
            .aim_detached = extras.aim_detached,
            .north_lock = north_lock,
            .connected = input.connected(),
            .visible = window->is_visible(),
        };
        const bool horse_breathes =
            frame.horse_char <= 0.0f && simd_distance(frame.horse_pos, frame.camera_pos) < kHorseIdleKm;
        const bool changed = !last_view || !same_view(view, *last_view) || !blasts.empty() || horse_breathes ||
                             fish_swimming(frame, viewport, extras);
        last_view = view;
        since_change = changed ? 0.0 : since_change + dt;
        since_draw += dt;
        const bool active = since_change < kSettleSeconds;
        if (!view.visible || (!active && since_draw < kIdleRedrawSeconds)) {
            std::this_thread::sleep_for(kIdlePoll);
            continue;
        }
        panel_timer += since_draw;
        fps_timer += since_draw;
        since_draw = 0.0;

        ++frames;
        if (fps_timer >= 0.5) {
            fps = frames / fps_timer;
            frames = 0;
            fps_timer = 0.0;
        }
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
                .idle = !active,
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
            panel_image = panel_image_for(panel, scale);
            renderer->set_overlay(panel_image);
        }
        if (atlas.scale != scale) {
            atlas = ui::build_glyph_atlas(scale);
            renderer->set_glyph_atlas(atlas.image);
        }

        render::Annotations notes =
            app::build_annotations(frame, viewport,
                                   annotation_settings(camera, terrain, panel, panel_image, viewport, frame,
                                                       country_labels(extras.borders)),
                                   atlas);
        for (const app::Blast& blast : blasts) {
            std::vector<render::MarkerQuad> fx = app::blast_markers(blast, frame, viewport);
            notes.markers.insert(notes.markers.begin(), fx.begin(), fx.end());
        }
        renderer->draw_frame(frame, notes, size.width, size.height, scale);
    }
    return 0;
}

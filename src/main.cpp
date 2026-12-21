#include "app/orbit_camera.h"
#include "app/window.h"
#include "astro/spk.h"
#include "astro/sun_moon.h"
#include "geo/geo.h"
#include "input/controller_input.h"
#include "render/renderer.h"

#include "Foundation/Foundation.hpp"

#include <simd/simd.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <format>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

namespace {

constexpr float kFovYDegrees = 40.0f;
constexpr double kEarthRadiusKm = 6371.0;
constexpr double kDefaultAltitude = 2.4;        ///< Earth radii (~15,300 km)
constexpr double kStickDegPerSec = 90.0;        ///< at the default altitude
constexpr double kDegreesPerPadTick = 1.0;
constexpr double kZoomPerSecond = 1.6;          ///< log-scale rate at full trigger
constexpr double kTitleRefreshSeconds = 0.5;
constexpr std::string_view kEphemerisPath = "assets/de440s.bsp";

/// @brief Command-line options.
struct Options {
    std::optional<std::string> capture_path;
    std::optional<std::chrono::system_clock::time_point> utc;
    std::optional<app::OrbitCamera> camera;
    bool grid;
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

/// @brief Parses: [--capture out.png] [--utc ISO] [--view lat lon alt_km] [--grid].
std::optional<Options> parse_options(const int argc, const char* const argv[])
{
    Options options{.capture_path = std::nullopt, .utc = std::nullopt, .camera = std::nullopt, .grid = false};
    for (int32_t i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--capture" && i + 1 < argc) {
            options.capture_path = argv[++i];
        } else if (arg == "--utc" && i + 1 < argc) {
            options.utc = parse_utc(argv[++i]);
            if (!options.utc)
                return std::nullopt;
        } else if (arg == "--view" && i + 3 < argc) {
            options.camera = app::OrbitCamera{
                .over = {.lat_deg = std::strtod(argv[i + 1], nullptr), .lon_deg = std::strtod(argv[i + 2], nullptr)},
                .altitude = std::strtod(argv[i + 3], nullptr) / kEarthRadiusKm,
            };
            i += 3;
        } else if (arg == "--grid") {
            options.grid = true;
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

/// @brief The day texture for the UTC month (Blue Marble is monthly).
std::string day_texture_for(const std::chrono::system_clock::time_point utc)
{
    const std::chrono::year_month_day ymd{std::chrono::floor<std::chrono::days>(utc)};
    return std::format("assets/earth_day_{:02d}.jpg", static_cast<uint32_t>(ymd.month()));
}

/// @brief Builds the frame description from the camera and the sky state.
render::FrameParams make_frame_params(const app::OrbitCamera& camera, const astro::SunMoon& sky, const bool grid)
{
    const double distance = 1.0 + camera.altitude;
    const simd_double3 sun = simd_normalize(sky.sun_km);
    const simd_double3 moon = sky.moon_km / kEarthRadiusKm;
    // World -> celestial is the inverse (transpose) of celestial -> world.
    const simd_double3x3 to_sky = simd_transpose(sky.celestial_to_world);
    simd_float3x3 sky_from_world;
    for (int32_t c = 0; c < 3; ++c)
        sky_from_world.columns[c] = simd_make_float3(static_cast<float>(to_sky.columns[c].x),
                                                     static_cast<float>(to_sky.columns[c].y),
                                                     static_cast<float>(to_sky.columns[c].z));
    return render::FrameParams{
        .camera_pos = app::position(camera),
        .camera_up = simd_make_float3(0.0f, 0.0f, 1.0f), // north up
        .fov_y_radians = static_cast<float>(geo::to_radians(kFovYDegrees)),
        .near_z = static_cast<float>(std::max(camera.altitude * 0.25, 0.0005)),
        .far_z = static_cast<float>(distance + 80.0),
        .sun_dir = simd_make_float3(static_cast<float>(sun.x), static_cast<float>(sun.y), static_cast<float>(sun.z)),
        .moon_pos = simd_make_float3(static_cast<float>(moon.x), static_cast<float>(moon.y), static_cast<float>(moon.z)),
        .sky_from_world = sky_from_world,
        .grid_on = grid,
        .grid_step_deg = app::grid_step_deg(camera),
    };
}

/// @brief Builds the window title from live status.
std::string make_title(const std::chrono::system_clock::time_point utc, const app::OrbitCamera& camera,
                       const input::ControllerInput& input, const double fps)
{
    return std::format("World Renderer  |  {}  |  over {:.1f}, {:.1f}  alt {:.0f} km  |  controller: {}, "
                       "trackpad {} ticks  |  {:.0f} fps",
                       format_utc(utc), camera.over.lat_deg, camera.over.lon_deg, camera.altitude * kEarthRadiusKm,
                       input.connected() ? "connected" : "not found", input.ticks_across_pad(), fps);
}

} // namespace

int main(const int argc, const char* const argv[])
{
    NS::SharedPtr<NS::AutoreleasePool> startup_pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());

    const std::optional<Options> options = parse_options(argc, argv);
    if (!options) {
        std::cerr << "usage: world-renderer [--capture out.png] [--utc YYYY-MM-DDTHH:MM:SSZ] "
                     "[--view lat lon alt_km] [--grid]\n";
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

    std::optional<render::Renderer> renderer = render::Renderer::create(render::RendererAssets{
        .day_texture = day_texture_for(start_utc),
        .night_texture = "assets/earth_night.jpg",
    });
    if (!renderer)
        return 1;

    // Start above the sub-solar longitude so the first view is in daylight.
    const geo::LatLon subsolar = geo::from_vector(sky->sun_km);
    const app::OrbitCamera initial = options->camera.value_or(
        app::OrbitCamera{.over = {.lat_deg = 20.0, .lon_deg = subsolar.lon_deg}, .altitude = kDefaultAltitude});
    const geo::LatLon sublunar = geo::from_vector(sky->moon_km);
    std::cout << std::format("{}: sun overhead at {:.2f}, {:.2f}; moon overhead at {:.2f}, {:.2f}, {:.0f} km away\n",
                             format_utc(start_utc), subsolar.lat_deg, subsolar.lon_deg, sublunar.lat_deg,
                             sublunar.lon_deg, simd_length(sky->moon_km));

    if (options->capture_path) {
        const bool ok = renderer->capture_png(make_frame_params(initial, *sky, options->grid), 1280, 800,
                                              *options->capture_path);
        std::cout << std::format("capture {}: {}\n", *options->capture_path, ok ? "written" : "FAILED");
        return ok ? 0 : 1;
    }

    std::optional<app::Window> window = app::Window::create("World Renderer", 1280, 800, renderer->layer());
    if (!window) {
        std::cerr << "main: failed to create window\n";
        return 1;
    }
    std::cout << "controls: right stick / right trackpad = orbit, triggers = zoom, Y = lat/long grid, "
                 "d-pad up/down = trackpad sensitivity, A = reset, Esc = quit\n"
              << std::flush;

    input::ControllerInput input;
    app::OrbitCamera camera = initial;
    bool grid = options->grid;
    // With --utc the clock runs forward from that instant; otherwise it is live.
    const std::chrono::system_clock::duration clock_offset = start_utc - std::chrono::system_clock::now();
    std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
    double title_timer = 0.0;
    uint32_t frames = 0;

    while (!window->should_close()) {
        NS::SharedPtr<NS::AutoreleasePool> pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
        window->poll_events();

        const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
        const float dt = std::chrono::duration<float>(now - last).count();
        last = now;
        const std::chrono::system_clock::time_point utc = std::chrono::system_clock::now() + clock_offset;
        if (std::optional<astro::SunMoon> current = astro::sun_moon(*ephemeris, utc))
            sky = current;

        const input::FrameInput in = input.update(dt);
        if (in.reset)
            camera = initial;
        if (in.toggle_grid)
            grid = !grid;
        // Stick speed scales with altitude so the ground moves at a similar
        // on-screen rate near and far; trackpad detents stay exactly 1 degree.
        const double stick_rate = kStickDegPerSec * std::clamp(camera.altitude / kDefaultAltitude, 0.01, 2.0) * dt;
        // Grab semantics: moving the facing surface right/up moves the camera left/down.
        const double dlon = -(in.stick.x * stick_rate + in.pad_steps_x * kDegreesPerPadTick);
        const double dlat = -(in.stick.y * stick_rate + in.pad_steps_y * kDegreesPerPadTick);
        camera = app::move(camera, dlat, dlon, -in.zoom * kZoomPerSecond * dt);

        const app::PixelSize size = window->pixel_size();
        renderer->draw_frame(make_frame_params(camera, *sky, grid), size.width, size.height);

        ++frames;
        title_timer += dt;
        if (title_timer >= kTitleRefreshSeconds) {
            window->set_title(make_title(utc, camera, input, frames / title_timer));
            title_timer = 0.0;
            frames = 0;
        }
    }
    return 0;
}

#include "app/window.h"
#include "astro/time.h"
#include "geo/geo.h"
#include "input/controller_input.h"
#include "render/renderer.h"

#include "Foundation/Foundation.hpp"

#include <simd/simd.h>

#include <chrono>
#include <cstdlib>
#include <cstdint>
#include <format>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

namespace {

constexpr float kCameraDistance = 3.4f;
constexpr float kFovYDegrees = 40.0f;
constexpr double kTitleRefreshSeconds = 0.5;

/// @brief Starting camera orbit: identity, so the camera sits on +X
///        (above lat 0 / lon 0) with +Z (north) up.
simd_quatf initial_orbit()
{
    return simd_quaternion(0.0f, simd_make_float3(0.0f, 0.0f, 1.0f));
}

/// @brief Orbits the camera by yaw/pitch (degrees) about its own up and right
///        axes. Signs keep the controller feel of "grabbing" the planet: +yaw
///        makes the surface facing the camera move right on screen (the camera
///        moves left), +pitch makes it move up (the camera moves down).
/// In the orbit's local frame the camera is on +X, up is +Z and right is +Y.
simd_quatf apply_orbit(const simd_quatf orbit, const float yaw_deg, const float pitch_deg)
{
    const simd_quatf yaw = simd_quaternion(static_cast<float>(geo::to_radians(-yaw_deg)),
                                           simd_make_float3(0.0f, 0.0f, 1.0f));
    const simd_quatf pitch = simd_quaternion(static_cast<float>(geo::to_radians(pitch_deg)),
                                             simd_make_float3(0.0f, 1.0f, 0.0f));
    return simd_normalize(simd_mul(orbit, simd_mul(yaw, pitch)));
}

/// @brief Camera, sun and planet placement for one frame.
render::FrameParams make_frame_params(const simd_quatf orbit)
{
    return render::FrameParams{
        .planet_model = matrix_identity_float4x4,
        .camera_pos = simd_act(orbit, simd_make_float3(kCameraDistance, 0.0f, 0.0f)),
        .camera_up = simd_act(orbit, simd_make_float3(0.0f, 0.0f, 1.0f)),
        .sun_dir = simd_make_float3(1.0f, -0.7f, 0.5f),
        .fov_y_radians = static_cast<float>(geo::to_radians(kFovYDegrees)),
    };
}

/// @brief Builds the window title from live status.
std::string make_title(const input::ControllerInput& input, const double fps)
{
    return std::format("World Renderer  |  controller: {}  |  trackpad: {} ticks/pad ({} deg each)  |  {:.0f} fps",
                       input.connected() ? "connected" : "not found", input.ticks_across_pad(),
                       input::ControllerInput::kDegreesPerTick, fps);
}

} // namespace

int main(const int argc, const char* const argv[])
{
    NS::SharedPtr<NS::AutoreleasePool> startup_pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());

    std::optional<render::Renderer> renderer = render::Renderer::create();
    if (!renderer)
        return 1;

    // --capture <file.png> [yaw_deg pitch_deg]: render one frame offscreen and exit.
    if (argc >= 3 && std::string_view(argv[1]) == "--capture") {
        const float yaw = argc >= 5 ? std::strtof(argv[3], nullptr) : 0.0f;
        const float pitch = argc >= 5 ? std::strtof(argv[4], nullptr) : 0.0f;
        const render::FrameParams params = make_frame_params(apply_orbit(initial_orbit(), yaw, pitch));
        const bool ok = renderer->capture_png(params, 1280, 800, argv[2]);
        std::cout << std::format("capture {}: {}\n", argv[2], ok ? "written" : "FAILED");
        return ok ? 0 : 1;
    }
    std::optional<app::Window> window = app::Window::create("World Renderer", 1280, 800, renderer->layer());
    if (!window) {
        std::cerr << "main: failed to create window\n";
        return 1;
    }

    const double jd = astro::julian_date(std::chrono::system_clock::now());
    std::cout << std::format("UTC now: JD {:.5f}, GMST {:.3f} deg\n", jd, astro::gmst_degrees(jd));
    std::cout << "controls: right stick = orbit, right trackpad = 1 deg detents, "
                 "d-pad up/down = trackpad sensitivity, A = reset, Esc = quit\n";

    input::ControllerInput input;
    simd_quatf orbit = initial_orbit();
    std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
    double title_timer = 0.0;
    uint32_t frames = 0;

    while (!window->should_close()) {
        NS::SharedPtr<NS::AutoreleasePool> pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
        window->poll_events();

        const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
        const float dt = std::chrono::duration<float>(now - last).count();
        last = now;

        const input::FrameInput in = input.update(dt);
        if (in.reset)
            orbit = initial_orbit();
        orbit = apply_orbit(orbit, in.yaw_deg, in.pitch_deg);

        const app::PixelSize size = window->pixel_size();
        renderer->draw_frame(make_frame_params(orbit), size.width, size.height);

        ++frames;
        title_timer += dt;
        if (title_timer >= kTitleRefreshSeconds) {
            window->set_title(make_title(input, frames / title_timer));
            title_timer = 0.0;
            frames = 0;
        }
    }
    return 0;
}

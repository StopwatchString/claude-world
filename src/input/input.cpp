#include "input/input.h"

#include <algorithm>
#include <cmath>

namespace input {

namespace {

/// @brief True if a pad's picture differs (more than a resting stick's jitter).
bool differs(const PadView& a, const PadView& b)
{
    constexpr float kJitter = 0.03f;
    return a.connected != b.connected || a.held != b.held || simd_distance(a.left, b.left) > kJitter ||
           simd_distance(a.right, b.right) > kJitter || std::fabs(a.left_trigger - b.left_trigger) > kJitter ||
           std::fabs(a.right_trigger - b.right_trigger) > kJitter;
}

} // namespace

FrameInput merge(const FrameInput& a, const FrameInput& b)
{
    const simd_float2 lo = simd_make_float2(-1.0f, -1.0f);
    const simd_float2 hi = simd_make_float2(1.0f, 1.0f);
    return FrameInput{
        .stick = simd_clamp(a.stick + b.stick, lo, hi),
        .left_stick = simd_clamp(a.left_stick + b.left_stick, lo, hi),
        .drag_pan = a.drag_pan + b.drag_pan,
        .drag_orbit = a.drag_orbit + b.drag_orbit,
        .pad_steps_x = a.pad_steps_x + b.pad_steps_x,
        .pad_steps_y = a.pad_steps_y + b.pad_steps_y,
        .time_steps = a.time_steps + b.time_steps,
        .time_scale_change = a.time_scale_change + b.time_scale_change,
        .zoom = std::clamp(a.zoom + b.zoom, -1.0f, 1.0f),
        .zoom_steps = a.zoom_steps + b.zoom_steps,
        .reset = a.reset || b.reset,
        .live_time = a.live_time || b.live_time,
        .cycle_grid = a.cycle_grid || b.cycle_grid,
        .level_view = a.level_view || b.level_view,
        .cycle_panel = a.cycle_panel || b.cycle_panel,
        .toggle_sky_markers = a.toggle_sky_markers || b.toggle_sky_markers,
        .toggle_grid_labels = a.toggle_grid_labels || b.toggle_grid_labels,
        .cycle_terrain = a.cycle_terrain || b.cycle_terrain,
        .fire_charge = a.fire_charge || b.fire_charge,
        .fire_nuke = a.fire_nuke || b.fire_nuke,
        .aim_held = a.aim_held || b.aim_held,
        .aim_pad_touched = a.aim_pad_touched || b.aim_pad_touched,
        .aim_pad = a.aim_pad_touched ? a.aim_pad : b.aim_pad,
        .centre_aim = a.centre_aim || b.centre_aim,
        .fly_to_aim = a.fly_to_aim || b.fly_to_aim,
        .pointer = a.pointer ? a.pointer : b.pointer,
        .toggle_always_day = a.toggle_always_day || b.toggle_always_day,
        .toggle_north_lock = a.toggle_north_lock || b.toggle_north_lock,
        .toggle_borders = a.toggle_borders || b.toggle_borders,
        .edit_steps = a.edit_steps + b.edit_steps,
        .toggle_fullscreen = a.toggle_fullscreen || b.toggle_fullscreen,
        .quit = a.quit || b.quit,
    };
}

FrameInput Input::update(const std::span<const SDL_Event> events, const bool mouse_taken, const float dt_seconds)
{
    const InputView before = m_view;
    FrameInput out = m_keyboard_mouse.update(events, mouse_taken, dt_seconds);
    if (m_keyboard_mouse.used())
        m_view.device = Device::KeyboardMouse;
    out = merge(out, m_gamepad.update(events, dt_seconds));
    m_view.gamepad = m_gamepad.view();
    // A pad that is plugged in is meant to be used: show its controls at once.
    if (m_view.gamepad.held != 0 || (m_view.gamepad.connected && !before.gamepad.connected))
        m_view.device = Device::Gamepad;
#ifdef CW_STEAM_CONTROLLER
    out = merge(out, m_steam.update(dt_seconds));
    m_view.steam = m_steam.view();
    m_view.steam_supported = true;
    if (m_view.steam.held != 0 || (m_view.steam.connected && !before.steam.connected))
        m_view.device = Device::SteamController;
#endif
    if (m_view.device == Device::Unset)
        m_view.device = Device::KeyboardMouse;
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    m_view.keys = std::span<const bool>(keys, static_cast<size_t>(count));
    m_view.mouse_buttons = m_keyboard_mouse.mouse_buttons();
    const bool key_event = std::any_of(events.begin(), events.end(), [](const SDL_Event& e) {
        return e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP;
    });
    if (key_event || m_view.device != before.device || m_view.mouse_buttons != before.mouse_buttons ||
        differs(m_view.gamepad, before.gamepad) || differs(m_view.steam, before.steam))
        ++m_view.revision;
    return out;
}

void Input::rumble(const bool nuke)
{
    m_gamepad.rumble(nuke ? 1.0f : 0.6f, nuke ? 2500 : 350);
#ifdef CW_STEAM_CONTROLLER
    if (nuke)
        m_steam.rumble(9000, 1000, 250);
    else
        m_steam.rumble(4000, 2000, 25);
#endif
}

const InputView& Input::view() const
{
    return m_view;
}

uint32_t Input::ticks_across_pad() const
{
#ifdef CW_STEAM_CONTROLLER
    return m_steam.ticks_across_pad();
#else
    return 0;
#endif
}

} // namespace input

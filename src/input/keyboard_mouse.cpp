#include "input/keyboard_mouse.h"

#include <algorithm>
#include <cmath>

namespace input {

namespace {

constexpr float kOrbitDegreesPerHeight = 180.0f; ///< dragging across the whole window
constexpr float kWheelRate = 14.0f;              ///< 1/s: how quickly a notch is used up
constexpr float kKeyRate = 10.0f;                ///< 1/s: how quickly keys reach full speed

/// @brief Handles a key press (not a repeat).
void press_key(const SDL_KeyboardEvent& key, FrameInput& out)
{
    switch (key.scancode) {
    case SDL_SCANCODE_SPACE: out.fire_charge = true; break;
    case SDL_SCANCODE_N: out.fire_nuke = true; break;
    case SDL_SCANCODE_Z: out.edit_steps += (key.mod & SDL_KMOD_SHIFT) != 0 ? 1 : -1; break;
    case SDL_SCANCODE_Y: ++out.edit_steps; break;
    case SDL_SCANCODE_X: out.level_view = true; break;
    case SDL_SCANCODE_K: out.toggle_north_lock = true; break;
    case SDL_SCANCODE_G: out.cycle_grid = true; break;
    case SDL_SCANCODE_L: out.toggle_grid_labels = true; break;
    case SDL_SCANCODE_B: out.toggle_borders = true; break;
    case SDL_SCANCODE_M: out.toggle_sky_markers = true; break;
    case SDL_SCANCODE_T: out.cycle_terrain = true; break;
    case SDL_SCANCODE_P: out.toggle_always_day = true; break;
    case SDL_SCANCODE_LEFTBRACKET: --out.time_scale_change; break;
    case SDL_SCANCODE_RIGHTBRACKET: ++out.time_scale_change; break;
    case SDL_SCANCODE_BACKSPACE: out.live_time = true; break;
    case SDL_SCANCODE_HOME: out.reset = true; break;
    case SDL_SCANCODE_H:
    case SDL_SCANCODE_TAB:
    case SDL_SCANCODE_F1: out.cycle_panel = true; break;
    case SDL_SCANCODE_F11: out.toggle_fullscreen = true; break;
    case SDL_SCANCODE_RETURN: out.toggle_fullscreen = (key.mod & SDL_KMOD_ALT) != 0; break;
    case SDL_SCANCODE_ESCAPE: out.quit = true; break;
    default: break;
    }
}

} // namespace

FrameInput KeyboardMouse::update(const std::span<const SDL_Event> events, const bool mouse_taken,
                                 const float dt_seconds)
{
    FrameInput out{};
    m_used = false;
    simd_float2 moved = simd_make_float2(0.0f, 0.0f);
    SDL_Window* window = SDL_GetMouseFocus();
    int width = 0;
    int height = 0;
    if (window != nullptr)
        SDL_GetWindowSize(window, &width, &height);
    const float inv_height = 1.0f / static_cast<float>(std::max(height, 1));

    for (const SDL_Event& event : events) {
        switch (event.type) {
        case SDL_EVENT_KEY_DOWN:
            m_used = true;
            if (!event.key.repeat)
                press_key(event.key, out);
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (mouse_taken)
                break;
            m_used = true;
            if (event.button.button == SDL_BUTTON_LEFT) {
                m_panning = true;
                out.fly_to_aim = out.fly_to_aim || event.button.clicks == 2;
            } else {
                m_orbiting = true;
            }
            SDL_CaptureMouse(true); // keep dragging outside the window
            break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (event.button.button == SDL_BUTTON_LEFT)
                m_panning = false;
            else
                m_orbiting = false;
            if (!m_panning && !m_orbiting)
                SDL_CaptureMouse(false);
            break;
        case SDL_EVENT_MOUSE_MOTION: {
            const simd_float2 step = simd_make_float2(event.motion.xrel, -event.motion.yrel) * inv_height;
            if (m_panning)
                out.drag_pan += step;
            else if (m_orbiting)
                moved += step;
            break;
        }
        case SDL_EVENT_MOUSE_WHEEL:
            if (mouse_taken)
                break;
            m_used = true;
            m_wheel = std::clamp(m_wheel + event.wheel.y, -12.0f, 12.0f);
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            m_panning = false;
            m_orbiting = false;
            break;
        default: break;
        }
    }
    out.drag_orbit = moved * kOrbitDegreesPerHeight;

    out.zoom_steps = m_wheel * (1.0f - std::exp(-kWheelRate * dt_seconds));
    m_wheel -= out.zoom_steps;
    if (std::fabs(m_wheel) < 0.005f)
        m_wheel = 0.0f;

    // Held keys. Shortcuts such as Ctrl+Z or Cmd+Q must not also move the camera.
    const bool* keys = SDL_GetKeyboardState(nullptr);
    const bool shortcut = (SDL_GetModState() & (SDL_KMOD_CTRL | SDL_KMOD_GUI | SDL_KMOD_ALT)) != 0;
    const auto axis = [keys, shortcut](const SDL_Scancode plus, const SDL_Scancode minus) {
        return shortcut ? 0.0f : (keys[plus] ? 1.0f : 0.0f) - (keys[minus] ? 1.0f : 0.0f);
    };
    // Moving the view up means pulling the ground down.
    const simd_float2 pan =
        simd_make_float2(axis(SDL_SCANCODE_A, SDL_SCANCODE_D) + axis(SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT),
                         axis(SDL_SCANCODE_S, SDL_SCANCODE_W) + axis(SDL_SCANCODE_DOWN, SDL_SCANCODE_UP));
    const simd_float2 orbit =
        simd_make_float2(axis(SDL_SCANCODE_Q, SDL_SCANCODE_E), axis(SDL_SCANCODE_R, SDL_SCANCODE_F));
    const float blend = 1.0f - std::exp(-kKeyRate * dt_seconds);
    const auto approach = [blend](const simd_float2 from, const simd_float2 to) {
        const simd_float2 next = from + (to - from) * blend;
        return simd_length(to) == 0.0f && simd_length(next) < 0.01f ? to : next;
    };
    m_pan = approach(m_pan, simd_clamp(pan, simd_make_float2(-1.0f, -1.0f), simd_make_float2(1.0f, 1.0f)));
    m_orbit = approach(m_orbit, orbit);
    out.stick = m_pan;
    out.left_stick = m_orbit;
    out.zoom = std::clamp(axis(SDL_SCANCODE_EQUALS, SDL_SCANCODE_MINUS) + axis(SDL_SCANCODE_PAGEUP, SDL_SCANCODE_PAGEDOWN),
                          -1.0f, 1.0f);
    out.time_steps = repeat_steps(m_forward, keys[SDL_SCANCODE_PERIOD], dt_seconds) -
                     repeat_steps(m_back, keys[SDL_SCANCODE_COMMA], dt_seconds);

    // Fire and fly at the mouse pointer.
    float x = 0.0f;
    float y = 0.0f;
    m_buttons = SDL_GetMouseState(&x, &y);
    if ((out.fire_charge || out.fire_nuke || out.fly_to_aim) && width > 0 && height > 0)
        out.pointer = simd_make_float2(2.0f * x / static_cast<float>(width) - 1.0f,
                                       1.0f - 2.0f * y / static_cast<float>(height));
    return out;
}

bool KeyboardMouse::used() const
{
    return m_used;
}

uint32_t KeyboardMouse::mouse_buttons() const
{
    return m_buttons;
}

} // namespace input

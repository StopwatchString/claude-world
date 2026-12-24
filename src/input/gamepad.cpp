#include "input/gamepad.h"

#include <algorithm>
#include <format>
#include <iostream>
#include <string_view>

namespace input {

namespace {

constexpr float kTriggerDeadzone = 0.05f;

/// @brief Which control each SDL button is.
struct ButtonControl {
    SDL_GamepadButton button;
    Control control;
};
constexpr ButtonControl kButtonControls[] = {
    {SDL_GAMEPAD_BUTTON_SOUTH, Control::South},
    {SDL_GAMEPAD_BUTTON_EAST, Control::East},
    {SDL_GAMEPAD_BUTTON_WEST, Control::West},
    {SDL_GAMEPAD_BUTTON_NORTH, Control::North},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, Control::LeftBumper},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, Control::RightBumper},
    {SDL_GAMEPAD_BUTTON_LEFT_STICK, Control::LeftStickClick},
    {SDL_GAMEPAD_BUTTON_RIGHT_STICK, Control::RightStickClick},
    {SDL_GAMEPAD_BUTTON_BACK, Control::View},
    {SDL_GAMEPAD_BUTTON_START, Control::Menu},
    {SDL_GAMEPAD_BUTTON_DPAD_UP, Control::DpadUp},
    {SDL_GAMEPAD_BUTTON_DPAD_DOWN, Control::DpadDown},
    {SDL_GAMEPAD_BUTTON_DPAD_LEFT, Control::DpadLeft},
    {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, Control::DpadRight},
};

/// @brief What is printed on a face button.
std::string_view face_label(SDL_Gamepad* pad, const SDL_GamepadButton button, const std::string_view fallback)
{
    switch (SDL_GetGamepadButtonLabel(pad, button)) {
    case SDL_GAMEPAD_BUTTON_LABEL_A: return "A";
    case SDL_GAMEPAD_BUTTON_LABEL_B: return "B";
    case SDL_GAMEPAD_BUTTON_LABEL_X: return "X";
    case SDL_GAMEPAD_BUTTON_LABEL_Y: return "Y";
    case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return "×";
    case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: return "○";
    case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: return "□";
    case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: return "△";
    default: return fallback;
    }
}

PadView read_pad(SDL_Gamepad* pad)
{
    const auto axis = [pad](const SDL_GamepadAxis a) {
        return std::max(static_cast<float>(SDL_GetGamepadAxis(pad, a)) / 32767.0f, -1.0f);
    };
    PadView view{.connected = true,
                 .held = 0,
                 .left = simd_make_float2(axis(SDL_GAMEPAD_AXIS_LEFTX), -axis(SDL_GAMEPAD_AXIS_LEFTY)),
                 .right = simd_make_float2(axis(SDL_GAMEPAD_AXIS_RIGHTX), -axis(SDL_GAMEPAD_AXIS_RIGHTY)),
                 .left_trigger = axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER),
                 .right_trigger = axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER),
                 .left_pad = simd_make_float2(0.0f, 0.0f),
                 .right_pad = simd_make_float2(0.0f, 0.0f),
                 .faces = {face_label(pad, SDL_GAMEPAD_BUTTON_SOUTH, "A"), face_label(pad, SDL_GAMEPAD_BUTTON_EAST, "B"),
                           face_label(pad, SDL_GAMEPAD_BUTTON_WEST, "X"),
                           face_label(pad, SDL_GAMEPAD_BUTTON_NORTH, "Y")}};
    for (const ButtonControl& b : kButtonControls)
        if (SDL_GetGamepadButton(pad, b.button))
            view.held |= control_bit(b.control);
    if (simd_length(shape_stick(view.left)) > 0.0f)
        view.held |= control_bit(Control::LeftStick);
    if (simd_length(shape_stick(view.right)) > 0.0f)
        view.held |= control_bit(Control::RightStick);
    if (view.left_trigger > kTriggerDeadzone)
        view.held |= control_bit(Control::LeftTrigger);
    if (view.right_trigger > kTriggerDeadzone)
        view.held |= control_bit(Control::RightTrigger);
    return view;
}

} // namespace

FrameInput gamepad_actions(const PadView& view, const uint32_t previous, Repeat& back, Repeat& forward,
                           const float dt_seconds)
{
    const auto down = [&view](const Control c) { return (view.held & control_bit(c)) != 0; };
    const auto pressed = [&](const Control c) { return down(c) && (previous & control_bit(c)) == 0; };
    const auto trigger = [](const float t) { return std::max(t - kTriggerDeadzone, 0.0f) / (1.0f - kTriggerDeadzone); };

    FrameInput out{};
    out.stick = shape_stick(view.right);
    out.left_stick = shape_stick(view.left);
    out.zoom = trigger(view.right_trigger) - trigger(view.left_trigger);
    out.aim_held = down(Control::LeftBumper);
    // The same with and without LB, so that you can fire while aiming.
    out.fire_charge = pressed(Control::South);
    out.fire_nuke = pressed(Control::RightBumper);
    out.reset = pressed(Control::View);
    out.cycle_panel = pressed(Control::Menu);
    const bool shifted = out.aim_held;
    if (shifted) {
        out.edit_steps = pressed(Control::East) ? 1 : 0;
        out.toggle_sky_markers = pressed(Control::West);
        out.toggle_grid_labels = pressed(Control::North);
        out.fly_to_aim = pressed(Control::RightStickClick);
        out.live_time = pressed(Control::DpadUp);
        out.centre_aim = pressed(Control::DpadDown);
        out.time_scale_change = (pressed(Control::DpadRight) ? 1 : 0) - (pressed(Control::DpadLeft) ? 1 : 0);
    } else {
        out.edit_steps = pressed(Control::East) ? -1 : 0;
        out.level_view = pressed(Control::West);
        out.cycle_grid = pressed(Control::North);
        out.toggle_north_lock = pressed(Control::RightStickClick);
        out.toggle_always_day = pressed(Control::LeftStickClick);
        out.toggle_borders = pressed(Control::DpadUp);
        out.cycle_terrain = pressed(Control::DpadDown);
    }
    out.time_steps = repeat_steps(forward, !shifted && down(Control::DpadRight), dt_seconds) -
                     repeat_steps(back, !shifted && down(Control::DpadLeft), dt_seconds);
    return out;
}

Gamepad::Gamepad()
{
    m_pads.reserve(4);
}

Gamepad::~Gamepad()
{
    for (SDL_Gamepad* pad : m_pads)
        SDL_CloseGamepad(pad);
}

FrameInput Gamepad::update(const std::span<const SDL_Event> events, const float dt_seconds)
{
    for (const SDL_Event& event : events) {
        if (event.type == SDL_EVENT_GAMEPAD_ADDED) {
            SDL_Gamepad* pad = SDL_OpenGamepad(event.gdevice.which);
            if (pad == nullptr || std::find(m_pads.begin(), m_pads.end(), pad) != m_pads.end())
                continue;
            const char* name = SDL_GetGamepadName(pad);
            std::cout << std::format("gamepad: opened {}\n", name != nullptr ? name : "controller");
            m_pads.emplace_back(pad);
        } else if (event.type == SDL_EVENT_GAMEPAD_REMOVED) {
            SDL_Gamepad* gone = SDL_GetGamepadFromID(event.gdevice.which);
            if (std::erase(m_pads, gone) != 0)
                SDL_CloseGamepad(gone);
        }
    }
    if (m_pads.empty()) {
        m_view = PadView{};
        m_previous = 0;
        return FrameInput{};
    }
    // With several connected, listen to whichever is being used.
    m_view = read_pad(m_pads.front());
    for (size_t i = 1; i < m_pads.size() && m_view.held == 0; ++i) {
        const PadView other = read_pad(m_pads[i]);
        if (other.held == 0)
            continue;
        m_view = other;
        std::swap(m_pads.front(), m_pads[i]);
        break;
    }
    const FrameInput out = gamepad_actions(m_view, m_previous, m_back, m_forward, dt_seconds);
    m_previous = m_view.held;
    return out;
}

void Gamepad::rumble(const float strength, const uint32_t milliseconds)
{
    const uint16_t level = static_cast<uint16_t>(std::clamp(strength, 0.0f, 1.0f) * 65535.0f);
    if (!m_pads.empty())
        SDL_RumbleGamepad(m_pads.front(), level, level, milliseconds); // fails harmlessly without motors
}

const PadView& Gamepad::view() const
{
    return m_view;
}

} // namespace input

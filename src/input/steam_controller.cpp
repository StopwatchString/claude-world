#include "input/steam_controller.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>
#include <iostream>

namespace input {

namespace {

constexpr float kReconnectSeconds = 3.0f;
constexpr uint32_t kMinTicksAcrossPad = 10;
constexpr uint32_t kMaxTicksAcrossPad = 400;
constexpr float kSensitivityStep = 1.25f;
constexpr uint16_t kTickOnUs = 250;     ///< one detent pulse
constexpr uint16_t kMinTickGapUs = 150; ///< keep bursts distinguishable
constexpr uint16_t kMaxTicksPerFrame = 32;
constexpr float kEditTick = 0.5f; ///< left pad travel per undo/redo step (4 across the pad)

/// @brief True if `button` went down this frame.
bool pressed(const uint32_t now, const uint32_t before, const sc::Button button)
{
    const uint32_t bit = sc::buttonBit(button);
    return (now & bit) != 0 && (before & bit) == 0;
}

/// @brief Which control each button is, for the on-screen diagram.
struct ButtonControl {
    sc::Button button;
    Control control;
};
constexpr ButtonControl kButtonControls[] = {
    {sc::Button::A, Control::South},
    {sc::Button::B, Control::East},
    {sc::Button::X, Control::West},
    {sc::Button::Y, Control::North},
    {sc::Button::Menu, Control::Menu},
    {sc::Button::Select, Control::View},
    {sc::Button::LeftShoulder, Control::LeftBumper},
    {sc::Button::RightShoulder, Control::RightBumper},
    {sc::Button::L4, Control::L4},
    {sc::Button::L5, Control::L5},
    {sc::Button::R4, Control::R4},
    {sc::Button::R5, Control::R5},
    {sc::Button::LeftStickClick, Control::LeftStickClick},
    {sc::Button::RightStickClick, Control::RightStickClick},
    {sc::Button::DpadUp, Control::DpadUp},
    {sc::Button::DpadDown, Control::DpadDown},
    {sc::Button::DpadLeft, Control::DpadLeft},
    {sc::Button::DpadRight, Control::DpadRight},
};

simd_float2 to_float2(const sc::Vec2 v)
{
    return simd_make_float2(v.x, v.y);
}

PadView make_view(const sc::State& state, const bool connected)
{
    PadView view{.connected = connected,
                 .held = 0,
                 .left = to_float2(state.leftStick),
                 .right = to_float2(state.rightStick),
                 .left_trigger = state.leftTrigger,
                 .right_trigger = state.rightTrigger,
                 .left_pad = to_float2(state.leftTrackpad.pos),
                 .right_pad = to_float2(state.rightTrackpad.pos),
                 .faces = {"A", "B", "X", "Y"}};
    for (const ButtonControl& b : kButtonControls)
        if ((state.buttons & sc::buttonBit(b.button)) != 0)
            view.held |= control_bit(b.control);
    const auto mark = [&view](const bool used, const Control control) {
        if (used)
            view.held |= control_bit(control);
    };
    mark(simd_length(shape_stick(view.left)) > 0.0f, Control::LeftStick);
    mark(simd_length(shape_stick(view.right)) > 0.0f, Control::RightStick);
    mark(view.left_trigger > 0.05f, Control::LeftTrigger);
    mark(view.right_trigger > 0.05f, Control::RightTrigger);
    mark(state.leftTrackpad.touched, Control::LeftPad);
    mark(state.rightTrackpad.touched, Control::RightPad);
    return view;
}

} // namespace

SteamController::SteamController() = default;
SteamController::~SteamController() = default;
SteamController::SteamController(SteamController&& other) noexcept = default;

SteamController& SteamController::operator=(SteamController&& other) noexcept
{
    if (this != &other) {
        m_controller = std::move(other.m_controller);
        m_reconnect_timer = other.m_reconnect_timer;
        m_ticks_across_pad = other.m_ticks_across_pad;
        m_prev_buttons = other.m_prev_buttons;
        m_right_pad = other.m_right_pad;
        m_left_pad = other.m_left_pad;
        m_view = other.m_view;
    }
    return *this;
}

FrameInput SteamController::update(const float dt_seconds)
{
    FrameInput out{};
    if (!m_controller) {
        m_reconnect_timer -= dt_seconds;
        if (m_reconnect_timer > 0.0f)
            return out;
        m_reconnect_timer = kReconnectSeconds;
        m_controller = sc::Controller::open("");
        if (!m_controller)
            return out;
        std::cout << std::format("controller: opened {}\n", m_controller->devicePath());
    }

    sc::State state{};
    static_cast<void>(m_controller->poll(state)); // state is valid even if unchanged

    m_view = make_view(state, true);
    out.stick = shape_stick(m_view.right);
    out.left_stick = shape_stick(m_view.left);
    out.zoom = state.rightTrigger - state.leftTrigger;
    const float tick = tick_length();
    out.aim_held = (state.buttons & sc::buttonBit(sc::Button::L4)) != 0;
    if (out.aim_held) {
        // Aiming: the right pad is an absolute pointer, not detents.
        out.aim_pad_touched = state.rightTrackpad.touched;
        out.aim_pad = simd_make_float2(state.rightTrackpad.pos.x, state.rightTrackpad.pos.y);
        m_right_pad.was_touched = false;
    } else {
        const simd_int2 orbit =
            track_pad(state.rightTrackpad, sc::Pad::Right, dt_seconds, m_right_pad, simd_make_float2(tick, tick));
        out.pad_steps_x = orbit.x;
        out.pad_steps_y = orbit.y;
    }
    const simd_int2 left =
        track_pad(state.leftTrackpad, sc::Pad::Left, dt_seconds, m_left_pad, simd_make_float2(tick, kEditTick));
    out.time_steps = left.x;
    out.edit_steps = left.y;

    // Buttons.
    out.reset = pressed(state.buttons, m_prev_buttons, sc::Button::A);
    out.live_time = pressed(state.buttons, m_prev_buttons, sc::Button::B);
    out.toggle_borders = pressed(state.buttons, m_prev_buttons, sc::Button::DpadRight);
    if (pressed(state.buttons, m_prev_buttons, sc::Button::DpadLeft))
        out.time_scale_change = 1;
    out.cycle_grid = pressed(state.buttons, m_prev_buttons, sc::Button::Y);
    out.level_view = pressed(state.buttons, m_prev_buttons, sc::Button::X);
    out.cycle_panel = pressed(state.buttons, m_prev_buttons, sc::Button::Menu);
    out.toggle_sky_markers = pressed(state.buttons, m_prev_buttons, sc::Button::LeftShoulder);
    out.toggle_grid_labels = pressed(state.buttons, m_prev_buttons, sc::Button::RightShoulder);
    out.cycle_terrain = pressed(state.buttons, m_prev_buttons, sc::Button::Select);
    out.fire_charge = pressed(state.buttons, m_prev_buttons, sc::Button::R4);
    out.fire_nuke = pressed(state.buttons, m_prev_buttons, sc::Button::R5);
    out.fly_to_aim = pressed(state.buttons, m_prev_buttons, sc::Button::L5);
    out.toggle_always_day = pressed(state.buttons, m_prev_buttons, sc::Button::LeftStickClick);
    out.toggle_north_lock = pressed(state.buttons, m_prev_buttons, sc::Button::RightStickClick);
    const bool up = pressed(state.buttons, m_prev_buttons, sc::Button::DpadUp);
    const bool down = pressed(state.buttons, m_prev_buttons, sc::Button::DpadDown);
    if (up || down) {
        const float scaled = static_cast<float>(m_ticks_across_pad) * (up ? kSensitivityStep : 1.0f / kSensitivityStep);
        m_ticks_across_pad = std::clamp(static_cast<uint32_t>(std::lround(scaled)), kMinTicksAcrossPad,
                                        kMaxTicksAcrossPad);
        static_cast<void>(m_controller->pulse(sc::Pad::Both, 400));
    }
    m_prev_buttons = state.buttons;
    return out;
}

simd_int2 SteamController::track_pad(const sc::TrackpadState& pad, const sc::Pad side, const float dt_seconds,
                                    PadDetents& detents, const simd_float2 tick)
{
    const simd_float2 pos = simd_make_float2(pad.pos.x, pad.pos.y);
    if (!pad.touched) {
        detents.was_touched = false;
        return simd_make_int2(0, 0);
    }
    if (!detents.was_touched) {
        // New touch: start measuring from here, never jump.
        detents.was_touched = true;
        detents.last = pos;
        detents.accum = simd_make_float2(0.0f, 0.0f);
        return simd_make_int2(0, 0);
    }

    detents.accum += pos - detents.last;
    detents.last = pos;

    const float steps_x = std::trunc(detents.accum.x / tick.x);
    const float steps_y = std::trunc(detents.accum.y / tick.y);
    detents.accum.x -= steps_x * tick.x;
    detents.accum.y -= steps_y * tick.y;

    const uint32_t ticks = static_cast<uint32_t>(std::fabs(steps_x) + std::fabs(steps_y));
    if (ticks != 0 && m_controller) {
        // One pulse per tick, spread across the frame so a fast swipe still
        // feels like a run of detents rather than one buzz.
        const uint16_t count = static_cast<uint16_t>(std::min<uint32_t>(ticks, kMaxTicksPerFrame));
        const float frame_us = dt_seconds * 1.0e6f;
        const float gap = frame_us / static_cast<float>(count) - static_cast<float>(kTickOnUs);
        const uint16_t gap_us =
            static_cast<uint16_t>(std::clamp(gap, static_cast<float>(kMinTickGapUs), 20000.0f));
        static_cast<void>(m_controller->pulse(side, kTickOnUs, gap_us, count));
    }
    return simd_make_int2(static_cast<int32_t>(steps_x), static_cast<int32_t>(steps_y));
}

void SteamController::rumble(const uint16_t on_us, const uint16_t off_us, const uint16_t count)
{
    if (m_controller)
        static_cast<void>(m_controller->pulse(sc::Pad::Both, on_us, off_us, count));
}

bool SteamController::connected() const
{
    return m_controller.has_value();
}

const PadView& SteamController::view() const
{
    return m_view;
}

uint32_t SteamController::ticks_across_pad() const
{
    return m_ticks_across_pad;
}

float SteamController::tick_length() const
{
    return 2.0f / static_cast<float>(m_ticks_across_pad); // pad spans -1..1
}

} // namespace input

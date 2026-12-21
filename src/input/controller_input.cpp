#include "input/controller_input.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>
#include <iostream>

namespace input {

namespace {

constexpr float kReconnectSeconds = 3.0f;
constexpr float kStickDeadzone = 0.12f;
constexpr uint32_t kMinTicksAcrossPad = 10;
constexpr uint32_t kMaxTicksAcrossPad = 400;
constexpr float kSensitivityStep = 1.25f;
constexpr uint16_t kTickOnUs = 250;     ///< one detent pulse
constexpr uint16_t kMinTickGapUs = 150; ///< keep bursts distinguishable
constexpr uint16_t kMaxTicksPerFrame = 32;

/// @brief True if `button` went down this frame.
bool pressed(const uint32_t now, const uint32_t before, const sc::Button button)
{
    const uint32_t bit = sc::buttonBit(button);
    return (now & bit) != 0 && (before & bit) == 0;
}

/// @brief Applies a radial deadzone and a squared response curve to a stick.
simd_float2 shape_stick(const sc::Vec2 stick)
{
    const simd_float2 v = simd_make_float2(stick.x, stick.y);
    const float length = simd_length(v);
    if (length <= kStickDeadzone)
        return simd_make_float2(0.0f, 0.0f);
    const float scaled = std::min(1.0f, (length - kStickDeadzone) / (1.0f - kStickDeadzone));
    return v / length * (scaled * scaled);
}

} // namespace

ControllerInput::ControllerInput() = default;
ControllerInput::~ControllerInput() = default;
ControllerInput::ControllerInput(ControllerInput&& other) noexcept = default;

ControllerInput& ControllerInput::operator=(ControllerInput&& other) noexcept
{
    if (this != &other) {
        m_controller = std::move(other.m_controller);
        m_reconnect_timer = other.m_reconnect_timer;
        m_ticks_across_pad = other.m_ticks_across_pad;
        m_prev_buttons = other.m_prev_buttons;
        m_pad_was_touched = other.m_pad_was_touched;
        m_pad_last = other.m_pad_last;
        m_pad_accum = other.m_pad_accum;
    }
    return *this;
}

FrameInput ControllerInput::update(const float dt_seconds)
{
    FrameInput out{.stick = simd_make_float2(0.0f, 0.0f),
                   .pad_steps_x = 0,
                   .pad_steps_y = 0,
                   .zoom = 0.0f,
                   .reset = false,
                   .toggle_grid = false};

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

    out.stick = shape_stick(state.rightStick);
    out.zoom = state.rightTrigger - state.leftTrigger;
    apply_trackpad(state.rightTrackpad, dt_seconds, out);

    // Buttons.
    out.reset = pressed(state.buttons, m_prev_buttons, sc::Button::A);
    out.toggle_grid = pressed(state.buttons, m_prev_buttons, sc::Button::Y);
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

void ControllerInput::apply_trackpad(const sc::TrackpadState& pad, const float dt_seconds,
                                     FrameInput& out)
{
    const simd_float2 pos = simd_make_float2(pad.pos.x, pad.pos.y);
    if (!pad.touched) {
        m_pad_was_touched = false;
        return;
    }
    if (!m_pad_was_touched) {
        // New touch: start measuring from here, never jump.
        m_pad_was_touched = true;
        m_pad_last = pos;
        m_pad_accum = simd_make_float2(0.0f, 0.0f);
        return;
    }

    m_pad_accum += pos - m_pad_last;
    m_pad_last = pos;

    const float tick = tick_length();
    const float steps_x = std::trunc(m_pad_accum.x / tick);
    const float steps_y = std::trunc(m_pad_accum.y / tick);
    m_pad_accum.x -= steps_x * tick;
    m_pad_accum.y -= steps_y * tick;

    out.pad_steps_x += static_cast<int32_t>(steps_x);
    out.pad_steps_y += static_cast<int32_t>(steps_y);

    const uint32_t ticks = static_cast<uint32_t>(std::fabs(steps_x) + std::fabs(steps_y));
    if (ticks == 0 || !m_controller)
        return;
    // One pulse per tick, spread across the frame so a fast swipe still
    // feels like a run of detents rather than one buzz.
    const uint16_t count = static_cast<uint16_t>(std::min<uint32_t>(ticks, kMaxTicksPerFrame));
    const float frame_us = dt_seconds * 1.0e6f;
    const float gap = frame_us / static_cast<float>(count) - static_cast<float>(kTickOnUs);
    const uint16_t gap_us = static_cast<uint16_t>(std::clamp(gap, static_cast<float>(kMinTickGapUs), 20000.0f));
    static_cast<void>(m_controller->pulse(sc::Pad::Right, kTickOnUs, gap_us, count));
}

bool ControllerInput::connected() const
{
    return m_controller.has_value();
}

uint32_t ControllerInput::ticks_across_pad() const
{
    return m_ticks_across_pad;
}

float ControllerInput::tick_length() const
{
    return 2.0f / static_cast<float>(m_ticks_across_pad); // pad spans -1..1
}

} // namespace input

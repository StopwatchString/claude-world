#ifndef CLAUDE_WORLD_INPUT_FRAME_INPUT_H
#define CLAUDE_WORLD_INPUT_FRAME_INPUT_H

#include <simd/simd.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace input {

/// @brief What the user asked for during one frame, whatever they hold in
///        their hands. Directions use "grab the planet" semantics: +x moves
///        the surface facing the camera right on screen, +y moves it up.
///        Value-initialized (`FrameInput{}`) = nothing.
struct FrameInput {
    simd_float2 stick;   ///< pan (or move the crosshair while aim_held), -1..1 per axis
    simd_float2 left_stick; ///< heading (x) and tilt (y), -1..1 per axis
    simd_float2 drag_pan;   ///< ground dragged by the mouse, in window heights
    simd_float2 drag_orbit; ///< heading and tilt change by the mouse, degrees
    int32_t pad_steps_x; ///< trackpad detents crossed this frame
    int32_t pad_steps_y;
    int32_t time_steps;  ///< + = forward in time
    int32_t time_scale_change; ///< next (1) or previous (-1) time step size
    float zoom;          ///< rate, -1..1 (+ = closer)
    float zoom_steps;    ///< mouse wheel notches (+ = closer)
    bool reset;          ///< restore the initial camera
    bool live_time;      ///< jump back to the live UTC clock
    bool cycle_grid;     ///< grid off / degrees / degrees + minutes + seconds
    bool level_view;     ///< heading north, look straight down
    bool cycle_panel;    ///< controls + status / status only / nothing
    bool toggle_sky_markers; ///< Sun/Moon highlights
    bool toggle_grid_labels; ///< lat/long labels
    bool cycle_terrain;      ///< terrain exaggeration 1x/2x/5x/10x/off
    bool fire_charge;        ///< demolition charge at the crosshair
    bool fire_nuke;          ///< tactical nuke at the crosshair
    bool aim_held;           ///< the pan stick / pad moves the crosshair instead
    bool aim_pad_touched;    ///< while aiming: finger on the right pad
    simd_float2 aim_pad;     ///< while aiming: right pad position, -1..1 (y up)
    bool centre_aim;         ///< put the crosshair back in the middle
    bool fly_to_aim;         ///< move the focus to the crosshair
    std::optional<simd_float2> pointer; ///< fire / fly here instead of the crosshair (NDC, y up)
    bool toggle_always_day;
    bool toggle_north_lock;
    bool toggle_borders;     ///< country borders and names
    int32_t edit_steps;      ///< + redo, - undo
    bool toggle_fullscreen;
    bool quit;
};

/// @brief The kinds of input device, for choosing which controls to show.
enum class Device : int8_t {
    Unset = 0,
    KeyboardMouse,
    Gamepad,
    SteamController,
    Size,
};

/// @brief Name used on the command line.
[[nodiscard]] constexpr std::string_view enum_to_string(const Device device)
{
    switch (device) {
    case Device::KeyboardMouse: return "keyboard";
    case Device::Gamepad: return "gamepad";
    case Device::SteamController: return "steam";
    case Device::Unset:
    case Device::Size: break;
    }
    return "unset";
}

/// @brief Inverse of enum_to_string(Device).
[[nodiscard]] constexpr std::optional<Device> string_to_device(const std::string_view s)
{
    for (const Device device : {Device::KeyboardMouse, Device::Gamepad, Device::SteamController})
        if (s == enum_to_string(device))
            return device;
    return std::nullopt;
}

/// @brief The physical controls of a gamepad or Steam Controller. Face
///        buttons are named by position (Xbox: South = A, East = B, West = X,
///        North = Y).
enum class Control : int8_t {
    Unset = 0,
    South,
    East,
    West,
    North,
    LeftBumper,
    RightBumper,
    LeftTrigger,
    RightTrigger,
    LeftStick,
    RightStick,
    LeftStickClick,
    RightStickClick,
    View,
    Menu,
    DpadUp,
    DpadDown,
    DpadLeft,
    DpadRight,
    L4,
    L5,
    R4,
    R5,
    LeftPad,
    RightPad,
    Size,
};

/// @brief A set of controls as bits.
[[nodiscard]] constexpr uint32_t control_bit(const Control control)
{
    return 1u << static_cast<uint32_t>(control);
}

/// @brief Live state of a gamepad or Steam Controller, for drawing it.
struct PadView {
    bool connected;
    uint32_t held;    ///< control_bit() of everything in use
    simd_float2 left; ///< raw stick positions, y up
    simd_float2 right;
    float left_trigger;
    float right_trigger;
    simd_float2 left_pad; ///< finger positions, y up
    simd_float2 right_pad;
    std::array<std::string_view, 4> faces; ///< printed on South, East, West, North
};

/// @brief Live state of all input devices, for the on-screen help.
struct InputView {
    Device device; ///< used last
    PadView gamepad;
    PadView steam;
    bool steam_supported;       ///< this build can read a Steam Controller directly
    std::span<const bool> keys; ///< by SDL_Scancode; may be empty
    uint32_t mouse_buttons;     ///< SDL_BUTTON_*MASK
    uint32_t revision;          ///< changes whenever anything above does
};

/// @brief Radial deadzone and a squared response curve for a stick.
[[nodiscard]] inline simd_float2 shape_stick(const simd_float2 v)
{
    constexpr float kDeadzone = 0.12f;
    const float length = simd_length(v);
    if (length <= kDeadzone)
        return simd_make_float2(0.0f, 0.0f);
    const float scaled = std::fmin(1.0f, (length - kDeadzone) / (1.0f - kDeadzone));
    return v / length * (scaled * scaled);
}

/// @brief Auto-repeat state of a held button.
struct Repeat {
    bool was_down;
    float timer;
};

/// @brief Steps for a button that repeats while held: one at once, then more
///        after a pause.
[[nodiscard]] inline int32_t repeat_steps(Repeat& state, const bool down, const float dt_seconds)
{
    constexpr float kFirstPause = 0.35f;
    constexpr float kInterval = 0.05f;
    if (!down) {
        state = Repeat{};
        return 0;
    }
    if (!state.was_down) {
        state = Repeat{.was_down = true, .timer = kFirstPause};
        return 1;
    }
    int32_t steps = 0;
    for (state.timer -= dt_seconds; state.timer <= 0.0f && steps < 10; state.timer += kInterval)
        ++steps;
    return steps;
}

} // namespace input

#endif // CLAUDE_WORLD_INPUT_FRAME_INPUT_H

#ifndef WORLD_RENDERER_INPUT_CONTROLLER_INPUT_H
#define WORLD_RENDERER_INPUT_CONTROLLER_INPUT_H

#include "sc/sc.hpp"

#include <simd/simd.h>

#include <cstdint>
#include <optional>

namespace input {

/// @brief What the controller asked for during one frame. Directions use
///        "grab the planet" semantics: +x moves the surface facing the camera
///        right on screen, +y moves it up.
struct FrameInput {
    simd_float2 stick;   ///< right stick after deadzone/curve, -1..1 per axis
    simd_float2 left_stick; ///< left stick after deadzone/curve, -1..1 per axis
    int32_t pad_steps_x; ///< right trackpad detents crossed this frame
    int32_t pad_steps_y;
    int32_t time_steps;  ///< left trackpad detents along x (+ = forward in time)
    int32_t time_scale_change; ///< D-pad left: 1 = next time step size
    float zoom;          ///< right trigger - left trigger, -1..1 (+ = closer)
    bool reset;          ///< A: restore the initial camera
    bool live_time;      ///< B: jump back to the live UTC clock
    bool cycle_grid;     ///< Y: grid off / degrees / degrees + minutes + seconds
    bool level_view;     ///< X: heading north, look straight down
    bool cycle_panel;    ///< Menu: status + controls / status only / no panel
    bool toggle_sky_markers; ///< left bumper: Sun/Moon highlights
    bool toggle_grid_labels; ///< right bumper: lat/long labels
    bool cycle_terrain;      ///< View button: terrain exaggeration 1x/2x/5x/10x/off
    bool fire_charge;        ///< R4: demolition charge at the crosshair
    bool fire_nuke;          ///< R5: tactical nuke at the crosshair
    bool aim_held;           ///< L4 held: right stick / right pad move the crosshair
    bool aim_pad_touched;    ///< while aiming: finger on the right pad
    simd_float2 aim_pad;     ///< while aiming: right pad position, -1..1 (y up)
    bool fly_to_aim;         ///< L5: move the focus to the crosshair
    bool toggle_always_day;  ///< left stick click
    bool toggle_north_lock;  ///< right stick click
    bool toggle_borders;     ///< D-pad right: country borders and names
    int32_t edit_steps;      ///< left pad up/down detents: + redo, - undo
};

/// @brief Detent tracking state for one trackpad.
struct PadDetents {
    bool was_touched;
    simd_float2 last;  ///< finger position last frame
    simd_float2 accum; ///< travel not yet turned into whole ticks
};

/// @brief Turns Steam Controller state into camera and time input.
///
/// Trackpads are segmented ("detent") inputs: finger travel accumulates, and
/// every `tick_length()` of travel along an axis emits exactly one step plus
/// one haptic tick on that pad, so every click you feel is one step.
/// Right stick and right trackpad: pan the focus. Left stick: heading/tilt.
/// Left trackpad left/right: time. Triggers: zoom. D-pad up/down: ticks
/// across the pad (sensitivity); D-pad left: time step size; D-pad right:
/// country borders and names.
/// A: reset camera; B: live time; X: level view; Y: grid; Menu: panel;
/// left bumper: Sun/Moon highlights; right bumper: grid labels; View:
/// terrain exaggeration; R4/R5: charge/nuke; hold L4: aim; L5: fly to the
/// crosshair; stick clicks: always-day / north lock; left pad up/down:
/// redo/undo.
/// If no controller is connected, it retries opening one every few seconds.
class ControllerInput final {
public:
    ControllerInput();
    ~ControllerInput();

    ControllerInput(const ControllerInput& other) = delete;
    ControllerInput& operator=(const ControllerInput& other) = delete;

    ControllerInput(ControllerInput&& other) noexcept;
    ControllerInput& operator=(ControllerInput&& other) noexcept;

    /// @brief Polls the controller and returns this frame's input.
    /// @param dt_seconds Time since the previous update.
    [[nodiscard]] FrameInput update(float dt_seconds);

    /// @brief True if a controller is open.
    [[nodiscard]] bool connected() const;

    /// @brief A strong buzz on both pads (explosions).
    void rumble(uint16_t on_us, uint16_t off_us, uint16_t count);

    /// @brief Number of ticks across the full trackpad width (sensitivity).
    [[nodiscard]] uint32_t ticks_across_pad() const;

private:
    /// @brief Trackpad travel (normalized pad units) per tick.
    [[nodiscard]] float tick_length() const;

    /// @brief Converts travel on one trackpad into whole ticks and fires one
    ///        haptic pulse per tick on that pad.
    /// @return Ticks crossed along x and y this frame (signed).
    /// @param tick Travel per tick along x and y (pad units).
    [[nodiscard]] simd_int2 track_pad(const sc::TrackpadState& pad, sc::Pad side, float dt_seconds,
                                      PadDetents& detents, simd_float2 tick);

    std::optional<sc::Controller> m_controller;
    float m_reconnect_timer = 0.0f;
    uint32_t m_ticks_across_pad = 60;
    uint32_t m_prev_buttons = 0;
    PadDetents m_right_pad = {};
    PadDetents m_left_pad = {};
};

} // namespace input

#endif // WORLD_RENDERER_INPUT_CONTROLLER_INPUT_H

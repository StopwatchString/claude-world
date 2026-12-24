#ifndef CLAUDE_WORLD_INPUT_STEAM_CONTROLLER_H
#define CLAUDE_WORLD_INPUT_STEAM_CONTROLLER_H

#include "input/frame_input.h"

#include "sc/sc.hpp"

#include <simd/simd.h>

#include <cstdint>
#include <optional>

namespace input {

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
class SteamController final {
public:
    SteamController();
    ~SteamController();

    SteamController(const SteamController& other) = delete;
    SteamController& operator=(const SteamController& other) = delete;

    SteamController(SteamController&& other) noexcept;
    SteamController& operator=(SteamController&& other) noexcept;

    /// @brief Polls the controller and returns this frame's input.
    /// @param dt_seconds Time since the previous update.
    [[nodiscard]] FrameInput update(float dt_seconds);

    /// @brief True if a controller is open.
    [[nodiscard]] bool connected() const;

    /// @brief What is being pressed and touched, as of the last update().
    [[nodiscard]] const PadView& view() const;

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
    PadView m_view = {};
};

} // namespace input

#endif // CLAUDE_WORLD_INPUT_STEAM_CONTROLLER_H

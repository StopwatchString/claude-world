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
    simd_float2 stick; ///< right stick after deadzone/curve, -1..1 per axis
    int32_t pad_steps_x; ///< whole trackpad detents crossed this frame
    int32_t pad_steps_y;
    float zoom;          ///< right trigger - left trigger, -1..1 (+ = closer)
    bool reset;          ///< A: restore the initial camera
    bool toggle_grid;    ///< Y: lat/long lines and sub-solar/lunar markers
};

/// @brief Turns Steam Controller state into rotation input.
///
/// Right stick: continuous motion, reported as a shaped -1..1 value.
/// Right trackpad: segmented ("detent") motion. Finger travel accumulates,
/// and every `tick_length()` of travel along an axis emits exactly one step
/// plus one haptic tick on the right pad, so every click you feel is one
/// step on screen. Triggers zoom. D-pad up/down changes the number of ticks
/// across the pad (sensitivity); A resets the camera; Y toggles the grid.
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

    /// @brief Number of ticks across the full trackpad width (sensitivity).
    [[nodiscard]] uint32_t ticks_across_pad() const;

private:
    /// @brief Trackpad travel (normalized pad units) per tick.
    [[nodiscard]] float tick_length() const;

    /// @brief Converts trackpad travel into whole ticks and fires the haptic
    ///        pulses for them. Adds the resulting steps to `out`.
    void apply_trackpad(const sc::TrackpadState& pad, float dt_seconds, FrameInput& out);

    std::optional<sc::Controller> m_controller;
    float m_reconnect_timer = 0.0f;
    uint32_t m_ticks_across_pad = 60;
    uint32_t m_prev_buttons = 0;
    bool m_pad_was_touched = false;
    simd_float2 m_pad_last = {0.0f, 0.0f};
    simd_float2 m_pad_accum = {0.0f, 0.0f};
};

} // namespace input

#endif // WORLD_RENDERER_INPUT_CONTROLLER_INPUT_H

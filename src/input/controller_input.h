#ifndef WORLD_RENDERER_INPUT_CONTROLLER_INPUT_H
#define WORLD_RENDERER_INPUT_CONTROLLER_INPUT_H

#include "sc/sc.hpp"

#include <simd/simd.h>

#include <cstdint>
#include <optional>

namespace input {

/// @brief What the controller asked for during one frame.
struct FrameInput {
    float yaw_deg;   ///< rotate about the view's up axis; + moves the front surface right
    float pitch_deg; ///< rotate about the view's right axis; + moves the front surface up
    bool reset;      ///< restore the initial orientation
};

/// @brief Turns Steam Controller state into rotation input.
///
/// Right stick: continuous rotation, rate proportional to deflection.
/// Right trackpad: segmented ("detent") rotation. Finger travel accumulates,
/// and every `tick_length()` of travel along an axis emits exactly one
/// `kDegreesPerTick` step plus one haptic tick on the right pad, so every
/// click you feel is one step on screen. D-pad up/down changes the number of
/// ticks across the pad (sensitivity); A resets the orientation.
/// If no controller is connected, it retries opening one every few seconds.
class ControllerInput final {
public:
    static constexpr float kDegreesPerTick = 1.0f;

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
    ///        pulses for them. Adds the resulting rotation to `out`.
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

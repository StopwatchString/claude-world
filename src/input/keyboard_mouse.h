#ifndef CLAUDE_WORLD_INPUT_KEYBOARD_MOUSE_H
#define CLAUDE_WORLD_INPUT_KEYBOARD_MOUSE_H

#include "input/frame_input.h"

#include <SDL3/SDL.h>

#include <cstdint>
#include <span>

namespace input {

/// @brief Keyboard and mouse. Keys are positions on a US keyboard; the help
///        card (ui/help_card.cpp) shows what each does.
class KeyboardMouse final {
public:
    KeyboardMouse() = default;
    ~KeyboardMouse() = default;

    KeyboardMouse(const KeyboardMouse& other) = delete;
    KeyboardMouse& operator=(const KeyboardMouse& other) = delete;

    KeyboardMouse(KeyboardMouse&& other) = delete;
    KeyboardMouse& operator=(KeyboardMouse&& other) = delete;

    /// @param events Everything that happened since the last update.
    /// @param mouse_taken The mouse is over the user interface: ignore new
    ///        clicks and the wheel.
    [[nodiscard]] FrameInput update(std::span<const SDL_Event> events, bool mouse_taken, float dt_seconds);

    /// @brief True if a key, a mouse button or the wheel was used in the last
    ///        update(). Merely moving the mouse does not count.
    [[nodiscard]] bool used() const;

    /// @brief Mouse buttons down (SDL_BUTTON_*MASK).
    [[nodiscard]] uint32_t mouse_buttons() const;

private:
    bool m_used = false;
    bool m_panning = false;  ///< left button went down on the globe
    bool m_orbiting = false; ///< right (or middle) button did
    uint32_t m_buttons = 0;
    float m_wheel = 0.0f; ///< notches not yet zoomed (smooths the wheel)
    simd_float2 m_pan = {0.0f, 0.0f}; ///< smoothed key directions
    simd_float2 m_orbit = {0.0f, 0.0f};
    Repeat m_back = {};
    Repeat m_forward = {};
};

} // namespace input

#endif // CLAUDE_WORLD_INPUT_KEYBOARD_MOUSE_H

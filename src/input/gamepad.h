#ifndef CLAUDE_WORLD_INPUT_GAMEPAD_H
#define CLAUDE_WORLD_INPUT_GAMEPAD_H

#include "input/frame_input.h"

#include <SDL3/SDL.h>

#include <cstdint>
#include <span>
#include <vector>

namespace input {

/// @brief Xbox-style controllers (and everything else SDL maps to that
///        layout). There are more actions than buttons, so holding LB gives
///        most buttons a second one; the help card (ui/help_card.cpp) lists
///        both sets.
class Gamepad final {
public:
    Gamepad();
    ~Gamepad();

    Gamepad(const Gamepad& other) = delete;
    Gamepad& operator=(const Gamepad& other) = delete;

    Gamepad(Gamepad&& other) = delete;
    Gamepad& operator=(Gamepad&& other) = delete;

    /// @brief Handles controllers being plugged in and out, and returns this
    ///        frame's input from the one used last.
    [[nodiscard]] FrameInput update(std::span<const SDL_Event> events, float dt_seconds);

    /// @brief Shakes the controller (explosions).
    void rumble(float strength, uint32_t milliseconds);

    [[nodiscard]] const PadView& view() const;

private:
    std::vector<SDL_Gamepad*> m_pads; ///< open; the one in use comes first
    uint32_t m_previous = 0;          ///< controls held last frame
    Repeat m_back = {};
    Repeat m_forward = {};
    PadView m_view = {};
};

/// @brief Turns a pad's state into actions.
/// @param view State now.
/// @param previous PadView::held of the frame before.
[[nodiscard]] FrameInput gamepad_actions(const PadView& view, uint32_t previous, Repeat& back, Repeat& forward,
                                         float dt_seconds);

} // namespace input

#endif // CLAUDE_WORLD_INPUT_GAMEPAD_H

#ifndef CLAUDE_WORLD_INPUT_INPUT_H
#define CLAUDE_WORLD_INPUT_INPUT_H

#include "input/frame_input.h"
#include "input/gamepad.h"
#include "input/keyboard_mouse.h"
#ifdef CW_STEAM_CONTROLLER
#include "input/steam_controller.h"
#endif

#include <SDL3/SDL.h>

#include <cstdint>
#include <span>

namespace input {

/// @brief All input devices at once. Any of them can be used at any time; the
///        one used last decides which controls are shown.
class Input final {
public:
    Input() = default;
    ~Input() = default;

    Input(const Input& other) = delete;
    Input& operator=(const Input& other) = delete;

    Input(Input&& other) = delete;
    Input& operator=(Input&& other) = delete;

    /// @brief Collects this frame's input.
    /// @param events Window system events since the last update.
    /// @param mouse_taken The mouse is over the user interface.
    [[nodiscard]] FrameInput update(std::span<const SDL_Event> events, bool mouse_taken, float dt_seconds);

    /// @brief Shakes whatever can shake.
    /// @param nuke A big explosion rather than a small one.
    void rumble(bool nuke);

    /// @brief State of the devices as of the last update().
    [[nodiscard]] const InputView& view() const;

    /// @brief Steam Controller trackpad sensitivity (ticks across the pad).
    [[nodiscard]] uint32_t ticks_across_pad() const;

private:
    KeyboardMouse m_keyboard_mouse;
    Gamepad m_gamepad;
#ifdef CW_STEAM_CONTROLLER
    SteamController m_steam;
#endif
    InputView m_view = {};
};

/// @brief Both inputs together.
[[nodiscard]] FrameInput merge(const FrameInput& a, const FrameInput& b);

} // namespace input

#endif // CLAUDE_WORLD_INPUT_INPUT_H

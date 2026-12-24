#ifndef CLAUDE_WORLD_APP_WINDOW_H
#define CLAUDE_WORLD_APP_WINDOW_H

#include <SDL3/SDL.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace app {

/// @brief Drawable size in pixels.
struct PixelSize {
    uint32_t width;
    uint32_t height;
};

/// @brief Keeps SDL initialized while it exists. Create it before, and
///        destroy it after, everything else that uses SDL.
class SdlSession final {
public:
    /// @param windowed False for offscreen rendering, which also works
    ///        without a display.
    /// @return nullopt (with a message on stderr) if SDL cannot start.
    [[nodiscard]] static std::optional<SdlSession> create(bool windowed);

    SdlSession() = delete;
    ~SdlSession();

    SdlSession(const SdlSession& other) = delete;
    SdlSession& operator=(const SdlSession& other) = delete;

    SdlSession(SdlSession&& other) noexcept;
    SdlSession& operator=(SdlSession&& other) = delete;

private:
    explicit SdlSession(bool active);

    bool m_active;
};

/// @brief The application window. Events are pumped by poll_events().
class Window final {
public:
    /// @param width Size in points: larger in pixels on a high-density or
    ///        scaled display.
    /// @return nullopt (with a message on stderr) if there is no display.
    [[nodiscard]] static std::optional<Window> create(const std::string& title, uint32_t width, uint32_t height);

    Window() = delete;
    ~Window();

    Window(const Window& other) = delete;
    Window& operator=(const Window& other) = delete;

    Window(Window&& other) noexcept;
    Window& operator=(Window&& other) noexcept;

    /// @brief Collects all pending events without blocking.
    /// @return The events, valid until the next call.
    [[nodiscard]] const std::vector<SDL_Event>& poll_events();

    /// @brief True once the user closed the window or quit.
    [[nodiscard]] bool should_close() const;

    [[nodiscard]] PixelSize pixel_size() const;

    /// @brief Pixels per point: 2 on Retina displays, 1.5 on a display
    ///        scaled to 150%, ...
    [[nodiscard]] float ui_scale() const;

    /// @brief False while the window is minimized or completely covered.
    [[nodiscard]] bool is_visible() const;

    [[nodiscard]] bool is_fullscreen() const;
    void toggle_fullscreen();

    [[nodiscard]] SDL_Window* handle() const;

private:
    explicit Window(SDL_Window* window);

    SDL_Window* m_window = nullptr;
    std::vector<SDL_Event> m_events;
    bool m_close = false;
};

} // namespace app

#endif // CLAUDE_WORLD_APP_WINDOW_H

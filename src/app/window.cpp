#include "app/window.h"

#include <algorithm>
#include <format>
#include <iostream>
#include <utility>

namespace app {

SdlSession::SdlSession(const bool active) : m_active(active) {}

SdlSession::SdlSession(SdlSession&& other) noexcept : m_active(std::exchange(other.m_active, false)) {}

SdlSession::~SdlSession()
{
    if (m_active)
        SDL_Quit();
}

std::optional<SdlSession> SdlSession::create(const bool windowed)
{
    SDL_SetAppMetadata("Claude World", "1.0", "io.github.stopwatchstring.claude-world");
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
#ifdef CW_STEAM_CONTROLLER
    // Read directly by input::SteamController; SDL must not fight over it.
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_STEAM, "0");
#endif
    if (windowed ? SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD) : SDL_Init(SDL_INIT_VIDEO))
        return SdlSession(true);
    if (!windowed) { // no display: draw without one
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
        if (SDL_Init(SDL_INIT_VIDEO))
            return SdlSession(true);
    }
    std::cerr << std::format("cannot start SDL: {}\n", SDL_GetError());
    return std::nullopt;
}

Window::Window(SDL_Window* window) : m_window(window)
{
    m_events.reserve(64);
}

Window::Window(Window&& other) noexcept
    : m_window(std::exchange(other.m_window, nullptr)), m_events(std::move(other.m_events)), m_close(other.m_close)
{
}

Window& Window::operator=(Window&& other) noexcept
{
    if (this != &other) {
        std::swap(m_window, other.m_window);
        m_events = std::move(other.m_events);
        m_close = other.m_close;
    }
    return *this;
}

Window::~Window()
{
    if (m_window != nullptr)
        SDL_DestroyWindow(m_window);
}

std::optional<Window> Window::create(const std::string& title, const uint32_t width, const uint32_t height)
{
    // Window sizes are in points on macOS and Wayland but in pixels elsewhere.
    const SDL_DisplayID display = SDL_GetPrimaryDisplay();
    const float scale = std::max(SDL_GetDisplayContentScale(display), 1.0f);
    int w = static_cast<int>(static_cast<float>(width) * scale);
    int h = static_cast<int>(static_cast<float>(height) * scale);
    SDL_Rect usable{};
    if (SDL_GetDisplayUsableBounds(display, &usable)) {
        w = std::min(w, usable.w * 9 / 10);
        h = std::min(h, usable.h * 9 / 10);
    }
    SDL_Window* window =
        SDL_CreateWindow(title.c_str(), w, h, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (window == nullptr) {
        std::cerr << std::format("cannot open a window: {}\n", SDL_GetError());
        return std::nullopt;
    }
    SDL_SetWindowMinimumSize(window, 640, 400);
    return Window(window);
}

const std::vector<SDL_Event>& Window::poll_events()
{
    m_events.clear();
    SDL_Event event{};
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
            m_close = true;
        m_events.emplace_back(event);
    }
    return m_events;
}

bool Window::should_close() const
{
    return m_close;
}

PixelSize Window::pixel_size() const
{
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(m_window, &width, &height);
    return PixelSize{.width = static_cast<uint32_t>(std::max(width, 0)), .height = static_cast<uint32_t>(std::max(height, 0))};
}

float Window::ui_scale() const
{
    const float scale = SDL_GetWindowDisplayScale(m_window);
    return scale > 0.0f ? scale : 1.0f;
}

bool Window::is_visible() const
{
    return (SDL_GetWindowFlags(m_window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED | SDL_WINDOW_HIDDEN)) == 0;
}

bool Window::is_fullscreen() const
{
    return (SDL_GetWindowFlags(m_window) & SDL_WINDOW_FULLSCREEN) != 0;
}

void Window::toggle_fullscreen()
{
    SDL_SetWindowFullscreen(m_window, !is_fullscreen());
}

SDL_Window* Window::handle() const
{
    return m_window;
}

} // namespace app

#ifndef WORLD_RENDERER_APP_WINDOW_H
#define WORLD_RENDERER_APP_WINDOW_H

#include <cstdint>
#include <optional>
#include <string_view>

namespace CA {
class MetalLayer;
}

namespace app {

/// @brief Drawable size in pixels.
struct PixelSize {
    uint32_t width;
    uint32_t height;
};

/// @brief A single AppKit window whose content view is backed by a
///        CAMetalLayer. Written against the Objective-C runtime directly, so
///        the project stays pure C++. Events are pumped manually by
///        poll_events(); there is no AppKit run loop.
class Window final {
public:
    /// @brief Creates the application (first call only) and a window.
    /// @param layer The layer to install as the content view's backing layer.
    ///        Must outlive the window.
    [[nodiscard]] static std::optional<Window> create(std::string_view title, uint32_t width,
                                                      uint32_t height, CA::MetalLayer* layer);

    Window() = delete;
    ~Window();

    Window(const Window& other) = delete;
    Window& operator=(const Window& other) = delete;

    Window(Window&& other) noexcept;
    Window& operator=(Window&& other) noexcept;

    /// @brief Dispatches all pending AppKit events without blocking.
    void poll_events();

    /// @brief True once the window was closed or Escape was pressed.
    [[nodiscard]] bool should_close() const;

    /// @brief Current content size in pixels (points x backing scale).
    [[nodiscard]] PixelSize pixel_size() const;

    /// @brief Pixels per point (2 on Retina displays).
    [[nodiscard]] float backing_scale() const;

    /// @brief False while the window is minimized or completely covered.
    [[nodiscard]] bool is_visible() const;

    /// @brief Sets the window title.
    void set_title(std::string_view title);

private:
    explicit Window(void* ns_window);

    void* m_ns_window = nullptr; ///< NSWindow*, retained
    bool m_escape_pressed = false;
};

} // namespace app

#endif // WORLD_RENDERER_APP_WINDOW_H

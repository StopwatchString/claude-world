#ifndef CLAUDE_WORLD_UI_OVERLAY_H
#define CLAUDE_WORLD_UI_OVERLAY_H

#include "input/frame_input.h"
#include "render/renderer.h"

#include <simd/simd.h>

#include <SDL3/SDL.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ui {

/// @brief One line of panel text.
struct PanelLine {
    std::string text;  ///< UTF-8; an empty line is a spacer
    simd_float3 color; ///< sRGB 0..1
    bool heading;      ///< drawn bold
};

/// @brief What the user interface shows this frame.
struct OverlayContent {
    std::span<const PanelLine> status;   ///< empty = no status panel
    bool help;                           ///< the controls, as a picture of the device in use
    bool hints;                          ///< one line of the most useful controls
    input::Device device;                ///< whose controls; Unset = the one used last
    const input::InputView* input;       ///< never null
};

/// @brief A part of the window covered by the user interface, in pixels.
struct Area {
    float x0;
    float y0;
    float x1;
    float y1;
};

/// @brief The user interface, made with Dear ImGui.
class Overlay final {
public:
    /// @param renderer Draws the interface. Must outlive the overlay.
    /// @param window Where input comes from; null when only capturing.
    [[nodiscard]] static std::optional<Overlay> create(render::Renderer& renderer, SDL_Window* window);

    Overlay() = delete;
    ~Overlay();

    Overlay(const Overlay& other) = delete;
    Overlay& operator=(const Overlay& other) = delete;

    Overlay(Overlay&& other) noexcept;
    Overlay& operator=(Overlay&& other) = delete;

    void handle_events(std::span<const SDL_Event> events);

    /// @brief True while the mouse is over a panel.
    [[nodiscard]] bool wants_mouse() const;

    /// @brief Lays out the interface; the renderer's next frame shows it.
    /// @param width Drawable size in pixels.
    /// @param scale Pixels per point.
    /// @return The areas it covers.
    [[nodiscard]] std::vector<Area> build(const OverlayContent& content, uint32_t width, uint32_t height, float scale);

    /// @brief Lays out a "please wait" screen.
    void build_loading(std::string_view message, uint32_t width, uint32_t height, float scale);

private:
    explicit Overlay(render::Renderer& renderer, SDL_Window* window);

    /// @brief Starts a Dear ImGui frame.
    /// @return Dear ImGui units per point.
    [[nodiscard]] float begin_frame(uint32_t width, uint32_t height, float scale);

    render::Renderer* m_renderer;
    SDL_Window* m_window;
    input::Device m_picked = input::Device::Unset; ///< clicked in the help card
    uint32_t m_picked_revision = 0;
};

} // namespace ui

#endif // CLAUDE_WORLD_UI_OVERLAY_H

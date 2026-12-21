#ifndef WORLD_RENDERER_UI_TEXT_PANEL_H
#define WORLD_RENDERER_UI_TEXT_PANEL_H

#include "render/renderer.h"

#include <simd/simd.h>

#include <string>
#include <vector>

namespace ui {

/// @brief One line of panel text.
struct PanelLine {
    std::string text;  ///< UTF-8; an empty line is a spacer
    simd_float3 color; ///< sRGB 0..1
    bool heading;      ///< drawn bold
};

/// @brief Renders lines of monospaced text onto a translucent rounded panel
///        with CoreText.
/// @param scale Pixels per point (the window's backing scale).
/// @return The panel as a premultiplied sRGB image (top row first).
[[nodiscard]] render::RgbaImage render_panel(const std::vector<PanelLine>& lines, float scale);

} // namespace ui

#endif // WORLD_RENDERER_UI_TEXT_PANEL_H

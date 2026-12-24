#ifndef CLAUDE_WORLD_UI_HELP_CARD_H
#define CLAUDE_WORLD_UI_HELP_CARD_H

#include "input/frame_input.h"

#include "imgui.h"

namespace ui {

/// @brief Fonts and scale for drawing help.
struct HelpStyle {
    ImFont* regular;
    ImFont* bold;
    float unit; ///< Dear ImGui units per point
};

/// @brief Size of the diagram for a device, in points.
[[nodiscard]] ImVec2 help_size(input::Device device);

/// @brief Draws a picture of a device with what every control does. Controls
///        in use light up; on a gamepad, holding LB brings its second set of
///        actions to the front.
/// @param origin Top-left corner, in Dear ImGui units.
void draw_help(ImDrawList& draw, ImVec2 origin, input::Device device, const input::InputView& view,
               const HelpStyle& style);

} // namespace ui

#endif // CLAUDE_WORLD_UI_HELP_CARD_H

#include "ui/help_card.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ui {

namespace {

constexpr ImU32 kText = IM_COL32(235, 239, 247, 255);
constexpr ImU32 kDim = IM_COL32(150, 160, 176, 255);
constexpr ImU32 kFaint = IM_COL32(88, 98, 116, 255);
constexpr ImU32 kLit = IM_COL32(255, 199, 89, 255);   ///< in use
constexpr ImU32 kShift = IM_COL32(110, 205, 255, 255); ///< the second set
constexpr ImU32 kBody = IM_COL32(38, 44, 58, 255);
constexpr ImU32 kEdge = IM_COL32(96, 108, 130, 255);
constexpr ImU32 kPart = IM_COL32(60, 69, 88, 255);
constexpr ImU32 kInk = IM_COL32(16, 18, 24, 255); ///< text on a lit part

constexpr float kPadWidth = 860.0f;
constexpr float kPadHeight = 372.0f;
constexpr float kColumn = 268.0f; ///< width of the text on each side
constexpr float kChip = 66.0f;    ///< width of a control's name
constexpr float kKeyUnit = 56.0f; ///< one key of the keyboard
constexpr float kKeyRows = 6.0f;
constexpr float kMouseWidth = 250.0f;

/// @brief A drawing surface whose coordinates are points from `origin`.
struct Canvas {
    ImDrawList& draw;
    ImVec2 origin;
    const HelpStyle& style;
};

/// @brief One control of a pad: where it is and what it does.
struct Callout {
    input::Control control;
    std::string_view name;    ///< as printed on the controller
    std::string_view action;
    std::string_view shifted; ///< with LB held; empty = nothing else
    ImVec2 at;                ///< on the diagram, points
};

/// @brief A key of the keyboard picture; empty action = not used.
struct Key {
    SDL_Scancode code;
    std::string_view name;
    std::string_view action;
    float width; ///< in keys
};

ImVec2 at(const Canvas& c, const ImVec2 p)
{
    return ImVec2(c.origin.x + p.x * c.style.unit, c.origin.y + p.y * c.style.unit);
}

void text(const Canvas& c, const ImVec2 p, const std::string_view s, const float size, const ImU32 color,
          const bool bold = false)
{
    c.draw.AddText(bold ? c.style.bold : c.style.regular, size * c.style.unit, at(c, p), color, s.data(),
                   s.data() + s.size());
}

/// @brief Size of a text in points.
ImVec2 text_extent(const Canvas& c, const std::string_view s, const float size, const bool bold = false)
{
    ImFont* font = bold ? c.style.bold : c.style.regular;
    const ImVec2 px =
        font->CalcTextSizeA(size * c.style.unit, 10000.0f, 0.0f, s.data(), s.data() + s.size());
    return ImVec2(px.x / c.style.unit, px.y / c.style.unit);
}

void centred(const Canvas& c, const ImVec2 middle, const std::string_view s, const float size, const ImU32 color,
             const bool bold = false)
{
    const ImVec2 extent = text_extent(c, s, size, bold);
    text(c, ImVec2(middle.x - extent.x * 0.5f, middle.y - extent.y * 0.5f), s, size, color, bold);
}

void box(const Canvas& c, const ImVec2 a, const ImVec2 b, const float radius, const ImU32 fill, const ImU32 edge)
{
    const float u = c.style.unit;
    c.draw.AddRectFilled(at(c, a), at(c, b), fill, radius * u);
    c.draw.AddRect(at(c, a), at(c, b), edge, radius * u, 0, 1.2f * u);
}

void disc(const Canvas& c, const ImVec2 p, const float radius, const ImU32 fill, const ImU32 edge)
{
    const float u = c.style.unit;
    c.draw.AddCircleFilled(at(c, p), radius * u, fill);
    c.draw.AddCircle(at(c, p), radius * u, edge, 0, 1.2f * u);
}

/// @brief A symmetric body outline from curves along its left half.
/// @param half Points of cubic curves: start, then control, control, end, ...
void body(const Canvas& c, const std::span<const ImVec2> half, const float width)
{
    c.draw.PathLineTo(at(c, half[0]));
    for (size_t i = 1; i + 2 < half.size(); i += 3)
        c.draw.PathBezierCubicCurveTo(at(c, half[i]), at(c, half[i + 1]), at(c, half[i + 2]));
    const auto mirror = [width](const ImVec2 p) { return ImVec2(width - p.x, p.y); };
    c.draw.PathLineTo(at(c, mirror(half.back())));
    for (size_t i = half.size() - 1; i >= 3; i -= 3)
        c.draw.PathBezierCubicCurveTo(at(c, mirror(half[i - 1])), at(c, mirror(half[i - 2])),
                                      at(c, mirror(half[i - 3])));
    std::vector<ImVec2> path(c.draw._Path.begin(), c.draw._Path.end());
    c.draw.PathClear();
    c.draw.AddConcavePolyFilled(path.data(), static_cast<int>(path.size()), kBody);
    c.draw.AddPolyline(path.data(), static_cast<int>(path.size()), kEdge, ImDrawFlags_Closed, 1.6f * c.style.unit);
}

/// @brief Fill color of a part of the picture.
ImU32 part(const input::PadView& pad, const input::Control control)
{
    return (pad.held & input::control_bit(control)) != 0 ? kLit : kPart;
}

/// @brief Text color to go with part().
ImU32 ink(const input::PadView& pad, const input::Control control)
{
    return (pad.held & input::control_bit(control)) != 0 ? kInk : kText;
}

void stick(const Canvas& c, const input::PadView& pad, const ImVec2 p, const simd_float2 tilt,
           const input::Control move, const input::Control click)
{
    disc(c, p, 21.0f, IM_COL32(24, 28, 38, 255), kEdge);
    const bool used = (pad.held & (input::control_bit(move) | input::control_bit(click))) != 0;
    disc(c, ImVec2(p.x + tilt.x * 8.0f, p.y - tilt.y * 8.0f), 14.0f, used ? kLit : kPart, kEdge);
}

void dpad(const Canvas& c, const input::PadView& pad, const ImVec2 p)
{
    constexpr float kArm = 21.0f;
    constexpr float kHalf = 7.5f;
    box(c, ImVec2(p.x - kHalf, p.y - kArm), ImVec2(p.x + kHalf, p.y - kHalf), 3.0f, part(pad, input::Control::DpadUp), kEdge);
    box(c, ImVec2(p.x - kHalf, p.y + kHalf), ImVec2(p.x + kHalf, p.y + kArm), 3.0f, part(pad, input::Control::DpadDown), kEdge);
    box(c, ImVec2(p.x - kArm, p.y - kHalf), ImVec2(p.x - kHalf, p.y + kHalf), 3.0f, part(pad, input::Control::DpadLeft), kEdge);
    box(c, ImVec2(p.x + kHalf, p.y - kHalf), ImVec2(p.x + kArm, p.y + kHalf), 3.0f, part(pad, input::Control::DpadRight), kEdge);
}

void faces(const Canvas& c, const input::PadView& pad, const ImVec2 p, const float spread)
{
    const auto one = [&](const ImVec2 q, const input::Control control, const size_t index) {
        disc(c, q, 11.0f, part(pad, control), kEdge);
        const std::string_view label = pad.faces[index].empty() ? std::array<std::string_view, 4>{"A", "B", "X", "Y"}[index]
                                                                : pad.faces[index];
        centred(c, q, label, 12.0f, ink(pad, control), true);
    };
    one(ImVec2(p.x, p.y + spread), input::Control::South, 0);
    one(ImVec2(p.x + spread, p.y), input::Control::East, 1);
    one(ImVec2(p.x - spread, p.y), input::Control::West, 2);
    one(ImVec2(p.x, p.y - spread), input::Control::North, 3);
}

/// @brief A trigger that fills up as it is pulled.
void trigger(const Canvas& c, const ImVec2 a, const ImVec2 b, const float pull, const std::string_view name)
{
    box(c, a, b, 7.0f, kPart, kEdge);
    if (pull > 0.05f)
        box(c, ImVec2(a.x, b.y - (b.y - a.y) * std::min(pull, 1.0f)), b, 5.0f, kLit, kEdge);
    centred(c, ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f), name, 11.0f, pull > 0.5f ? kInk : kText, true);
}

void button_bar(const Canvas& c, const input::PadView& pad, const input::Control control, const ImVec2 a,
                const ImVec2 b, const std::string_view name)
{
    box(c, a, b, 6.0f, part(pad, control), kEdge);
    centred(c, ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f), name, 11.0f, ink(pad, control), true);
}

/// @brief The name to show for a control: face buttons as printed on this pad.
std::string_view control_name(const Callout& callout, const input::PadView& pad)
{
    const size_t face = static_cast<size_t>(callout.control) - static_cast<size_t>(input::Control::South);
    return face < pad.faces.size() && !pad.faces[face].empty() ? pad.faces[face] : callout.name;
}

/// @brief Lists callouts down one side, each tied to its control by a line.
/// @param row Height of one entry, points.
void callouts(const Canvas& c, const std::span<const Callout> list, const input::PadView& pad, const bool left,
              const float row, const bool shift)
{
    const float x = left ? 0.0f : kPadWidth - kColumn;
    float y = 0.0f;
    for (const Callout& callout : list) {
        // One entry may stand for a pair, such as D-pad left and right.
        uint32_t bits = input::control_bit(callout.control);
        if (callout.control == input::Control::DpadLeft && callout.name.contains("→"))
            bits |= input::control_bit(input::Control::DpadRight);
        if (callout.control == input::Control::DpadUp && callout.name.contains("↓"))
            bits |= input::control_bit(input::Control::DpadDown);
        const bool lit = (pad.held & bits) != 0;
        const float middle = y + row * 0.5f;
        const float inner = left ? kColumn : kPadWidth - kColumn;
        const float elbow = left ? inner + 10.0f : inner - 10.0f;
        const ImVec2 line[] = {at(c, ImVec2(inner, middle)), at(c, ImVec2(elbow, middle)), at(c, callout.at)};
        c.draw.AddPolyline(line, 3, lit ? kLit : IM_COL32(110, 122, 146, 120), 0, (lit ? 1.8f : 1.0f) * c.style.unit);

        const float chip_x = left ? inner - kChip : x;
        box(c, ImVec2(chip_x, middle - 10.0f), ImVec2(chip_x + kChip, middle + 10.0f), 5.0f, lit ? kLit : kPart, kEdge);
        centred(c, ImVec2(chip_x + kChip * 0.5f, middle), control_name(callout, pad), 11.0f, lit ? kInk : kText, true);

        const bool two = !callout.shifted.empty();
        const auto entry = [&](const std::string_view s, const float offset, const ImU32 color, const bool bold) {
            const float width = text_extent(c, s, 12.0f, bold).x;
            text(c, ImVec2(left ? chip_x - 8.0f - width : chip_x + kChip + 8.0f, middle + offset - 7.0f), s, 12.0f, color,
                 bold);
        };
        entry(callout.action, two ? -8.0f : 0.0f, shift && two ? kFaint : lit ? kLit : kText, lit && !(shift && two));
        if (two) {
            const std::string second = "LB + " + std::string(callout.shifted);
            entry(second, 8.0f, shift ? kShift : kDim, shift);
        }
        y += row;
    }
}

void draw_gamepad(const Canvas& c, const input::PadView& pad)
{
    using input::Control;
    constexpr float kX = 280.0f; // left edge of the picture; it is 300 wide
    static constexpr Callout kLeft[] = {
        {Control::LeftTrigger, "LT", "zoom out", "", {kX + 66, 34}},
        {Control::LeftBumper, "LB", "hold: aim + second set", "", {kX + 50, 71}},
        {Control::View, "View", "reset the view", "", {kX + 124, 128}},
        {Control::LeftStick, "L stick", "turn (←→), tilt (↑↓)", "", {kX + 53, 128}},
        {Control::LeftStickClick, "L click", "always day", "", {kX + 60, 140}},
        {Control::DpadUp, "D-pad ↑", "country borders", "live time", {kX + 106, 168}},
        {Control::DpadLeft, "D-pad ←→", "time back / forward", "time step size", {kX + 88, 186}},
        {Control::DpadDown, "D-pad ↓", "terrain height", "centre crosshair", {kX + 106, 206}},
    };
    static constexpr Callout kRight[] = {
        {Control::RightTrigger, "RT", "zoom in", "", {kX + 234, 34}},
        {Control::RightBumper, "RB", "tactical nuke", "", {kX + 250, 71}},
        {Control::Menu, "Menu", "hide / show help", "", {kX + 176, 128}},
        {Control::North, "Y", "grid", "grid labels", {kX + 232, 106}},
        {Control::West, "X", "north up, look down", "Sun/Moon markers", {kX + 210, 128}},
        {Control::East, "B", "undo crater", "redo crater", {kX + 254, 128}},
        {Control::South, "A", "demolition charge", "", {kX + 232, 150}},
        {Control::RightStick, "R stick", "move the globe", "move crosshair", {kX + 194, 186}},
        {Control::RightStickClick, "R click", "lock north", "fly to crosshair", {kX + 200, 196}},
    };
    const Canvas p{.draw = c.draw, .origin = at(c, ImVec2(kX, 0.0f)), .style = c.style};
    trigger(p, ImVec2(42, 18), ImVec2(90, 56), pad.left_trigger, "LT");
    trigger(p, ImVec2(210, 18), ImVec2(258, 56), pad.right_trigger, "RT");
    button_bar(p, pad, Control::LeftBumper, ImVec2(32, 60), ImVec2(112, 82), "LB");
    button_bar(p, pad, Control::RightBumper, ImVec2(188, 60), ImVec2(268, 82), "RB");
    static constexpr ImVec2 kShape[] = {{112, 82}, {70, 74}, {44, 84}, {30, 120}, {14, 162}, {2, 220},
                                        {8, 268},  {12, 300}, {46, 304}, {64, 274}, {80, 246}, {90, 232}, {118, 232}};
    body(p, kShape, 300.0f);
    stick(p, pad, ImVec2(68, 128), pad.left, Control::LeftStick, Control::LeftStickClick);
    dpad(p, pad, ImVec2(106, 186));
    stick(p, pad, ImVec2(194, 186), pad.right, Control::RightStick, Control::RightStickClick);
    faces(p, pad, ImVec2(232, 128), 22.0f);
    disc(p, ImVec2(150, 104), 11.0f, kPart, kEdge);
    button_bar(p, pad, Control::View, ImVec2(114, 121), ImVec2(134, 135), "");
    button_bar(p, pad, Control::Menu, ImVec2(166, 121), ImVec2(186, 135), "");
    const bool shift = (pad.held & input::control_bit(Control::LeftBumper)) != 0;
    callouts(c, kLeft, pad, true, 41.0f, shift);
    callouts(c, kRight, pad, false, 41.0f, shift);
    centred(p, ImVec2(150, 330), shift ? "LB held: second set, right stick aims" : "Hold LB to aim and for the second set",
            12.0f, kShift, shift);
}

void draw_steam_controller(const Canvas& c, const input::PadView& pad)
{
    using input::Control;
    constexpr float kX = 280.0f;
    static constexpr Callout kLeft[] = {
        {Control::LeftTrigger, "LT", "zoom out", "", {kX + 66, 34}},
        {Control::LeftBumper, "LB", "Sun/Moon markers", "", {kX + 50, 71}},
        {Control::View, "View", "terrain height", "", {kX + 122, 101}},
        {Control::DpadUp, "D-pad ↑↓", "trackpad sensitivity", "", {kX + 58, 106}},
        {Control::DpadLeft, "D-pad ←", "time step size", "", {kX + 40, 124}},
        {Control::DpadRight, "D-pad →", "country borders", "", {kX + 76, 124}},
        {Control::LeftStick, "L stick", "turn (←→), tilt (↑↓)", "", {kX + 100, 152}},
        {Control::LeftStickClick, "L click", "always day", "", {kX + 106, 160}},
        {Control::LeftPad, "L pad", "time (←→), undo/redo (↓↑)", "", {kX + 76, 212}},
        {Control::L4, "L4", "hold: aim", "", {kX + 14, 236}},
        {Control::L5, "L5", "fly to crosshair", "", {kX + 18, 266}},
    };
    static constexpr Callout kRight[] = {
        {Control::RightTrigger, "RT", "zoom in", "", {kX + 234, 34}},
        {Control::RightBumper, "RB", "grid labels", "", {kX + 250, 71}},
        {Control::Menu, "Menu", "hide / show help", "", {kX + 178, 101}},
        {Control::North, "Y", "grid", "", {kX + 242, 104}},
        {Control::West, "X", "north up, look down", "", {kX + 222, 124}},
        {Control::East, "B", "live time", "", {kX + 262, 124}},
        {Control::South, "A", "reset the view", "", {kX + 242, 144}},
        {Control::RightStick, "R stick", "move the globe", "", {kX + 200, 152}},
        {Control::RightStickClick, "R click", "lock north", "", {kX + 194, 160}},
        {Control::RightPad, "R pad", "move in steps / point the aim", "", {kX + 224, 212}},
        {Control::R4, "R4", "demolition charge", "", {kX + 286, 236}},
        {Control::R5, "R5", "tactical nuke", "", {kX + 282, 266}},
    };
    const Canvas p{.draw = c.draw, .origin = at(c, ImVec2(kX, 0.0f)), .style = c.style};
    trigger(p, ImVec2(42, 18), ImVec2(90, 56), pad.left_trigger, "LT");
    trigger(p, ImVec2(210, 18), ImVec2(258, 56), pad.right_trigger, "RT");
    button_bar(p, pad, Control::LeftBumper, ImVec2(32, 60), ImVec2(112, 82), "LB");
    button_bar(p, pad, Control::RightBumper, ImVec2(188, 60), ImVec2(268, 82), "RB");
    // The grip buttons are on the back; they peek out at the sides here.
    button_bar(p, pad, Control::L4, ImVec2(-6, 226), ImVec2(24, 246), "");
    button_bar(p, pad, Control::L5, ImVec2(-2, 256), ImVec2(28, 276), "");
    button_bar(p, pad, Control::R4, ImVec2(276, 226), ImVec2(306, 246), "");
    button_bar(p, pad, Control::R5, ImVec2(272, 256), ImVec2(302, 276), "");
    static constexpr ImVec2 kShape[] = {{112, 82}, {66, 76}, {30, 84}, {18, 120}, {8, 170}, {4, 230},
                                        {16, 286}, {24, 318}, {54, 312}, {66, 284}, {76, 262}, {96, 256}, {118, 256}};
    body(p, kShape, 300.0f);
    dpad(p, pad, ImVec2(58, 124));
    faces(p, pad, ImVec2(242, 124), 20.0f);
    stick(p, pad, ImVec2(106, 152), pad.left, Control::LeftStick, Control::LeftStickClick);
    stick(p, pad, ImVec2(194, 152), pad.right, Control::RightStick, Control::RightStickClick);
    const auto trackpad = [&](const float x, const Control control, const simd_float2 finger) {
        constexpr float kHalf = 32.0f;
        const bool touched = (pad.held & input::control_bit(control)) != 0;
        box(p, ImVec2(x - kHalf, 212 - kHalf), ImVec2(x + kHalf, 212 + kHalf), 9.0f, IM_COL32(24, 28, 38, 255),
            touched ? kLit : kEdge);
        if (touched)
            disc(p, ImVec2(x + finger.x * (kHalf - 7.0f), 212 - finger.y * (kHalf - 7.0f)), 6.0f, kLit, kEdge);
    };
    trackpad(76, Control::LeftPad, pad.left_pad);
    trackpad(224, Control::RightPad, pad.right_pad);
    button_bar(p, pad, Control::View, ImVec2(112, 94), ImVec2(132, 108), "");
    button_bar(p, pad, Control::Menu, ImVec2(168, 94), ImVec2(188, 108), "");
    disc(p, ImVec2(150, 101), 9.0f, kPart, kEdge);
    callouts(c, kLeft, pad, true, 31.0f, false);
    callouts(c, kRight, pad, false, 31.0f, false);
}

/// @brief Draws a row of keys starting at (x, row), both in keys.
void key_row(const Canvas& c, const std::span<const Key> keys, float x, const float row, const input::InputView& view)
{
    for (const Key& key : keys) {
        const bool down = static_cast<size_t>(key.code) < view.keys.size() && view.keys[key.code];
        const bool used = !key.action.empty();
        const ImVec2 a(x * kKeyUnit + 1.5f, row * kKeyUnit + 1.5f);
        const ImVec2 b((x + key.width) * kKeyUnit - 1.5f, (row + 1.0f) * kKeyUnit - 1.5f);
        if (key.code != SDL_SCANCODE_UNKNOWN) {
            box(c, a, b, 6.0f, down ? kLit : used ? kPart : IM_COL32(30, 35, 46, 200), used ? kEdge : IM_COL32(60, 68, 84, 160));
            text(c, ImVec2(a.x + 5.0f, a.y + 3.0f), key.name, 13.0f, down ? kInk : used ? kText : kFaint, true);
            // Up to two lines of what it does.
            const size_t split = key.action.find('\n');
            const std::string_view first = key.action.substr(0, split);
            const std::string_view second = split == std::string_view::npos ? std::string_view() : key.action.substr(split + 1);
            const ImU32 color = down ? kInk : IM_COL32(190, 214, 240, 255);
            text(c, ImVec2(a.x + 5.0f, a.y + 23.0f), first, 9.5f, color);
            text(c, ImVec2(a.x + 5.0f, a.y + 35.0f), second, 9.5f, color);
        }
        x += key.width;
    }
}

void draw_keyboard_mouse(const Canvas& c, const input::InputView& view)
{
    static constexpr Key kFunction[] = {
        {SDL_SCANCODE_ESCAPE, "Esc", "quit", 1},       {SDL_SCANCODE_UNKNOWN, "", "", 0.5f},
        {SDL_SCANCODE_F1, "F1", "help", 1},            {SDL_SCANCODE_UNKNOWN, "", "", 0.5f},
        {SDL_SCANCODE_F11, "F11", "full\nscreen", 1},  {SDL_SCANCODE_UNKNOWN, "", "", 4.5f},
        {SDL_SCANCODE_MINUS, "-", "zoom\nout", 1},     {SDL_SCANCODE_EQUALS, "+", "zoom\nin", 1},
        {SDL_SCANCODE_BACKSPACE, "Backspace", "live time", 1.75f},
    };
    static constexpr Key kTop[] = {
        {SDL_SCANCODE_TAB, "Tab", "help", 1.25f}, {SDL_SCANCODE_Q, "Q", "turn\nleft", 1},
        {SDL_SCANCODE_W, "W", "move", 1},         {SDL_SCANCODE_E, "E", "turn\nright", 1},
        {SDL_SCANCODE_R, "R", "tilt\nup", 1},     {SDL_SCANCODE_T, "T", "terrain\nheight", 1},
        {SDL_SCANCODE_Y, "Y", "redo", 1},         {SDL_SCANCODE_U, "U", "", 1},
        {SDL_SCANCODE_I, "I", "", 1},             {SDL_SCANCODE_O, "O", "", 1},
        {SDL_SCANCODE_P, "P", "always\nday", 1},  {SDL_SCANCODE_LEFTBRACKET, "[", "smaller\nstep", 1},
        {SDL_SCANCODE_RIGHTBRACKET, "]", "bigger\nstep", 1},
    };
    static constexpr Key kHome[] = {
        {SDL_SCANCODE_CAPSLOCK, "", "", 1.5f},       {SDL_SCANCODE_A, "A", "move", 1},
        {SDL_SCANCODE_S, "S", "move", 1},            {SDL_SCANCODE_D, "D", "move", 1},
        {SDL_SCANCODE_F, "F", "tilt\ndown", 1},      {SDL_SCANCODE_G, "G", "grid", 1},
        {SDL_SCANCODE_H, "H", "help", 1},            {SDL_SCANCODE_J, "J", "", 1},
        {SDL_SCANCODE_K, "K", "lock\nnorth", 1},     {SDL_SCANCODE_L, "L", "grid\nlabels", 1},
        {SDL_SCANCODE_SEMICOLON, ";", "", 1},        {SDL_SCANCODE_APOSTROPHE, "'", "", 1},
    };
    static constexpr Key kBottom[] = {
        {SDL_SCANCODE_LSHIFT, "Shift", "", 2},        {SDL_SCANCODE_Z, "Z", "undo\ncrater", 1},
        {SDL_SCANCODE_X, "X", "north\nup", 1},        {SDL_SCANCODE_C, "C", "", 1},
        {SDL_SCANCODE_V, "V", "", 1},                 {SDL_SCANCODE_B, "B", "borders", 1},
        {SDL_SCANCODE_N, "N", "NUKE", 1},             {SDL_SCANCODE_M, "M", "sun/moon\nmarkers", 1},
        {SDL_SCANCODE_COMMA, ",", "time\nback", 1},   {SDL_SCANCODE_PERIOD, ".", "time\nforward", 1},
        {SDL_SCANCODE_SLASH, "/", "", 1},
    };
    static constexpr Key kSpace[] = {
        {SDL_SCANCODE_UNKNOWN, "", "", 3.5f},
        {SDL_SCANCODE_SPACE, "Space", "demolition charge at the pointer", 5.0f},
        {SDL_SCANCODE_UNKNOWN, "", "", 0.5f},
        {SDL_SCANCODE_HOME, "Home", "reset\nview", 1},
        {SDL_SCANCODE_LEFT, "←", "move", 1},
        {SDL_SCANCODE_UP, "↑↓", "move", 1},
        {SDL_SCANCODE_RIGHT, "→", "move", 1},
    };
    key_row(c, kFunction, 0.0f, 0.0f, view);
    key_row(c, kTop, 0.0f, 1.0f, view);
    key_row(c, kHome, 0.0f, 2.0f, view);
    key_row(c, kBottom, 0.0f, 3.0f, view);
    key_row(c, kSpace, 0.0f, 4.0f, view);

    // The mouse.
    const Canvas m{.draw = c.draw, .origin = at(c, ImVec2(13.25f * kKeyUnit + 24.0f, 0.0f)), .style = c.style};
    const bool left = (view.mouse_buttons & SDL_BUTTON_LMASK) != 0;
    const bool right = (view.mouse_buttons & SDL_BUTTON_RMASK) != 0;
    const bool middle = (view.mouse_buttons & SDL_BUTTON_MMASK) != 0;
    const float u = c.style.unit;
    c.draw.AddRectFilled(at(m, ImVec2(65, 4)), at(m, ImVec2(155, 146)), kBody, 44.0f * u);
    c.draw.AddRectFilled(at(m, ImVec2(67, 6)), at(m, ImVec2(108, 62)), left ? kLit : kPart, 40.0f * u, ImDrawFlags_RoundCornersTopLeft);
    c.draw.AddRectFilled(at(m, ImVec2(112, 6)), at(m, ImVec2(153, 62)), right ? kLit : kPart, 40.0f * u, ImDrawFlags_RoundCornersTopRight);
    c.draw.AddRect(at(m, ImVec2(65, 4)), at(m, ImVec2(155, 146)), kEdge, 44.0f * u, 0, 1.6f * u);
    box(m, ImVec2(104, 22), ImVec2(116, 50), 6.0f, middle ? kLit : kBody, kEdge);
    static constexpr std::array<std::string_view, 10> kMouse = {
        "Left drag", "move the globe", "Right drag", "turn and tilt", "Wheel", "zoom", "Double-click", "fly there",
        "Space / N", "blast at the pointer"};
    for (size_t i = 0; i < kMouse.size(); i += 2) {
        const float y = 156.0f + static_cast<float>(i) * 12.0f;
        text(m, ImVec2(0, y), kMouse[i], 12.0f, kText, true);
        text(m, ImVec2(102, y), kMouse[i + 1], 12.0f, IM_COL32(190, 214, 240, 255));
    }
}

} // namespace

ImVec2 help_size(const input::Device device)
{
    if (device == input::Device::KeyboardMouse)
        return ImVec2(13.25f * kKeyUnit + kMouseWidth + 24.0f, (kKeyRows - 1.0f) * kKeyUnit);
    return ImVec2(kPadWidth, kPadHeight);
}

void draw_help(ImDrawList& draw, const ImVec2 origin, const input::Device device, const input::InputView& view,
               const HelpStyle& style)
{
    const Canvas canvas{.draw = draw, .origin = origin, .style = style};
    switch (device) {
    case input::Device::Gamepad: draw_gamepad(canvas, view.gamepad); break;
    case input::Device::SteamController: draw_steam_controller(canvas, view.steam); break;
    case input::Device::KeyboardMouse:
    case input::Device::Unset:
    case input::Device::Size: draw_keyboard_mouse(canvas, view); break;
    }
}

} // namespace ui

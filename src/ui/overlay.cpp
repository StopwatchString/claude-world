#include "ui/overlay.h"

#include "assets/assets.h"
#include "ui/help_card.h"

#include "backends/imgui_impl_sdl3.h"
#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace ui {

namespace {

constexpr float kFontPoints = 12.5f;
constexpr float kMarginPoints = 12.0f;
constexpr ImGuiWindowFlags kPanelFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                         ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;

std::string_view device_title(const input::Device device)
{
    switch (device) {
    case input::Device::KeyboardMouse: return "Keyboard + mouse";
    case input::Device::Gamepad: return "Xbox controller";
    case input::Device::SteamController: return "Steam Controller";
    case input::Device::Unset:
    case input::Device::Size: break;
    }
    return "";
}

std::string_view hint_text(const input::Device device, const bool shifted)
{
    switch (device) {
    case input::Device::Gamepad:
        return shifted ? "R stick aim   A charge   RB nuke   R click fly there   B redo   D-pad ↑ live time"
                       : "R stick move   L stick turn/tilt   LT/RT zoom   A charge   RB nuke   hold LB more   Menu help";
    case input::Device::SteamController:
        return "R stick move   L stick turn/tilt   LT/RT zoom   L pad time   R4 charge   R5 nuke   hold L4 aim   Menu help";
    case input::Device::KeyboardMouse:
    case input::Device::Unset:
    case input::Device::Size: break;
    }
    return "Drag move   Right-drag turn/tilt   Wheel zoom   Space charge   N nuke   , . time   H help";
}

ImFont* add_font(const assets::Font which)
{
    const std::span<const uint8_t> ttf = assets::font(which);
    ImFontConfig config{};
    config.FontDataOwnedByAtlas = false;
    // Dear ImGui does not write to data it does not own.
    return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<uint8_t*>(ttf.data()), static_cast<int>(ttf.size()),
                                                      kFontPoints, &config);
}

/// @brief The current window's rectangle in pixels.
Area window_area(const float density)
{
    const ImVec2 pos = ImGui::GetWindowPos();
    const ImVec2 size = ImGui::GetWindowSize();
    return Area{.x0 = pos.x * density, .y0 = pos.y * density, .x1 = (pos.x + size.x) * density, .y1 = (pos.y + size.y) * density};
}

} // namespace

Overlay::Overlay(render::Renderer& renderer, SDL_Window* window) : m_renderer(&renderer), m_window(window) {}

Overlay::Overlay(Overlay&& other) noexcept
    : m_renderer(std::exchange(other.m_renderer, nullptr)), m_window(other.m_window), m_picked(other.m_picked),
      m_picked_revision(other.m_picked_revision)
{
}

Overlay::~Overlay()
{
    if (m_renderer == nullptr)
        return;
    m_renderer->shutdown_imgui();
    if (m_window != nullptr)
        ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
}

std::optional<Overlay> Overlay::create(render::Renderer& renderer, SDL_Window* window)
{
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().LogFilename = nullptr;
    ImGui::StyleColorsDark();
    add_font(assets::Font::Mono);
    add_font(assets::Font::MonoBold);
    if (window != nullptr && !ImGui_ImplSDL3_InitForSDLGPU(window)) {
        ImGui::DestroyContext();
        return std::nullopt;
    }
    if (!renderer.init_imgui()) {
        if (window != nullptr)
            ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        return std::nullopt;
    }
    return Overlay(renderer, window);
}

void Overlay::handle_events(const std::span<const SDL_Event> events)
{
    for (const SDL_Event& event : events)
        ImGui_ImplSDL3_ProcessEvent(&event);
}

bool Overlay::wants_mouse() const
{
    return ImGui::GetIO().WantCaptureMouse;
}

float Overlay::begin_frame(const uint32_t width, const uint32_t height, const float scale)
{
    ImGuiIO& io = ImGui::GetIO();
    m_renderer->begin_imgui_frame();
    if (m_window != nullptr) {
        ImGui_ImplSDL3_NewFrame();
    } else {
        io.DisplayFramebufferScale = ImVec2(scale, scale);
        io.DisplaySize = ImVec2(static_cast<float>(width) / scale, static_cast<float>(height) / scale);
        io.DeltaTime = 1.0f / 60.0f;
    }
    const float unit = scale / std::max(io.DisplayFramebufferScale.x, 0.1f);
    ImGuiStyle& style = ImGui::GetStyle();
    style = ImGuiStyle();
    ImGui::StyleColorsDark();
    style.WindowRounding = 8.0f;
    style.WindowPadding = ImVec2(10.0f, 9.0f);
    style.WindowBorderSize = 0.0f;
    style.ItemSpacing = ImVec2(8.0f, 3.0f);
    style.FrameRounding = 5.0f;
    style.ScaleAllSizes(unit);
    style.FontSizeBase = kFontPoints * unit;
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0.02f, 0.03f, 0.06f, 0.72f);
    ImGui::NewFrame();
    return unit;
}

std::vector<Area> Overlay::build(const OverlayContent& content, const uint32_t width, const uint32_t height,
                                 const float scale)
{
    const float unit = begin_frame(width, height, scale);
    const float density = scale / unit;
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    const float margin = kMarginPoints * unit;
    ImFont* regular = ImGui::GetIO().Fonts->Fonts[0];
    ImFont* bold = ImGui::GetIO().Fonts->Fonts[1];
    std::vector<Area> areas;
    areas.reserve(3);

    if (!content.status.empty()) {
        ImGui::SetNextWindowPos(ImVec2(margin, margin));
        if (ImGui::Begin("status", nullptr, kPanelFlags)) {
            for (const PanelLine& line : content.status) {
                ImGui::PushFont(line.heading ? bold : regular, 0.0f);
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(line.color.x, line.color.y, line.color.z, 1.0f));
                ImGui::TextUnformatted(line.text.data(), line.text.data() + line.text.size());
                ImGui::PopStyleColor();
                ImGui::PopFont();
            }
            areas.emplace_back(window_area(density));
        }
        ImGui::End();
    }

    // A clicked tab stays until a device is used again.
    if (m_picked_revision != content.input->revision)
        m_picked = input::Device::Unset;
    const input::Device in_use = content.device != input::Device::Unset ? content.device : content.input->device;
    const input::Device shown = m_picked != input::Device::Unset ? m_picked : in_use;
    if (content.help) {
        const ImVec2 size = help_size(shown);
        // Shrink to fit a small window.
        const float fit = std::min({1.0f, (screen.x - 4.0f * margin) / (size.x * unit),
                                    (screen.y - 8.0f * margin) / (size.y * unit)});
        ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, screen.y - margin), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
        ImGui::SetNextWindowBgAlpha(0.84f);
        if (fit > 0.2f && ImGui::Begin("controls", nullptr, kPanelFlags)) {
            ImGui::PushFont(bold, 0.0f);
            for (const input::Device device :
                 {input::Device::KeyboardMouse, input::Device::Gamepad, input::Device::SteamController}) {
                if (device == input::Device::SteamController && !content.input->steam_supported && shown != device)
                    continue;
                if (device != input::Device::KeyboardMouse)
                    ImGui::SameLine();
                const std::string_view title = device_title(device);
                ImGui::PushStyleColor(ImGuiCol_Button, device == shown ? ImVec4(0.75f, 0.5f, 0.15f, 0.9f)
                                                                       : ImVec4(0.2f, 0.24f, 0.32f, 0.8f));
                if (ImGui::Button(title.data())) {
                    m_picked = device;
                    m_picked_revision = content.input->revision + 1; // releasing the mouse button is a change too
                }
                ImGui::PopStyleColor();
            }
            ImGui::PopFont();
            ImGui::SameLine(0.0f, 16.0f * unit);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", shown == input::Device::KeyboardMouse ? "H closes this" : "Menu closes this");
            ImGui::Dummy(ImVec2(0.0f, 4.0f * unit));
            const HelpStyle style{.regular = regular, .bold = bold, .unit = unit * fit};
            draw_help(*ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), shown, *content.input, style);
            ImGui::Dummy(ImVec2(size.x * unit * fit, size.y * unit * fit));
            areas.emplace_back(window_area(density));
        }
        if (fit > 0.2f)
            ImGui::End();
    } else if (content.hints) {
        const bool shifted = (content.input->gamepad.held & input::control_bit(input::Control::LeftBumper)) != 0;
        ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, screen.y - margin), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
        ImGui::SetNextWindowBgAlpha(0.55f);
        if (ImGui::Begin("hints", nullptr, kPanelFlags | ImGuiWindowFlags_NoInputs)) {
            const std::string_view hint = hint_text(in_use, shifted);
            ImGui::TextUnformatted(hint.data(), hint.data() + hint.size());
            areas.emplace_back(window_area(density));
        }
        ImGui::End();
    }
    ImGui::Render();
    return areas;
}

void Overlay::build_loading(const std::string_view message, const uint32_t width, const uint32_t height,
                            const float scale)
{
    static_cast<void>(begin_frame(width, height, scale));
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, screen.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::Begin("loading", nullptr, kPanelFlags | ImGuiWindowFlags_NoBackground)) {
        ImGui::PushFont(ImGui::GetIO().Fonts->Fonts[1], ImGui::GetStyle().FontSizeBase * 2.0f);
        ImGui::TextUnformatted("CLAUDE WORLD");
        ImGui::PopFont();
        const size_t dots = static_cast<size_t>(ImGui::GetTime() * 2.5) % 4;
        ImGui::TextDisabled("%.*s%.*s   ", static_cast<int>(message.size()), message.data(), static_cast<int>(dots), "...");
    }
    ImGui::End();
    ImGui::Render();
}

} // namespace ui

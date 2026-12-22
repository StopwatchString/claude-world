#include "app/window.h"

#include <CoreGraphics/CGGeometry.h>
#include <objc/message.h>
#include <objc/runtime.h>

#include <cassert>
#include <string>

extern "C" void* const NSDefaultRunLoopMode; // NSString* from Foundation

namespace app {

namespace {

// AppKit constants (stable ABI values).
constexpr long kActivationPolicyRegular = 0;
constexpr unsigned long kStyleTitled = 1ul << 0;
constexpr unsigned long kStyleClosable = 1ul << 1;
constexpr unsigned long kStyleMiniaturizable = 1ul << 2;
constexpr unsigned long kStyleResizable = 1ul << 3;
constexpr unsigned long kBackingStoreBuffered = 2;
constexpr unsigned long kEventMaskAny = ~0ul;
constexpr unsigned long kEventTypeKeyDown = 10;
constexpr unsigned long kEventTypeKeyUp = 11;
constexpr unsigned long kModifierCommand = 1ul << 20;
constexpr uint16_t kKeyCodeEscape = 53;
constexpr unsigned long kOcclusionStateVisible = 1ul << 1;

/// @brief Sends an Objective-C message with a typed signature.
template <typename R, typename... Args>
R send(void* receiver, const char* selector, Args... args)
{
    using Fn = R (*)(void*, SEL, Args...);
    return reinterpret_cast<Fn>(objc_msgSend)(receiver, sel_registerName(selector), args...);
}

/// @brief Returns an Objective-C class object by name.
void* cls(const char* name)
{
    void* c = reinterpret_cast<void*>(objc_getClass(name));
    assert(c != nullptr);
    return c;
}

/// @brief Returns an autoreleased NSString copy of `text`.
void* ns_string(const std::string_view text)
{
    const std::string copy(text);
    return send<void*>(cls("NSString"), "stringWithUTF8String:", copy.c_str());
}

/// @brief Creates the shared NSApplication with a minimal menu (Quit, Cmd-Q)
///        the first time it is called. Touches the process-wide NSApp.
void ensure_application_g()
{
    static bool initialized = false;
    if (initialized)
        return;
    initialized = true;

    void* ns_app = send<void*>(cls("NSApplication"), "sharedApplication");
    send<bool>(ns_app, "setActivationPolicy:", kActivationPolicyRegular);

    void* menubar = send<void*>(send<void*>(cls("NSMenu"), "alloc"), "init");
    void* app_item = send<void*>(send<void*>(cls("NSMenuItem"), "alloc"), "init");
    send<void>(menubar, "addItem:", app_item);
    void* app_menu = send<void*>(send<void*>(cls("NSMenu"), "alloc"), "init");
    void* quit = send<void*>(send<void*>(cls("NSMenuItem"), "alloc"),
                             "initWithTitle:action:keyEquivalent:", ns_string("Quit"),
                             sel_registerName("terminate:"), ns_string("q"));
    send<void>(app_menu, "addItem:", quit);
    send<void>(app_item, "setSubmenu:", app_menu);
    send<void>(ns_app, "setMainMenu:", menubar);

    send<void>(ns_app, "finishLaunching");
}

} // namespace

std::optional<Window> Window::create(const std::string_view title, const uint32_t width,
                                     const uint32_t height, CA::MetalLayer* layer)
{
    if (layer == nullptr)
        return std::nullopt;
    ensure_application_g();

    const CGRect frame = CGRectMake(0.0, 0.0, width, height);
    void* ns_window = send<void*>(
        send<void*>(cls("NSWindow"), "alloc"), "initWithContentRect:styleMask:backing:defer:", frame,
        kStyleTitled | kStyleClosable | kStyleMiniaturizable | kStyleResizable, kBackingStoreBuffered,
        false);
    if (ns_window == nullptr)
        return std::nullopt;

    send<void>(ns_window, "setReleasedWhenClosed:", false);
    send<void>(ns_window, "setTitle:", ns_string(title));
    send<void>(ns_window, "center");

    void* view = send<void*>(ns_window, "contentView");
    send<void>(view, "setWantsLayer:", true);
    send<void>(view, "setLayer:", static_cast<void*>(layer));

    send<void>(ns_window, "makeKeyAndOrderFront:", static_cast<void*>(nullptr));
    void* ns_app = send<void*>(cls("NSApplication"), "sharedApplication");
    send<void>(ns_app, "activateIgnoringOtherApps:", true);

    return Window(ns_window);
}

Window::Window(void* ns_window) : m_ns_window(ns_window) {}

Window::~Window()
{
    if (m_ns_window != nullptr) {
        send<void>(m_ns_window, "close");
        send<void>(m_ns_window, "release");
    }
}

Window::Window(Window&& other) noexcept
    : m_ns_window(other.m_ns_window), m_escape_pressed(other.m_escape_pressed)
{
    other.m_ns_window = nullptr;
}

Window& Window::operator=(Window&& other) noexcept
{
    if (this != &other) {
        if (m_ns_window != nullptr)
            send<void>(m_ns_window, "release");
        m_ns_window = other.m_ns_window;
        m_escape_pressed = other.m_escape_pressed;
        other.m_ns_window = nullptr;
    }
    return *this;
}

void Window::poll_events()
{
    void* ns_app = send<void*>(cls("NSApplication"), "sharedApplication");
    void* distant_past = send<void*>(cls("NSDate"), "distantPast");
    for (;;) {
        void* event = send<void*>(ns_app, "nextEventMatchingMask:untilDate:inMode:dequeue:",
                                  kEventMaskAny, distant_past, NSDefaultRunLoopMode, true);
        if (event == nullptr)
            break;
        const unsigned long type = send<unsigned long>(event, "type");
        const unsigned long modifiers = send<unsigned long>(event, "modifierFlags");
        const bool is_key = type == kEventTypeKeyDown || type == kEventTypeKeyUp;
        if (type == kEventTypeKeyDown && send<uint16_t>(event, "keyCode") == kKeyCodeEscape)
            m_escape_pressed = true;
        // Plain key presses have no responder here; dropping them avoids the
        // system "unhandled key" beep. Command shortcuts still reach the menu.
        if (is_key && (modifiers & kModifierCommand) == 0)
            continue;
        send<void>(ns_app, "sendEvent:", event);
    }
    send<void>(ns_app, "updateWindows");
}

bool Window::should_close() const
{
    if (m_ns_window == nullptr)
        return true;
    return m_escape_pressed || !send<bool>(m_ns_window, "isVisible");
}

PixelSize Window::pixel_size() const
{
    assert(m_ns_window != nullptr);
    void* view = send<void*>(m_ns_window, "contentView");
    const CGRect bounds = send<CGRect>(view, "bounds");
    const double scale = send<double>(m_ns_window, "backingScaleFactor");
    return PixelSize{
        .width = static_cast<uint32_t>(bounds.size.width * scale),
        .height = static_cast<uint32_t>(bounds.size.height * scale),
    };
}

float Window::backing_scale() const
{
    assert(m_ns_window != nullptr);
    return static_cast<float>(send<double>(m_ns_window, "backingScaleFactor"));
}

bool Window::is_visible() const
{
    assert(m_ns_window != nullptr);
    return (send<unsigned long>(m_ns_window, "occlusionState") & kOcclusionStateVisible) != 0;
}

void Window::set_title(const std::string_view title)
{
    assert(m_ns_window != nullptr);
    send<void>(m_ns_window, "setTitle:", ns_string(title));
}

} // namespace app

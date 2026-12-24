// sc: minimal zero-dependency C++23 library for the 2026 Steam Controller
// via raw HID (/dev/hidraw). Poll-based; no allocations in the hot path.
//
//   auto ctrl = sc::Controller::open();          // auto-detect 28DE:1302/1304
//   if (!ctrl) return 1;
//   for (;;) {
//     sc::State state{};
//     if (ctrl->poll(state))
//       // print/apply changes
//     std::this_thread::sleep_for(std::chrono::milliseconds(4));
//   }

#ifndef SC_INCLUDE_SC_HPP
#define SC_INCLUDE_SC_HPP

#include "sc/platform.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace sc {

// App-facing button names. The enumerator's ordinal is the *application*
// bitfield position; mapping to protocol report bits happens inside the
// library. This is a bit flag enum: there is no Unset member and values
// are not dense above the flags' bit positions.
enum class Button : uint8_t {
  A = 0,
  B,
  X,
  Y,
  Menu,      // central button (byte2 bit6; was briefly mislabeled "Start")
  Steam,
  Select,    // central button (byte3 bit6)
  LeftShoulder,
  RightShoulder,
  LeftTrigger,   // digital "trigger pressed"; analog depth is State::leftTrigger
  RightTrigger,
  L4,
  L5,
  R4,
  R5,
  LeftTrackpadClick,
  RightTrackpadClick,
  LeftStickClick,
  RightStickClick,
  DpadUp,
  DpadDown,
  DpadLeft,
  DpadRight,
  Size,
};

// @brief Returns the bit to OR into a State::buttons bitfield for `button`.
[[nodiscard]] constexpr uint32_t buttonBit(Button button)
{
  return 1u << static_cast<uint32_t>(button);
}

// @brief Returns the lowercase name of `button`, or "?" if it is out of range.
[[nodiscard]] std::string_view enum_to_string(Button button);

// @brief Converts a lowercase name to a Button; returns nullopt if unknown.
[[nodiscard]] std::optional<Button> string_to_enum(std::string_view name);

// Trackpad haptic target for Controller::pulse().
enum class Pad : int8_t {
  Unset = 0,
  Left,
  Right,
  Both,
  Size,
};

// @brief Returns the lowercase name of `pad` ("unset" if out of range).
[[nodiscard]] std::string_view enum_to_string(Pad pad);

// @brief Converts a lowercase name to a Pad; returns nullopt if unknown.
//        (Named apart from string_to_enum(), which already returns Button:
//        overloads cannot differ by return type alone.)
[[nodiscard]] std::optional<Pad> string_to_pad(std::string_view name);

// A 2D vector.
struct Vec2 {
  float x = 0.0f;
  float y = 0.0f;
};

// The state of one trackpad surface.
struct TrackpadState {
  Vec2 pos;      // normalized -1..1
  float pressure = 0.0f; // 0..1
  bool touched = false;
  bool clicked = false;
};

// A snapshot of the whole controller.
struct State {
  uint32_t buttons = 0; // bitfield of Button
  Vec2 leftStick;       // -1..1
  Vec2 rightStick;      // -1..1
  float leftTrigger = 0.0f;  // 0..1
  float rightTrigger = 0.0f; // 0..1
  TrackpadState leftTrackpad;
  TrackpadState rightTrackpad;
  bool leftGripTouch = false;  // deferred: sensor not decoded yet
  bool rightGripTouch = false; // deferred: sensor not decoded yet
};

// @brief Returns true if `button` is down in `state`.
[[nodiscard]] constexpr bool is_down(const State& state, Button button)
{
  return (state.buttons & buttonBit(button)) != 0;
}

// Owns an opened platform device handle (sc::platform) and provides polled
// state plus haptics. Construction is validated: the only way to obtain one
// is the static open() factory.
class Controller final {
 public:
  // @brief Opens a device for reading and writing and wraps it.
  // @param device_path Opaque platform device ID (e.g. /dev/hidrawN on
  //        Linux), or empty to auto-detect the Steam Controller
  //        (28DE:1302/1304).
  // @return The controller, or nullopt if no device is found or the open
  //         fails (a diagnostic is printed to stderr in that case).
  static std::optional<Controller> open(std::string_view device_path = {});

  ~Controller();

  Controller(const Controller& other) = delete;
  Controller& operator=(const Controller& other) = delete;

  Controller(Controller&& other) noexcept;
  Controller& operator=(Controller&& other) noexcept;

  // @brief Reads the latest controller state into `out`.
  // @param out Receives the current state. An out parameter is used to keep
  //        the poll hot path allocation-free.
  // @return true if the state changed since the last poll.
  [[nodiscard]] bool poll(State& out);

  // @brief Sends a vibration command.
  // @param left Left grip magnitude, 0..1 (clamped).
  // @param right Right grip magnitude, 0..1 (clamped).
  // @return true if the write succeeded.
  [[nodiscard]] bool vibrate(float left, float right);

  // @brief Fires a haptic pulse on the trackpad motor(s): `count` pulses of
  //        `on_us` microseconds each, `off_us` apart. A single short pulse
  //        (count 1, ~100-400 us) feels like a detent "tick".
  // @param pad Which trackpad(s); Pad::Unset or Pad::Size is rejected.
  // @return true if the write succeeded.
  [[nodiscard]] bool pulse(Pad pad, uint16_t on_us, uint16_t off_us = 0,
                           uint16_t count = 1);

  // @brief Returns the opaque platform device ID (e.g. /dev/hidrawN on
  //        Linux) this controller was opened from.
  [[nodiscard]] std::string_view devicePath() const;

 private:
  // @brief Adopts an already-opened platform device handle and ID.
  Controller(platform::Handle handle, std::string_view path);

  platform::Handle m_handle = {};
  char m_path[512] = {};
  State m_last = {};
};

} // namespace sc

#endif // SC_INCLUDE_SC_HPP

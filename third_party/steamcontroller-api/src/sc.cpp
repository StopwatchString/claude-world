// sc: implementation of the Steam Controller raw HID library.
//
// open() auto-detects and opens the device via the sc::platform backend
// (see src/platform/platform.hpp). poll() decodes the 0x42 report (see
// src/protocol.hpp); vibrate() drives the Ibex HD-haptics rumble output
// report (0x80).

#include "sc/sc.hpp"

#include "platform/platform.hpp"
#include "protocol.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <format>
#include <iostream>
#include <string>
#include <vector>

namespace sc {

namespace {

// @brief Clamps `value` to [0, 1].
float clamp01(float value)
{
  if (value < 0.0f)
    return 0.0f;
  if (value > 1.0f)
    return 1.0f;
  return value;
}

} // namespace

std::string_view enum_to_string(Button button)
{
  switch (button) {
  case Button::A: return "a";
  case Button::B: return "b";
  case Button::X: return "x";
  case Button::Y: return "y";
  case Button::Menu: return "menu";
  case Button::Steam: return "steam";
  case Button::Select: return "select";
  case Button::LeftShoulder: return "left_shoulder";
  case Button::RightShoulder: return "right_shoulder";
  case Button::LeftTrigger: return "left_trigger";
  case Button::RightTrigger: return "right_trigger";
  case Button::L4: return "l4";
  case Button::L5: return "l5";
  case Button::R4: return "r4";
  case Button::R5: return "r5";
  case Button::LeftTrackpadClick: return "left_trackpad_click";
  case Button::RightTrackpadClick: return "right_trackpad_click";
  case Button::LeftStickClick: return "left_stick_click";
  case Button::RightStickClick: return "right_stick_click";
  case Button::DpadUp: return "dpad_up";
  case Button::DpadDown: return "dpad_down";
  case Button::DpadLeft: return "dpad_left";
  case Button::DpadRight: return "dpad_right";
  case Button::Size: break;
  }
  return "?";
}

std::optional<Button> string_to_enum(std::string_view name)
{
  if (name == "a") return Button::A;
  if (name == "b") return Button::B;
  if (name == "x") return Button::X;
  if (name == "y") return Button::Y;
  if (name == "menu") return Button::Menu;
  if (name == "steam") return Button::Steam;
  if (name == "select") return Button::Select;
  if (name == "left_shoulder") return Button::LeftShoulder;
  if (name == "right_shoulder") return Button::RightShoulder;
  if (name == "left_trigger") return Button::LeftTrigger;
  if (name == "right_trigger") return Button::RightTrigger;
  if (name == "l4") return Button::L4;
  if (name == "l5") return Button::L5;
  if (name == "r4") return Button::R4;
  if (name == "r5") return Button::R5;
  if (name == "left_trackpad_click") return Button::LeftTrackpadClick;
  if (name == "right_trackpad_click") return Button::RightTrackpadClick;
  if (name == "left_stick_click") return Button::LeftStickClick;
  if (name == "right_stick_click") return Button::RightStickClick;
  if (name == "dpad_up") return Button::DpadUp;
  if (name == "dpad_down") return Button::DpadDown;
  if (name == "dpad_left") return Button::DpadLeft;
  if (name == "dpad_right") return Button::DpadRight;
  return std::nullopt;
}

std::string_view enum_to_string(Pad pad)
{
  switch (pad) {
  case Pad::Left: return "left";
  case Pad::Right: return "right";
  case Pad::Both: return "both";
  case Pad::Unset:
  case Pad::Size: break;
  }
  return "unset";
}

std::optional<Pad> string_to_pad(std::string_view name)
{
  if (name == "left") return Pad::Left;
  if (name == "right") return Pad::Right;
  if (name == "both") return Pad::Both;
  return std::nullopt;
}

Controller::Controller(platform::Handle handle, std::string_view path)
    : m_handle(handle)
{
  std::snprintf(m_path, sizeof(m_path), "%s", path.substr(0, sizeof(m_path) - 1).data());
}

Controller::~Controller()
{
  platform::close(m_handle);
}

Controller::Controller(Controller&& other) noexcept : m_handle(other.m_handle)
{
  std::memcpy(m_path, other.m_path, sizeof(m_path));
  m_last = other.m_last;
  other.m_handle = {};
}

Controller& Controller::operator=(Controller&& other) noexcept
{
  if (this != &other) {
    platform::close(m_handle);
    m_handle = other.m_handle;
    std::memcpy(m_path, other.m_path, sizeof(m_path));
    m_last = other.m_last;
    other.m_handle = {};
  }
  return *this;
}

std::optional<Controller> Controller::open(std::string_view device_path)
{
  std::string id;
  if (!device_path.empty()) {
    id = std::string(device_path);
  } else {
    const std::vector<std::string> devices = platform::enumerate();
    if (devices.empty()) {
      std::cerr << std::format("sc: no Steam Controller (28DE:1302/1304) found\n");
      return std::nullopt;
    }
    id = devices.front();
    if (devices.size() > 1) {
      // Multiple interfaces (wireless): pick the one actively sending 0x42.
      for (const std::string& candidate : devices)
        if (platform::isActiveInput(candidate)) {
          id = candidate;
          break;
        }
    }
  }

  const std::optional<platform::Handle> handle = platform::open(id);
  if (!handle)
    return std::nullopt;

  return Controller(*handle, id);
}

bool Controller::poll(State& out)
{
  // Known limitation: the raw device normally delivers one report per read(); we
  // decode the first byte of each read as the report id. Sufficient at the
  // 4 ms poll cadence. We keep the most recent 0x42 report so buttons and
  // analog are decoded from the same frame.
  uint8_t buf[64];   // per-read scratch (reports are <= 63 bytes)
  uint8_t latest[64];
  size_t latest_n = 0;
  bool got_report = false;

  for (;;) {
    const int32_t n = platform::read(m_handle, buf, sizeof(buf));
    if (n <= 0)
      break; // 0 = no more data, <0 (EAGAIN) = drained
    if (n < 18 || buf[0] != 0x42)
      continue;
    std::memcpy(latest, buf, static_cast<size_t>(n));
    latest_n = static_cast<size_t>(n);
    got_report = true;
  }

  if (!got_report) {
    out = m_last;
    return false;
  }

  out = m_last;
  out.buttons = protocol::decode_buttons(latest, latest_n);
  protocol::decode_analog(latest, latest_n, out);
  protocol::decode_trackpads(latest, latest_n, out);
  out.leftTrackpad.clicked = is_down(out, Button::LeftTrackpadClick);
  out.rightTrackpad.clicked = is_down(out, Button::RightTrackpadClick);

  const bool changed =
      out.buttons != m_last.buttons ||
      out.leftStick.x != m_last.leftStick.x ||
      out.leftStick.y != m_last.leftStick.y ||
      out.rightStick.x != m_last.rightStick.x ||
      out.rightStick.y != m_last.rightStick.y ||
      out.leftTrigger != m_last.leftTrigger ||
      out.rightTrigger != m_last.rightTrigger ||
      out.leftTrackpad.pos.x != m_last.leftTrackpad.pos.x ||
      out.leftTrackpad.pos.y != m_last.leftTrackpad.pos.y ||
      out.leftTrackpad.pressure != m_last.leftTrackpad.pressure ||
      out.leftTrackpad.touched != m_last.leftTrackpad.touched ||
      out.rightTrackpad.pos.x != m_last.rightTrackpad.pos.x ||
      out.rightTrackpad.pos.y != m_last.rightTrackpad.pos.y ||
      out.rightTrackpad.pressure != m_last.rightTrackpad.pressure ||
      out.rightTrackpad.touched != m_last.rightTrackpad.touched;
  m_last = out;
  return changed;
}

bool Controller::vibrate(float left, float right)
{
  // Ibex (2026) HD haptics: output report 0x80, 10 bytes total.
  //   [0x80][type=0][intensity le16=0][left.speed le16][left.gain=2]
  //          [right.speed le16][right.gain=0]
  // Magnitude (0..1) maps to the speed fields (0..0xFFFF). The firmware keeps
  // the motor running only while reports keep arriving, so sustained rumble
  // needs repeated calls (~20 Hz); a single call is one pulse.
  const uint16_t l = static_cast<uint16_t>(clamp01(left) * 65535.0f);
  const uint16_t r = static_cast<uint16_t>(clamp01(right) * 65535.0f);

  uint8_t report[10];
  report[0] = 0x80;                          // id
  report[1] = 0x00;                          // type
  report[2] = 0x00;
  report[3] = 0x00;                          // intensity (le16) = 0
  report[4] = static_cast<uint8_t>(l & 0xff);
  report[5] = static_cast<uint8_t>(l >> 8);  // left speed (le16)
  report[6] = 0x02;                          // left gain
  report[7] = static_cast<uint8_t>(r & 0xff);
  report[8] = static_cast<uint8_t>(r >> 8);  // right speed (le16)
  report[9] = 0x00;                          // right gain

  const int32_t n = platform::write(m_handle, report, sizeof(report));
  return n == static_cast<int32_t>(sizeof(report));
}

bool Controller::pulse(Pad pad, uint16_t on_us, uint16_t off_us, uint16_t count)
{
  const std::optional<std::array<uint8_t, 8>> report =
      protocol::encode_pulse(pad, on_us, off_us, count);
  if (!report)
    return false;
  const int32_t n = platform::write(m_handle, report->data(), report->size());
  return n == static_cast<int32_t>(report->size());
}

std::string_view Controller::devicePath() const
{
  return m_path;
}

} // namespace sc

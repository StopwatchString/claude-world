// sc: protocol decoding for the 2026 Steam Controller main input report
// (0x42). Implementation detail — not part of the public API.
//
// Layout (verified, see docs/report-format.md): payload bytes are
// 0-indexed INCLUDING the id byte, so data[0] == 0x42. The button state is
// a level (not an edge) in bytes 2,3,4 — three 8-bit masks. All other
// bytes are counters/noise/analog and are decoded as documented per
// function.

#ifndef SC_SRC_PROTOCOL_HPP
#define SC_SRC_PROTOCOL_HPP

#include <sc/sc.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace sc::protocol {

// One row of the (byte, bit) -> app button mapping table.
struct ButtonEntry {
  int8_t byte;      // offset into the 0x42 payload
  int8_t bit;       // bit within that byte
  Button button;    // app button
};

// (byte, bit) -> app button. Physically-confirmed mappings only; everything
// else stays unmapped (0) until a clean `sc-mapper` pass pins its byte/bit.
//
// All 23 app buttons are physically confirmed (see docs/report-format.md).
// (The earlier offset-based reconstruction of the lost capture was discarded; the
// shoulders and L4/L5/R4/R5 assignments from the last mapped version were confirmed
// and kept. "Start" was a mislabel of the Menu button at byte2 bit6.)
constexpr ButtonEntry kButtonEntries[] = {
  { 2, 0, Button::A },
  { 2, 1, Button::B },
  { 2, 2, Button::X },
  { 2, 3, Button::Y },
  { 2, 5, Button::RightStickClick },
  { 2, 6, Button::Menu },
  { 2, 7, Button::R4 },
  { 3, 0, Button::R5 },
  { 3, 1, Button::RightShoulder },
  { 3, 2, Button::DpadDown },
  { 3, 3, Button::DpadRight },
  { 3, 4, Button::DpadLeft },
  { 3, 5, Button::DpadUp },
  { 3, 6, Button::Select },
  { 3, 7, Button::LeftStickClick },
  { 4, 0, Button::Steam },
  { 4, 1, Button::L4 },
  { 4, 2, Button::L5 },
  { 4, 3, Button::LeftShoulder },
  { 4, 6, Button::RightTrackpadClick },
  { 4, 7, Button::RightTrigger },
  { 5, 2, Button::LeftTrackpadClick },
  { 5, 3, Button::LeftTrigger },
};

// @brief Decodes a raw 0x42 report into the app button bitfield.
// @param data Raw report payload, starting with the 0x42 id byte.
// @param len Length of `data` in bytes.
// @return The button bitfield, or 0 if the buffer is too short or is not a
//         0x42 report. No allocation.
[[nodiscard]] inline uint32_t decode_buttons(const uint8_t* data, size_t len)
{
  if (len < 5 || data[0] != 0x42)
    return 0;

  uint32_t buttons = 0;
  for (const ButtonEntry& e : kButtonEntries) {
    if ((data[e.byte] & (1u << static_cast<uint32_t>(e.bit))) != 0)
      buttons |= buttonBit(e.button);
  }
  return buttons;
}

// @brief Reads a signed 16-bit little-endian value from `data` at offset
//        `lo`.
// @param data Raw report payload.
// @param lo Byte offset of the low byte; `data[lo + 1]` must be in bounds.
[[nodiscard]] inline int16_t read_i16le(const uint8_t* data, int16_t lo)
{
  return static_cast<int16_t>(
      static_cast<uint16_t>(data[lo] | (static_cast<uint16_t>(data[lo + 1]) << 8)));
}

// @brief Reads an unsigned 16-bit little-endian value from `data` at offset
//        `lo`.
// @param data Raw report payload.
// @param lo Byte offset of the low byte; `data[lo + 1]` must be in bounds.
[[nodiscard]] inline uint16_t read_u16le(const uint8_t* data, int16_t lo)
{
  return static_cast<uint16_t>(data[lo] | (static_cast<uint16_t>(data[lo + 1]) << 8));
}

// @brief Clamps `value` to [lo, hi].
[[nodiscard]] constexpr float clampf(float value, float lo, float hi)
{
  if (value < lo)
    return lo;
  if (value > hi)
    return hi;
  return value;
}

// @brief Decodes the analog region of a 0x42 report (bytes 6-17, all signed
//        16-bit little-endian) into the State's stick/trigger fields.
// @param data Raw report payload, starting with the 0x42 id byte.
// @param len Length of `data` in bytes.
// @param out Receives the decoded stick/trigger values.
// @return true if the buffer is long enough and is a 0x42 report. No
//         allocation.
//
//   bytes 6-7   left trigger    (0..+32767)
//   bytes 8-9   right trigger   (0..+32767)
//   bytes 10-11 left stick X    (-32768..+32767; + = right)
//   bytes 12-13 left stick Y    (-32768..+32767; + = up)
//   bytes 14-15 right stick X   (-32768..+32767; + = right)
//   bytes 16-17 right stick Y   (-32768..+32767; + = up)
inline bool decode_analog(const uint8_t* data, size_t len, State& out)
{
  if (len < 18 || data[0] != 0x42)
    return false;

  constexpr float kScale = 1.0f / 32767.0f;

  out.leftStick.x = clampf(static_cast<float>(read_i16le(data, 10)) * kScale, -1.0f, 1.0f);
  out.leftStick.y = clampf(static_cast<float>(read_i16le(data, 12)) * kScale, -1.0f, 1.0f);
  out.rightStick.x = clampf(static_cast<float>(read_i16le(data, 14)) * kScale, -1.0f, 1.0f);
  out.rightStick.y = clampf(static_cast<float>(read_i16le(data, 16)) * kScale, -1.0f, 1.0f);
  out.leftTrigger = clampf(static_cast<float>(read_i16le(data, 6)) * kScale, 0.0f, 1.0f);
  out.rightTrigger = clampf(static_cast<float>(read_i16le(data, 8)) * kScale, 0.0f, 1.0f);
  return true;
}

// @brief Decodes the trackpad region of a 0x42 report. Each trackpad is 3
//        signed/unsigned 16-bit LE values: X, Y, pressure.
// @param data Raw report payload, starting with the 0x42 id byte.
// @param len Length of `data` in bytes.
// @param out Receives the decoded trackpad values. `clicked` is set by the
//        caller from the button field.
//
//   left  trackpad: bytes 18-23  (X=18-19, Y=20-21, pressure=22-23)
//   right trackpad: bytes 24-29  (X=24-25, Y=26-27, pressure=28-29)
//
// pos is the finger offset from center, normalized -1..1; pressure is 0..1.
// At rest (no finger) all six bytes are 0, so `touched` is a small pressure
// threshold. No allocation.
inline void decode_trackpads(const uint8_t* data, size_t len, State& out)
{
  if (len < 30 || data[0] != 0x42)
    return;

  constexpr float kAxisScale = 1.0f / 32767.0f;
  constexpr float kPressureScale = 1.0f / 25000.0f; // nominal full press

  const uint16_t lpress = read_u16le(data, 22);
  const uint16_t rpress = read_u16le(data, 28);

  out.leftTrackpad.pos.x =
      clampf(static_cast<float>(read_i16le(data, 18)) * kAxisScale, -1.0f, 1.0f);
  out.leftTrackpad.pos.y =
      clampf(static_cast<float>(read_i16le(data, 20)) * kAxisScale, -1.0f, 1.0f);
  out.leftTrackpad.pressure =
      clampf(static_cast<float>(lpress) * kPressureScale, 0.0f, 1.0f);
  out.leftTrackpad.touched = lpress > 50;

  out.rightTrackpad.pos.x =
      clampf(static_cast<float>(read_i16le(data, 24)) * kAxisScale, -1.0f, 1.0f);
  out.rightTrackpad.pos.y =
      clampf(static_cast<float>(read_i16le(data, 26)) * kAxisScale, -1.0f, 1.0f);
  out.rightTrackpad.pressure =
      clampf(static_cast<float>(rpress) * kPressureScale, 0.0f, 1.0f);
  out.rightTrackpad.touched = rpress > 50;
}

// @brief Encodes the Ibex trackpad haptic pulse output report (0x81):
//        [0x81][side][on_us le16][off_us le16][repeat_count le16].
//        On the wire left and right are swapped (kernel hid-steam.c:
//        "swapped on this report for legacy reasons"): side 0 = right pad,
//        1 = left pad, 2 = both.
// @return The 8-byte report, or nullopt for Pad::Unset / Pad::Size.
[[nodiscard]] constexpr std::optional<std::array<uint8_t, 8>> encode_pulse(
    Pad pad, uint16_t on_us, uint16_t off_us, uint16_t count)
{
  uint8_t side = 0;
  switch (pad) {
  case Pad::Right: side = 0; break;
  case Pad::Left:  side = 1; break;
  case Pad::Both:  side = 2; break;
  case Pad::Unset:
  case Pad::Size:
    return std::nullopt;
  }
  return std::array<uint8_t, 8>{
      0x81, side,
      static_cast<uint8_t>(on_us & 0xff), static_cast<uint8_t>(on_us >> 8),
      static_cast<uint8_t>(off_us & 0xff), static_cast<uint8_t>(off_us >> 8),
      static_cast<uint8_t>(count & 0xff), static_cast<uint8_t>(count >> 8)};
}

} // namespace sc::protocol

#endif // SC_SRC_PROTOCOL_HPP

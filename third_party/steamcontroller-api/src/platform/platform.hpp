// sc::platform backend: the concrete device interface used by src/sc.cpp.
// On Linux the implementation is in linux.cpp (hidraw via sysfs); on macOS
// it is in macos.cpp (IOKit HID).

#ifndef SC_SRC_PLATFORM_PLATFORM_HPP
#define SC_SRC_PLATFORM_PLATFORM_HPP

#include "sc/platform.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace sc::platform {

// @brief Lists device IDs of connected Steam Controllers (28DE:1302/1304).
//        IDs are opaque printable strings ("/dev/hidrawN" on Linux,
//        "iokit:<registry entry id>" on macOS).
//        Empty vector = no device connected.
[[nodiscard]] std::vector<std::string> enumerate();

// @brief Probes a device ID for up to ~50 ms; true if it is actively
//        streaming 0x42 main-input reports. Used to pick the right
//        interface of a multi-interface wireless Puck.
[[nodiscard]] bool isActiveInput(const std::string& id);

// @brief Opens a device read/write, non-blocking.
// @return The handle, or nullopt on failure (a diagnostic is printed to
//         stderr, matching current open() behavior).
[[nodiscard]] std::optional<Handle> open(const std::string& id);

// @brief Non-blocking read of one report: report ID in buf[0], payload
//        <= 63 bytes (call with a 64-byte buffer).
// @return >0 bytes read, 0 = no more data right now, <0 = error.
int32_t read(Handle& h, uint8_t* buf, size_t cap);

// @brief Writes one output report; returns bytes written, <0 = error.
int32_t write(Handle& h, const uint8_t* buf, size_t n);

// @brief Closes the handle. Safe to call on a closed handle.
void close(Handle& h);

} // namespace sc::platform

#endif // SC_SRC_PLATFORM_PLATFORM_HPP

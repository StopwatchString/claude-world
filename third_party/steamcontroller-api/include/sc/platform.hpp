// sc: platform backend seam for the Steam Controller library.
//
// Abstracts the OS-specific device handling (enumeration, opening, read,
// write, close) behind an opaque handle so that src/sc.cpp stays portable.

#ifndef SC_INCLUDE_PLATFORM_HPP
#define SC_INCLUDE_PLATFORM_HPP

#include <cstdint>

namespace sc::platform {

// @brief Opaque handle to an opened controller device.
//        On Linux it wraps a file descriptor; on macOS it is an index into
//        the IOKit backend's table of open devices.
struct Handle {
  int32_t value = -1;
};

} // namespace sc::platform

#endif // SC_INCLUDE_PLATFORM_HPP

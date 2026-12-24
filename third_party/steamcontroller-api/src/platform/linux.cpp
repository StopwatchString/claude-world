// sc::platform Linux backend: sysfs auto-detection of /dev/hidrawN nodes
// and thin wrappers around the POSIX open/read/write/close calls.

#include "platform.hpp"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <format>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

namespace sc::platform {

// @brief Finds the /dev/hidrawN node for the Steam Controller.
// Wired it is 28DE:1302 (a single interface); via the wireless Puck it is
// 28DE:1304 and exposes several HID interfaces, of which only one is
// actively delivering the 0x42 main input.
std::vector<std::string> enumerate()
{
  std::vector<std::string> candidates;
  candidates.reserve(4);

  const std::filesystem::directory_iterator hid_bus_end;
  const std::filesystem::directory_iterator hid_bus_it("/sys/bus/hid/devices");
  if (hid_bus_it == hid_bus_end)
    return candidates;

  for (std::filesystem::directory_iterator it = hid_bus_it; it != hid_bus_end; ++it) {
    const std::filesystem::directory_entry& dev = *it;
    const std::string name = dev.path().filename().string();
    const bool wired = name.starts_with("0003:28DE:1302");    // wired
    const bool wireless = name.starts_with("0003:28DE:1304"); // Puck
    if (!wired && !wireless)
      continue;
    // <dev>/hidraw/hidrawN is the raw node (the 'device' symlink is absent on
    // some kernels).
    const std::filesystem::directory_iterator hidraw_end;
    const std::filesystem::directory_iterator hidraw_it(dev.path() / "hidraw");
    if (hidraw_it == hidraw_end)
      continue;
    for (std::filesystem::directory_iterator node_it = hidraw_it;
         node_it != hidraw_end; ++node_it) {
      const std::string node_name = node_it->path().filename().string();
      if (node_name.starts_with("hidraw"))
        candidates.push_back("/dev/" + node_name);
    }
  }

  return candidates;
}

// @brief Returns true if `id` is currently delivering 0x42 main-input
//        reports (checks for up to ~50 ms).
// The controller reports 0x42 at ~250 Hz, so the active interface is caught
// quickly.
bool isActiveInput(const std::string& id)
{
  const int32_t fd = ::open(id.c_str(), O_RDONLY | O_NONBLOCK);
  if (fd < 0)
    return false;
  uint8_t buf[64];
  bool active = false;
  const auto end =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
  while (!active && std::chrono::steady_clock::now() < end) {
    const ssize_t n = ::read(fd, buf, sizeof(buf));
    if (n > 0 && buf[0] == 0x42)
      active = true;
    else if (n <= 0)
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  ::close(fd);
  return active;
}

// @brief Opens the device `id` read/write, non-blocking.
std::optional<Handle> open(const std::string& id)
{
  const int32_t fd = ::open(id.c_str(), O_RDWR | O_NONBLOCK);
  if (fd < 0) {
    std::cerr << std::format("sc: failed to open {}: {}\n", id,
                             std::strerror(errno));
    return std::nullopt;
  }
  return Handle{fd};
}

int32_t read(Handle& h, uint8_t* buf, size_t cap)
{
  return static_cast<int32_t>(::read(h.value, buf, cap));
}

int32_t write(Handle& h, const uint8_t* buf, size_t n)
{
  return static_cast<int32_t>(::write(h.value, buf, n));
}

void close(Handle& h)
{
  if (h.value >= 0)
    ::close(h.value);
  h.value = -1;
}

} // namespace sc::platform

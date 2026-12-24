// sc-mapper: ground-truth byte/bit mapper for the 2026 Steam Controller.
//
// Press ONE physical button at a time (release it fully before the next). For
// each stable bit change in the tracked channels it prints the report/byte/bit,
// so you can build an exact physical-name -> (report,byte,bit) table with zero
// guessing. High-frequency IMU/counter noise is filtered by requiring a change to
// persist across several consecutive reports.
//
// Tracked channels:
//   0x42 payload bytes 2,3,4,5  (button field + the "wandering" byte5)
//   0x40 payload byte 1          (mouse/trackpad button bits)
//
//   ./sc-mapper                 auto-detect
//   ./sc-mapper --device /dev/hidraw10
//
// Do one clean pass over every control you still need to pin.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <filesystem>

namespace fs = std::filesystem;

// Find the /dev/hidrawN node for a HID device with vendor 0x28de, product 0x1302.
static std::string find_device()
{
  for (const auto& dev : fs::directory_iterator("/sys/bus/hid/devices")) {
    const std::string name = dev.path().filename().string(); // e.g. 0003:28DE:1302.0013
    if (name.rfind("0003:28DE:1302", 0) != 0)
      continue;
    for (const auto& h : fs::directory_iterator(dev.path() / "hidraw")) {
      const std::string node = h.path().filename().string();
      if (node.starts_with("hidraw"))
        return "/dev/" + node;
    }
  }
  return {};
}

// A tracked (report id, payload byte) pair.
struct Channel {
  uint8_t id;
  int byte;
  const char* label;
};

constexpr Channel kChannels[] = {
  { 0x42, 2, "0x42 byte2" },
  { 0x42, 3, "0x42 byte3" },
  { 0x42, 4, "0x42 byte4" },
  { 0x42, 5, "0x42 byte5" },
  { 0x40, 1, "0x40 byte1" },
};
constexpr int kNumChannels = 5;
constexpr int kStableCount = 5; // a change must persist this many reports

int main(int argc, char** argv)
{
  std::string path;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a == "--device" && i + 1 < argc)
      path = argv[++i];
    else {
      std::fprintf(stderr, "unknown arg: %s\n", a.c_str());
      return 1;
    }
  }
  if (path.empty()) {
    path = find_device();
    if (path.empty()) {
      std::fprintf(stderr, "no Steam Controller (28DE:1302) found; use --device\n");
      return 1;
    }
  }
  std::printf("Using %s\n", path.c_str());

  int fd = ::open(path.c_str(), O_RDWR | O_NONBLOCK);
  if (fd < 0) {
    perror("open");
    return 1;
  }

  std::printf("\nPress ONE control at a time; release fully before the next.\n");
  std::printf("Tracking channels:\n");
  for (int i = 0; i < kNumChannels; i++)
    std::printf("  %s\n", kChannels[i].label);
  std::printf("\nStable bit changes are printed below.\n\n");

  uint8_t report[512];
  uint8_t stable[kNumChannels] = {};
  uint8_t pending[kNumChannels] = {};
  int pending_count[kNumChannels] = {};
  bool inited[kNumChannels] = {};

  for (;;) {
    pollfd pfd{};
    pfd.fd = fd;
    pfd.events = POLLIN;
    if (poll(&pfd, 1, 100) <= 0)
      continue;
    ssize_t n = ::read(fd, report, sizeof(report));
    if (n <= 0)
      continue;

    for (int i = 0; i < kNumChannels; i++) {
      if (kChannels[i].id != report[0])
        continue;
      if (n < kChannels[i].byte + 1)
        continue;
      const uint8_t cur = report[kChannels[i].byte];

      if (!inited[i]) {
        stable[i] = cur;
        inited[i] = true;
        continue;
      }
      if (cur == stable[i]) {
        pending_count[i] = 0;
        continue;
      }
      if (pending_count[i] == 0) {
        pending[i] = cur;
        pending_count[i] = 1;
      } else if (pending[i] == cur) {
        pending_count[i]++;
      } else {
        pending[i] = cur; // changed again mid-way; restart
        pending_count[i] = 1;
      }
      if (pending_count[i] < kStableCount)
        continue;

      const uint8_t diff = static_cast<uint8_t>(stable[i] ^ pending[i]);
      for (int b = 0; b < 8; b++) {
        if ((diff & (1u << b)) == 0)
          continue;
        if (pending[i] & (1u << b))
          std::printf("PRESS   %s bit%d (0x%02x)\n", kChannels[i].label, b, 1 << b);
        else
          std::printf("RELEASE %s bit%d (0x%02x)\n", kChannels[i].label, b, 1 << b);
      }
      stable[i] = pending[i];
      pending_count[i] = 0;
      std::fflush(stdout);
    }
  }
}

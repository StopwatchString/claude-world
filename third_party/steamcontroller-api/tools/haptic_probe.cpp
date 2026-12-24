// sc-haptic: verify the Ibex (2026) HD-haptics rumble output report (0x80).
//
// Report layout (10 bytes):
//   [0x80][type=0][intensity le16=0][left.speed le16][left.gain=2]
//          [right.speed le16][right.gain=0]
//
// The firmware keeps a motor running only while reports keep arriving, so each
// test streams the report at ~20 Hz for a few seconds. Feel the controller and
// note which side vibrates (confirms the left/right speed mapping).
//
//   ./sc-haptic                 auto-detect
//   ./sc-haptic --device /dev/hidraw10

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include <fcntl.h>
#include <unistd.h>
#include <chrono>
#include <thread>
#include <filesystem>

namespace fs = std::filesystem;

static std::string find_device()
{
  for (const auto& dev : fs::directory_iterator("/sys/bus/hid/devices")) {
    const std::string name = dev.path().filename().string();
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

// Build the 0x80 rumble report for 0..1 magnitudes.
static void build_rumble(uint8_t* buf, float left, float right)
{
  const auto clamp01 = [](float v) {
    if (v < 0.0f)
      return 0.0f;
    if (v > 1.0f)
      return 1.0f;
    return v;
  };
  const uint16_t l = static_cast<uint16_t>(clamp01(left) * 65535.0f);
  const uint16_t r = static_cast<uint16_t>(clamp01(right) * 65535.0f);
  buf[0] = 0x80;
  buf[1] = 0x00;                          // type
  buf[2] = 0x00;
  buf[3] = 0x00;                          // intensity le16 = 0
  buf[4] = static_cast<uint8_t>(l & 0xff);
  buf[5] = static_cast<uint8_t>(l >> 8);  // left speed le16
  buf[6] = 0x02;                          // left gain
  buf[7] = static_cast<uint8_t>(r & 0xff);
  buf[8] = static_cast<uint8_t>(r >> 8);  // right speed le16
  buf[9] = 0x00;                          // right gain
}

struct Test {
  const char* label;
  float left;
  float right;
};

static const Test kTests[] = {
  { "BOTH full (1.0, 1.0)", 1.0f, 1.0f },
  { "LEFT  only (1.0, 0.0)", 1.0f, 0.0f },
  { "RIGHT only (0.0, 1.0)", 0.0f, 1.0f },
};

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

  int fd = ::open(path.c_str(), O_RDWR);
  if (fd < 0) {
    perror("open");
    return 1;
  }

  std::printf("\nGRAB THE CONTROLLER. 3 tests, ~3s each.\n");
  for (int c = 3; c > 0; c--) {
    std::printf("  starting in %d...\n", c);
    std::this_thread::sleep_for(std::chrono::seconds(1));
  }

  uint8_t buf[10];
  for (size_t t = 0; t < sizeof(kTests) / sizeof(kTests[0]); t++) {
    std::printf("\n[ %zu ] %s\n", t + 1, kTests[t].label);
    build_rumble(buf, kTests[t].left, kTests[t].right);

    auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    long ok = 0, fail = 0;
    while (std::chrono::steady_clock::now() < end) {
      if (::write(fd, buf, sizeof(buf)) == static_cast<ssize_t>(sizeof(buf)))
        ok++;
      else
        fail++;
      std::this_thread::sleep_for(std::chrono::milliseconds(50)); // ~20 Hz
    }
    std::printf("      (wrote %ld ok, %ld fail)\n", ok, fail);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
  }

  std::printf("\nDone. Tell me which side vibrated for each test.\n");
  ::close(fd);
  return 0;
}

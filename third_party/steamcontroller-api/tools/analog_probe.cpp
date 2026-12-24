// sc-analog: map the 0x42 analog bytes to stick/trigger axes.
//
// For each control it prompts you to push/press to a known position and HOLD STEADY.
// It records the MEDIAN of the last 1.5 s of the window (not the min/max), which
// rejects the motion-transient IMU/gyro spikes and shows the resting position value.
// The byte that moves for "L-stick UP" vs "L-stick DOWN" is the L-stick Y axis, etc.
//
//   ./sc-analog                 auto-detect
//   ./sc-analog --device /dev/hidraw10

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include <array>
#include <algorithm>

#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <filesystem>
#include <chrono>

namespace fs = std::filesystem;
using tclk = std::chrono::steady_clock;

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

constexpr int kFirst = 6;
constexpr int kNum = 16; // bytes 6..21
constexpr int kHoldMs = 4000;   // total hold window
constexpr int kSampleMs = 1500; // steady-state window (last N ms)

struct Action {
  const char* label;
};

constexpr Action kActions[] = {
  { "L-stick UP" },
  { "L-stick DOWN" },
  { "L-stick LEFT" },
  { "L-stick RIGHT" },
  { "R-stick UP" },
  { "R-stick DOWN" },
  { "R-stick LEFT" },
  { "R-stick RIGHT" },
  { "L-trigger FULL" },
  { "R-trigger FULL" },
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

  int fd = ::open(path.c_str(), O_RDWR | O_NONBLOCK);
  if (fd < 0) {
    perror("open");
    return 1;
  }

  uint8_t report[512];
  pollfd pfd{};
  pfd.fd = fd;
  pfd.events = POLLIN;
  auto now_ms = [] {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               tclk::now().time_since_epoch()).count();
  };

  // Results are also written to a text file so they can be read back without
  // copy/paste.
  const char* out_path = "captures/analog.txt";
  std::error_code ec;
  std::filesystem::create_directories("captures", ec);
  std::FILE* out = std::fopen(out_path, "w");
  if (out == nullptr) {
    std::fprintf(stderr, "cannot open %s for writing\n", out_path);
    return 1;
  }
  std::fprintf(out, "# sc-analog results (median of last %d ms per action)\n", kSampleMs);
  std::fprintf(out, "# device: %s\n", path.c_str());

  // Baseline: everything centered/released.
  std::printf("\nKeep everything CENTERED / RELEASED, hold 2s...\n");
  {
    auto t0 = now_ms();
    std::array<uint8_t, kNum> last{};
    while (now_ms() - t0 < 2000) {
      if (poll(&pfd, 1, 50) <= 0)
        continue;
      ssize_t n = ::read(fd, report, sizeof(report));
      if (n < kFirst + kNum || report[0] != 0x42)
        continue;
      for (int i = 0; i < kNum; i++)
        last[i] = report[kFirst + i];
    }
    std::string rest = "resting:";
    for (int i = 0; i < kNum; i++) {
      char buf[16];
      std::snprintf(buf, sizeof(buf), " b%d=%02x", kFirst + i, last[i]);
      rest += buf;
    }
    std::printf("\n%s\n\n", rest.c_str());
    std::fprintf(out, "%s\n", rest.c_str());
  }

  std::printf("%-16s", "action");
  for (int i = 0; i < kNum; i++)
    std::printf(" b%d[med]", kFirst + i);
  std::printf("\n");

  for (const auto& act : kActions) {
    std::printf("\n=== %s : push/press NOW, then HOLD STEADY for 4s ===\n", act.label);
    std::vector<long long> times;
    std::vector<std::array<uint8_t, kNum>> vals;
    auto t0 = now_ms();
    while (now_ms() - t0 < kHoldMs) {
      if (poll(&pfd, 1, 50) <= 0)
        continue;
      ssize_t n = ::read(fd, report, sizeof(report));
      if (n < kFirst + kNum || report[0] != 0x42)
        continue;
      long long t = now_ms();
      std::array<uint8_t, kNum> v{};
      for (int i = 0; i < kNum; i++)
        v[i] = report[kFirst + i];
      times.push_back(t);
      vals.push_back(v);
    }

    // median of the last kSampleMs
    long long cutoff = (times.empty() ? 0 : times.back()) - kSampleMs;
    std::string row;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%-16s", act.label);
    row += buf;
    for (int i = 0; i < kNum; i++) {
      std::vector<int> col;
      for (size_t s = 0; s < vals.size(); s++)
        if (times[s] >= cutoff)
          col.push_back(vals[s][i]);
      int med = 0;
      if (!col.empty()) {
        std::sort(col.begin(), col.end());
        med = col[col.size() / 2];
      }
      std::snprintf(buf, sizeof(buf), " b%d[%02x]", kFirst + i, med);
      row += buf;
    }
    std::snprintf(buf, sizeof(buf), "  (n=%zu)", vals.size());
    row += buf;
    std::printf("%s\n", row.c_str());
    std::fprintf(out, "%s\n", row.c_str());

    // release pause so the next axis starts from rest
    auto rel = tclk::now() + std::chrono::milliseconds(1500);
    while (tclk::now() < rel) {
      if (poll(&pfd, 1, 50) > 0) {
        ssize_t r = ::read(fd, report, sizeof(report));
        (void)r;
      }
    }
  }
  std::fclose(out);
  std::printf("\nDone. Wrote %s\n", out_path);
}

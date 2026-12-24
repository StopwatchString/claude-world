// sc-trackpad: decode the trackpad position + pressure bytes.
//
// The trackpad rides on the 0x40 report (id, btn, x, y, z, extra). We capture
// 0x40 AND 0x42 while you touch/press a known trackpad position and HOLD STEADY,
// so we can tell which bytes carry position vs pressure and which trackpad the
// 0x40 "btn" byte selects.
//
//   ./sc-trackpad                 auto-detect
//   ./sc-trackpad --device /dev/hidraw10
//
// Writes:
//   captures/trackpad.txt  per-action 0x40 medians (+ x/y/z min/max) and 0x42 median
//   captures/trackpad.bin  raw records [int64 ms][int32 n][n bytes]

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <array>
#include <algorithm>

#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/types.h>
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

constexpr int kHoldMs = 4000;   // total hold window
constexpr int kSampleMs = 1500; // steady-state window (last N ms)
constexpr int kMainBytes = 54;  // 0x42 payload length

struct Action {
  const char* label;
};

// Touch/press the indicated trackpad at the indicated position, then hold steady.
constexpr Action kActions[] = {
  { "L touch CENTER" },
  { "L touch TOP" },
  { "L touch BOTTOM" },
  { "L touch LEFT" },
  { "L touch RIGHT" },
  { "L press HARD center" },
  { "R touch CENTER" },
  { "R touch TOP" },
  { "R touch BOTTOM" },
  { "R touch LEFT" },
  { "R touch RIGHT" },
  { "R press HARD center" },
};

static int median(const std::vector<int>& v)
{
  if (v.empty())
    return 0;
  std::vector<int> s(v);
  std::sort(s.begin(), s.end());
  return s[s.size() / 2];
}

static void write_rec(FILE* f, long long t, const uint8_t* buf, ssize_t n)
{
  int32_t nn = static_cast<int32_t>(n);
  std::fwrite(&t, sizeof t, 1, f);
  std::fwrite(&nn, sizeof nn, 1, f);
  if (n > 0)
    std::fwrite(buf, 1, static_cast<size_t>(n), f);
}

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

  std::error_code ec;
  fs::create_directories("captures", ec);
  const char* txt_path = "captures/trackpad.txt";
  const char* bin_path = "captures/trackpad.bin";
  FILE* txt = std::fopen(txt_path, "w");
  FILE* raw = std::fopen(bin_path, "wb");
  if (txt == nullptr || raw == nullptr) {
    std::fprintf(stderr, "cannot open output files in captures/\n");
    return 1;
  }
  std::fprintf(txt, "# sc-trackpad results (median of last %d ms per action)\n", kSampleMs);
  std::fprintf(txt, "# device: %s\n", path.c_str());
  std::fprintf(txt, "# 0x40 = id,btn,x,y,z,extra ; 0x42 median shown for all 54 bytes\n");

  uint8_t report[512];
  pollfd pfd{};
  pfd.fd = fd;
  pfd.events = POLLIN;
  auto now_ms = [] {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               tclk::now().time_since_epoch()).count();
  };

  // Drain helper: reads available reports, writes them to the raw file.
  auto drain = [&](long long t) {
    for (;;) {
      ssize_t n = ::read(fd, report, sizeof(report));
      if (n <= 0)
        break;
      write_rec(raw, t, report, n);
    }
  };

  // Baseline: nothing touching either trackpad.
  std::printf("\nKeep both trackpads CLEAR (no fingers), hold 2s...\n");
  {
    auto t0 = now_ms();
    while (now_ms() - t0 < 2000) {
      if (poll(&pfd, 1, 50) > 0)
        drain(now_ms());
    }
  }

  for (const auto& act : kActions) {
    std::printf("\n=== %s : do it NOW, then HOLD STEADY for 4s ===\n", act.label);

    std::vector<long long> t40;
    std::vector<std::array<uint8_t, 6>> v40; // 0x40 samples
    std::vector<long long> t42;
    std::vector<std::array<uint8_t, kMainBytes>> v42; // 0x42 samples

    auto t0 = now_ms();
    while (now_ms() - t0 < kHoldMs) {
      if (poll(&pfd, 1, 50) <= 0)
        continue;
      long long t = now_ms();
      for (;;) {
        ssize_t n = ::read(fd, report, sizeof(report));
        if (n <= 0)
          break;
        write_rec(raw, t, report, n);
        if (n >= 6 && report[0] == 0x40) {
          std::array<uint8_t, 6> v{};
          std::memcpy(v.data(), report, 6);
          t40.push_back(t);
          v40.push_back(v);
        } else if (n >= kMainBytes && report[0] == 0x42) {
          std::array<uint8_t, kMainBytes> v{};
          std::memcpy(v.data(), report, kMainBytes);
          t42.push_back(t);
          v42.push_back(v);
        }
      }
    }

    // 0x40 summary over the last kSampleMs.
    long long cutoff = (t40.empty() ? 0 : t40.back()) - kSampleMs;
    const char* names[5] = { "btn", "x", "y", "z", "ex" };
    char line[512];
    std::snprintf(line, sizeof(line), "%-20s 0x40: ", act.label);
    bool first = true;
    for (int i = 1; i <= 5; i++) {
      std::vector<int> col;
      for (size_t s = 0; s < v40.size(); s++)
        if (t40[s] >= cutoff)
          col.push_back(v40[s][i]);
      int med = median(col);
      char seg[48];
      if (i >= 2 && i <= 4) { // x/y/z: show signed median + min/max
        int mn = 0, mx = 0;
        if (!col.empty()) {
          mn = *std::min_element(col.begin(), col.end());
          mx = *std::max_element(col.begin(), col.end());
        }
        std::snprintf(seg, sizeof(seg), "%s[%+d %d..%d] ", names[i - 1],
                      static_cast<int>(static_cast<int8_t>(med)), mn, mx);
      } else {
        std::snprintf(seg, sizeof(seg), "%s=%02x ", names[i - 1], med);
      }
      if (!first)
        std::strcat(line, " ");
      std::strcat(line, seg);
      first = false;
    }
    std::strcat(line, "(n40=");
    char tail[48];
    std::snprintf(tail, sizeof(tail), "%zu)", v40.size());
    std::strcat(line, tail);
    std::printf("%s\n", line);
    std::fprintf(txt, "%s\n", line);

    // 0x42 median over the last kSampleMs.
    long long cutoff42 = (t42.empty() ? 0 : t42.back()) - kSampleMs;
    char m42[512];
    std::snprintf(m42, sizeof(m42), "%-20s 0x42: ", act.label);
    char seg[16];
    for (int i = 0; i < kMainBytes; i++) {
      std::vector<int> col;
      for (size_t s = 0; s < v42.size(); s++)
        if (t42[s] >= cutoff42)
          col.push_back(v42[s][i]);
      std::snprintf(seg, sizeof(seg), "%02x", median(col));
      std::strcat(m42, seg);
    }
    std::snprintf(tail, sizeof(tail), " (n42=%zu)\n", v42.size());
    std::strcat(m42, tail);
    std::printf("%s", m42);
    std::fprintf(txt, "%s", m42);

    // release pause so the next action starts from rest
    auto rel = tclk::now() + std::chrono::milliseconds(1500);
    while (tclk::now() < rel) {
      if (poll(&pfd, 1, 50) > 0)
        drain(now_ms());
    }
  }

  std::fclose(txt);
  std::fclose(raw);
  std::printf("\nDone. Wrote %s and %s\n", txt_path, bin_path);
}

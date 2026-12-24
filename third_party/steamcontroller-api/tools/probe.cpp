// sc-probe: raw HID probe tool for the 2026 Steam Controller.
//
//   ./sc-probe                     auto-detect, dump descriptor, capture reports
//   ./sc-probe --device /dev/hidraw10
//   ./sc-probe --descriptor-only
//   ./sc-probe --save capture.bin  (raw reports appended to file)
//
// Usage: run this, then press/touch every input on the controller.
// Reports are printed as: <ms>  id=<report id>  <hex bytes>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <poll.h>

// HIDIOC_GRDESCR = _IOWR('H', 0x05, struct hid_report_descriptor) — defined by hand
// since linux/hidid.h is not installed.
struct hid_report_descriptor {
  uint16_t report_len;
  uint8_t* value;
};
constexpr long HIDIOC_GRDESCR = (3UL << 30) | (8UL << 16) | ('H' << 8) | 0x05;

namespace fs = std::filesystem;

// Find the /dev/hidrawN node for a HID device with vendor 0x28de, product 0x1302.
static std::string find_device()
{
  for (const auto& dev : fs::directory_iterator("/sys/bus/hid/devices")) {
    const std::string name = dev.path().filename().string(); // e.g. 0003:28DE:1302.0013
    if (name.rfind("0003:28DE:1302", 0) != 0)
      continue;
    // <dev>/hidraw/hidrawN is the raw node (the 'device' symlink is absent on
    // some kernels).
    for (const auto& h : fs::directory_iterator(dev.path() / "hidraw")) {
      const std::string node = h.path().filename().string();
      if (node.starts_with("hidraw"))
        return "/dev/" + node;
    }
  }
  return {};
}

// Fallback: the descriptor is world-readable in sysfs.
static bool load_descriptor_sysfs(std::vector<uint8_t>& buf)
{
  std::error_code ec;
  for (auto& dev : fs::directory_iterator("/sys/bus/hid/devices", ec)) {
    if (!dev.path().filename().string().starts_with("0003:28DE:1302"))
      continue;
    std::ifstream in(dev.path() / "report_descriptor", std::ios::binary);
    if (!in)
      continue;
    buf.assign(std::istreambuf_iterator<char>(in), {});
    if (!buf.empty())
      return true;
  }
  return false;
}

static bool dump_descriptor(int fd, std::string_view path)
{
  std::vector<uint8_t> buf(4096);

  hid_report_descriptor grdesc{};
  grdesc.report_len = static_cast<uint16_t>(buf.size());
  grdesc.value = buf.data();

  if (ioctl(fd, HIDIOC_GRDESCR, &grdesc) < 0) {
    std::fprintf(stderr, "HIDIOC_GRDESCR failed (%s); falling back to sysfs\n", strerror(errno));
    if (!load_descriptor_sysfs(buf))
      return false;
  } else {
    buf.resize(grdesc.report_len);
  }

  std::printf("Report descriptor (%zu bytes) for %.*s:\n", buf.size(), static_cast<int>(path.size()),
              path.data());
  for (size_t off = 0; off < buf.size(); off += 16) {
    std::printf("  %04zx: ", off);
    for (size_t i = 0; i < 16 && off + i < buf.size(); i++)
      std::printf("%02x ", buf[off + i]);
    std::printf("\n");
  }
  return true;
}

int main(int argc, char** argv)
{
  std::string path;
  bool descriptor_only = false;
  std::string save_path;

  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a == "--device" && i + 1 < argc)
      path = argv[++i];
    else if (a == "--descriptor-only")
      descriptor_only = true;
    else if (a == "--save" && i + 1 < argc)
      save_path = argv[++i];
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

  std::ofstream save(save_path, std::ios::binary);

  if (!dump_descriptor(fd, path))
    return 1;

  if (descriptor_only)
    return 0;

  std::printf("\nCapturing input reports (Ctrl+C to stop). Touch everything.\n\n");

  const auto t0 = std::chrono::steady_clock::now();
  uint8_t report[512];
  for (;;) {
    pollfd pfd{};
    pfd.fd = fd;
    pfd.events = POLLIN;
    if (poll(&pfd, 1, -1) <= 0)
      continue;
    ssize_t n = ::read(fd, report, sizeof(report));
    if (n <= 0)
      continue;
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    std::printf("%7lld  ", static_cast<long long>(ms));
    for (ssize_t i = 0; i < n; i++)
      std::printf("%02x ", report[i]);
    std::printf("\n");
    std::fflush(stdout);
    if (save.is_open()) {
      int64_t ms_le = ms;
      int32_t n_le = static_cast<int32_t>(n);
      save.write(reinterpret_cast<const char*>(&ms_le), sizeof(ms_le));
      save.write(reinterpret_cast<const char*>(&n_le), sizeof(n_le));
      save.write(reinterpret_cast<const char*>(report), static_cast<size_t>(n));
    }
  }
}

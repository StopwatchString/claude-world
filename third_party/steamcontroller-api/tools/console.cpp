// sc-console: MVP console app for the 2026 Steam Controller.
//
//   ./sc-console                     auto-detect
//   ./sc-console --device /dev/hidraw10
//
// Polls the controller every 4 ms and prints a line for every field that
// changed since the last poll. Exits cleanly on Ctrl+C.

#include <sc/sc.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

#include <csignal>

static std::atomic<bool> g_quit{false};

static void on_sigint(int)
{
  g_quit = true;
}

// Renders the full current state as a single in-place line (carriage return +
// clear-to-EOL) so the console updates on one scrolling line instead of emitting
// a new line per changed field.
static void render(const sc::State& s)
{
  std::string btns;
  for (uint8_t i = 0; i < static_cast<uint8_t>(sc::Button::Size); i++) {
    const sc::Button b = static_cast<sc::Button>(i);
    if (!sc::is_down(s, b))
      continue;
    if (!btns.empty())
      btns += " ";
    btns += sc::enum_to_string(b);
  }
  if (btns.empty())
    btns = "-";

  char line[512];
  std::snprintf(line, sizeof line,
                "\r\033[Kbtn=[%-24s] Lstk(% .2f,% .2f) Rstk(% .2f,% .2f) Lt=% .2f Rt=% .2f  "
                "Ltpd(% .2f,% .2f p=% .2f) Rtpd(% .2f,% .2f p=% .2f)",
                btns.c_str(), s.leftStick.x, s.leftStick.y, s.rightStick.x,
                s.rightStick.y, s.leftTrigger, s.rightTrigger, s.leftTrackpad.pos.x,
                s.leftTrackpad.pos.y, s.leftTrackpad.pressure, s.rightTrackpad.pos.x,
                s.rightTrackpad.pos.y, s.rightTrackpad.pressure);
  std::fwrite(line, 1, std::strlen(line), stdout);
  std::fflush(stdout);
}

int main(int argc, char** argv)
{
  const char* device_path = nullptr;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a == "--device" && i + 1 < argc)
      device_path = argv[++i];
    else {
      std::fprintf(stderr, "unknown arg: %s\n", a.c_str());
      return 1;
    }
  }

  const std::string device_arg = device_path != nullptr ? device_path : "";
  auto controller = sc::Controller::open(device_arg);
  if (!controller)
    return 1;
  std::printf("Using %s\n", controller->devicePath().data());

  std::signal(SIGINT, on_sigint);

  for (;;) {
    if (g_quit.load(std::memory_order_relaxed))
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(4));
    sc::State cur{};
    if (controller->poll(cur))
      render(cur);
  }

  std::printf("\ndone\n");
  return 0;
}

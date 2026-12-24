// sc-verify: per-button verification app for the 2026 Steam Controller.
//
//   ./sc-verify                     auto-detect
//   ./sc-verify --device /dev/hidraw10
//
// Renders a live checklist of all buttons; press each physical button and
// watch its entry tick. On Ctrl+C it prints a summary of which buttons were
// never seen.

#include <sc/sc.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <string>
#include <thread>

#include <csignal>

static std::atomic<bool> g_quit{false};

static void on_sigint(int)
{
  g_quit = true;
}

// Every app button now has a confirmed byte/bit; nothing is left unmapped.
static bool is_mapped(sc::Button)
{
  return true;
}

static void draw(const sc::State& state)
{
  std::printf("\033[2J\033[H");
  std::printf("Steam Controller button checklist — press each button, Ctrl+C to exit\n\n");

  const int cols = 3;
  const int width = 26;
  for (int i = 0; i < static_cast<int>(sc::Button::Size); i++) {
    const sc::Button b = static_cast<sc::Button>(i);
    char cell[128];
    if (!is_mapped(b))
      std::snprintf(cell, sizeof cell, "[%c] %-13s (unmapped)",
                    sc::is_down(state, b) ? 'x' : ' ', sc::enum_to_string(b).data());
    else
      std::snprintf(cell, sizeof cell, "[%c] %-13s",
                    sc::is_down(state, b) ? 'x' : ' ', sc::enum_to_string(b).data());
    std::printf("%-*s", width, cell);
    if ((i + 1) % cols == 0 || i == static_cast<int>(sc::Button::Size) - 1)
      std::printf("\n");
  }

  std::printf("\ncurrently down: ");
  bool any = false;
  for (int i = 0; i < static_cast<int>(sc::Button::Size); i++) {
    const sc::Button b = static_cast<sc::Button>(i);
    if (sc::is_down(state, b)) {
      if (any)
        std::printf(", ");
      std::printf("%s", sc::enum_to_string(b).data());
      any = true;
    }
  }
  if (!any)
    std::printf("-");
  std::printf("\n");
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

  const size_t count = static_cast<size_t>(sc::Button::Size);
  bool seen[count] = {};
  sc::State cur{};

  for (;;) {
    if (g_quit.load(std::memory_order_relaxed))
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(4));
    if (controller->poll(cur)) {
      for (size_t i = 0; i < count; i++)
        if (sc::is_down(cur, static_cast<sc::Button>(i)))
          seen[i] = true;
      draw(cur);
    }
  }

  // Summary: how many of the confirmed-mapped buttons were observed.
  int observed = 0;
  int mapped = 0;
  for (size_t i = 0; i < count; i++) {
    const sc::Button b = static_cast<sc::Button>(i);
    if (!is_mapped(b))
      continue;
    mapped++;
    if (seen[i])
      observed++;
  }
  std::printf("\nSummary: %d of %d mapped buttons observed\n", observed, mapped);
  for (size_t i = 0; i < count; i++) {
    const sc::Button b = static_cast<sc::Button>(i);
    if (is_mapped(b) && !seen[i])
      std::printf("  never seen: %s\n", sc::enum_to_string(b).data());
  }
  return 0;
}

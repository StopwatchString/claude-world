// sc::platform macOS backend: IOKit HID (IOHIDManager / IOHIDDevice).
//
// Device IDs are "iokit:<registry entry id in hex>"; each HID interface of the
// wireless Puck is its own IOHIDDevice, so enumerate() returns one ID per
// interface just like the Linux backend returns one /dev/hidrawN per
// interface. IOKit delivers input reports through a callback, so each open
// device runs on its own serial dispatch queue and the callback pushes reports
// into a fixed-size ring that read() drains without blocking. A Handle's value
// is the index of the device's slot in a small fixed table.

#include "platform.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <format>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/hid/IOHIDKeys.h>
#include <IOKit/hid/IOHIDManager.h>
#include <dispatch/dispatch.h>

namespace sc::platform {

namespace {

constexpr int32_t kValveVendorId = 0x28DE;
constexpr int32_t kWiredProductId = 0x1302;    // wired
constexpr int32_t kWirelessProductId = 0x1304; // Puck
constexpr std::string_view kIdPrefix = "iokit:";

constexpr size_t kReportCap = 64; // reports are <= 63 bytes + id
constexpr size_t kRingSize = 64;  // ~256 ms of 0x42 at 250 Hz
constexpr size_t kMaxOpen = 8;    // Puck exposes 5 interfaces

// @brief One buffered input report.
struct Report {
  std::array<uint8_t, kReportCap> data;
  size_t size;
};

// @brief State of one opened device. Lives at a fixed address (heap, owned
//        by g_slots) because IOKit and the dispatch queue hold raw pointers
//        to it until the cancel handler runs.
struct Slot {
  IOHIDDeviceRef device;
  dispatch_queue_t queue;
  dispatch_semaphore_t cancelled;
  std::array<uint8_t, kReportCap> input_buffer; // written by IOKit
  std::mutex ring_mutex;
  std::array<Report, kRingSize> ring;
  size_t ring_head; // next slot to read
  size_t ring_count;
};

std::mutex g_slots_mutex;
std::array<std::unique_ptr<Slot>, kMaxOpen> g_slots;

// @brief Reads an integer property of a HID device.
std::optional<int32_t> int_property(IOHIDDeviceRef device, CFStringRef key)
{
  assert(device != nullptr);
  const CFTypeRef ref = IOHIDDeviceGetProperty(device, key);
  if (ref == nullptr || CFGetTypeID(ref) != CFNumberGetTypeID())
    return std::nullopt;
  int32_t value = 0;
  if (!CFNumberGetValue(static_cast<CFNumberRef>(ref), kCFNumberSInt32Type, &value))
    return std::nullopt;
  return value;
}

// @brief Formats a device's IORegistry entry ID as a platform device ID.
std::optional<std::string> device_id(IOHIDDeviceRef device)
{
  assert(device != nullptr);
  const io_service_t service = IOHIDDeviceGetService(device);
  if (service == MACH_PORT_NULL)
    return std::nullopt;
  uint64_t entry_id = 0;
  if (IORegistryEntryGetRegistryEntryID(service, &entry_id) != KERN_SUCCESS)
    return std::nullopt;
  return std::format("{}{:x}", kIdPrefix, entry_id);
}

// @brief Parses a platform device ID back into an IORegistry entry ID.
std::optional<uint64_t> parse_id(const std::string& id)
{
  if (!std::string_view(id).starts_with(kIdPrefix))
    return std::nullopt;
  const std::string hex = id.substr(kIdPrefix.size());
  uint64_t entry_id = 0;
  if (hex.empty() || std::sscanf(hex.c_str(), "%" SCNx64, &entry_id) != 1)
    return std::nullopt;
  return entry_id;
}

// @brief IOKit input-report callback; runs on the slot's dispatch queue and
//        appends the report to the slot's ring, dropping the oldest report
//        when full. The report buffer starts with the report ID byte.
void on_input_report(void* context, IOReturn result, void* /*sender*/,
                     IOHIDReportType /*type*/, uint32_t /*report_id*/,
                     uint8_t* report, CFIndex report_length)
{
  assert(context != nullptr);
  if (result != kIOReturnSuccess || report_length <= 0)
    return;
  Slot& slot = *static_cast<Slot*>(context);
  const size_t n = std::min(static_cast<size_t>(report_length), kReportCap);

  const std::lock_guard<std::mutex> lock(slot.ring_mutex);
  if (slot.ring_count == kRingSize) {
    slot.ring_head = (slot.ring_head + 1) % kRingSize;
    --slot.ring_count;
  }
  Report& dst = slot.ring[(slot.ring_head + slot.ring_count) % kRingSize];
  std::memcpy(dst.data.data(), report, n);
  dst.size = n;
  ++slot.ring_count;
}

// @brief Returns the slot for a handle, or nullptr if it is not open.
//        Touches g_slots.
Slot* find_slot_g(const Handle& h)
{
  if (h.value < 0 || static_cast<size_t>(h.value) >= kMaxOpen)
    return nullptr;
  const std::lock_guard<std::mutex> lock(g_slots_mutex);
  return g_slots[static_cast<size_t>(h.value)].get();
}

} // namespace

std::vector<std::string> enumerate()
{
  std::vector<std::string> ids;
  ids.reserve(4);

  const IOHIDManagerRef manager =
      IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
  if (manager == nullptr)
    return ids;

  // Match on vendor only and filter product IDs below: simpler than building
  // a CFArray of two matching dictionaries.
  const CFMutableDictionaryRef match = CFDictionaryCreateMutable(
      kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
      &kCFTypeDictionaryValueCallBacks);
  const CFNumberRef vendor =
      CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &kValveVendorId);
  CFDictionarySetValue(match, CFSTR(kIOHIDVendorIDKey), vendor);
  CFRelease(vendor);
  IOHIDManagerSetDeviceMatching(manager, match);
  CFRelease(match);

  const CFSetRef devices = IOHIDManagerCopyDevices(manager);
  if (devices != nullptr) {
    const CFIndex count = CFSetGetCount(devices);
    std::vector<const void*> refs(static_cast<size_t>(count));
    CFSetGetValues(devices, refs.data());
    for (const void* ref : refs) {
      IOHIDDeviceRef device = static_cast<IOHIDDeviceRef>(const_cast<void*>(ref));
      const std::optional<int32_t> product =
          int_property(device, CFSTR(kIOHIDProductIDKey));
      if (!product || (*product != kWiredProductId && *product != kWirelessProductId))
        continue;
      const std::optional<std::string> id = device_id(device);
      if (id)
        ids.push_back(*id);
    }
    CFRelease(devices);
  }

  CFRelease(manager);
  return ids;
}

namespace {

// @brief Opens device `id` and starts its input queue; prints a diagnostic
//        to stderr on failure unless `quiet`. Touches g_slots.
std::optional<Handle> open_g(const std::string& id, const bool quiet)
{
  const std::optional<uint64_t> entry_id = parse_id(id);
  if (!entry_id) {
    if (!quiet)
      std::cerr << std::format("sc: failed to open {}: not an IOKit device ID "
                             "(expected {}<hex>)\n", id, kIdPrefix);
    return std::nullopt;
  }

  const io_service_t service = IOServiceGetMatchingService(
      kIOMainPortDefault, IORegistryEntryIDMatching(*entry_id));
  if (service == MACH_PORT_NULL) {
    if (!quiet)
      std::cerr << std::format("sc: failed to open {}: device not found\n", id);
    return std::nullopt;
  }
  const IOHIDDeviceRef device = IOHIDDeviceCreate(kCFAllocatorDefault, service);
  IOObjectRelease(service);
  if (device == nullptr) {
    if (!quiet)
      std::cerr << std::format("sc: failed to open {}: IOHIDDeviceCreate failed\n", id);
    return std::nullopt;
  }

  const IOReturn rc = IOHIDDeviceOpen(device, kIOHIDOptionsTypeNone);
  if (rc != kIOReturnSuccess) {
    if (!quiet)
      std::cerr << std::format("sc: failed to open {}: IOHIDDeviceOpen error 0x{:08x}{}\n",
                             id, static_cast<uint32_t>(rc),
                             rc == kIOReturnNotPermitted
                                 ? " (grant Input Monitoring in System Settings > "
                                   "Privacy & Security)"
                                 : "");
    CFRelease(device);
    return std::nullopt;
  }

  int32_t index = -1;
  Slot* slot = nullptr;
  {
    const std::lock_guard<std::mutex> lock(g_slots_mutex);
    for (size_t i = 0; i < kMaxOpen; ++i) {
      if (!g_slots[i]) {
        g_slots[i] = std::make_unique<Slot>();
        index = static_cast<int32_t>(i);
        slot = g_slots[i].get();
        break;
      }
    }
  }
  if (slot == nullptr) {
    if (!quiet)
      std::cerr << std::format("sc: failed to open {}: too many open devices\n", id);
    IOHIDDeviceClose(device, kIOHIDOptionsTypeNone);
    CFRelease(device);
    return std::nullopt;
  }

  slot->device = device;
  slot->queue = dispatch_queue_create("sc.platform.hid", DISPATCH_QUEUE_SERIAL);
  slot->cancelled = dispatch_semaphore_create(0);
  slot->ring_head = 0;
  slot->ring_count = 0;

  IOHIDDeviceRegisterInputReportCallback(
      device, slot->input_buffer.data(),
      static_cast<CFIndex>(slot->input_buffer.size()), on_input_report, slot);
  IOHIDDeviceSetDispatchQueue(device, slot->queue);
  const dispatch_semaphore_t cancelled = slot->cancelled;
  IOHIDDeviceSetCancelHandler(device, ^{
    dispatch_semaphore_signal(cancelled);
  });
  IOHIDDeviceActivate(device);

  return Handle{index};
}

} // namespace

std::optional<Handle> open(const std::string& id)
{
  return open_g(id, false);
}

bool isActiveInput(const std::string& id)
{
  std::optional<Handle> h = open_g(id, true);
  if (!h)
    return false;
  uint8_t buf[kReportCap];
  bool active = false;
  const std::chrono::steady_clock::time_point end =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
  while (!active && std::chrono::steady_clock::now() < end) {
    const int32_t n = read(*h, buf, sizeof(buf));
    if (n > 0 && buf[0] == 0x42)
      active = true;
    else if (n <= 0)
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  close(*h);
  return active;
}

int32_t read(Handle& h, uint8_t* buf, size_t cap)
{
  assert(buf != nullptr);
  Slot* slot = find_slot_g(h);
  if (slot == nullptr)
    return -1;
  const std::lock_guard<std::mutex> lock(slot->ring_mutex);
  if (slot->ring_count == 0)
    return 0;
  const Report& src = slot->ring[slot->ring_head];
  const size_t n = std::min(src.size, cap);
  std::memcpy(buf, src.data.data(), n);
  slot->ring_head = (slot->ring_head + 1) % kRingSize;
  --slot->ring_count;
  return static_cast<int32_t>(n);
}

int32_t write(Handle& h, const uint8_t* buf, size_t n)
{
  assert(buf != nullptr);
  Slot* slot = find_slot_g(h);
  if (slot == nullptr || n == 0)
    return -1;
  // IOKit takes the report ID separately but, for numbered reports, still
  // expects it as the first byte of the data.
  const IOReturn rc = IOHIDDeviceSetReport(slot->device, kIOHIDReportTypeOutput,
                                           buf[0], buf, static_cast<CFIndex>(n));
  return rc == kIOReturnSuccess ? static_cast<int32_t>(n) : -1;
}

void close(Handle& h)
{
  Slot* slot = find_slot_g(h);
  h.value = -1;
  if (slot == nullptr)
    return;

  // Cancel stops callbacks; wait for the cancel handler so no callback can
  // still be touching the slot when it is freed.
  IOHIDDeviceCancel(slot->device);
  dispatch_semaphore_wait(slot->cancelled, DISPATCH_TIME_FOREVER);
  IOHIDDeviceClose(slot->device, kIOHIDOptionsTypeNone);
  CFRelease(slot->device);
  dispatch_release(slot->queue);
  dispatch_release(slot->cancelled);

  const std::lock_guard<std::mutex> lock(g_slots_mutex);
  for (std::unique_ptr<Slot>& owned : g_slots)
    if (owned.get() == slot)
      owned.reset();
}

} // namespace sc::platform

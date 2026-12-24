#ifndef CLAUDE_WORLD_APP_DAY_MAPS_H
#define CLAUDE_WORLD_APP_DAY_MAPS_H

#include "render/renderer.h"
#include "render/world_map.h"

#include <atomic>
#include <cstdint>
#include <optional>
#include <thread>

namespace app {

/// @brief Which of the monthly surface maps: 1 = January.
struct DayMapKey {
    uint32_t month;
    bool hires; ///< the 21600x10800 version
};

/// @brief True if this machine can show the high-resolution maps: they are
///        there, and there is memory to decode them (about 1.5 GB).
[[nodiscard]] bool hires_day_maps_usable();

/// @brief Reads and decodes a map. Takes up to a few seconds.
[[nodiscard]] std::optional<render::WorldMap> load_day_map(const DayMapKey& key, bool compress);

/// @brief Keeps the renderer showing the wanted month's surface: the small
///        map as soon as possible, then the sharp one. Decodes on another
///        thread, one map at a time.
class DayMaps final {
public:
    /// @param shown What the renderer shows already.
    explicit DayMaps(const DayMapKey& shown);
    ~DayMaps();

    DayMaps(const DayMaps& other) = delete;
    DayMaps& operator=(const DayMaps& other) = delete;

    DayMaps(DayMaps&& other) = delete;
    DayMaps& operator=(DayMaps&& other) = delete;

    /// @brief Call once per frame.
    /// @return True if the picture may have changed.
    [[nodiscard]] bool update(render::Renderer& renderer, uint32_t month);

private:
    bool m_hires_usable;
    DayMapKey m_current; ///< on the GPU, or on its way there
    DayMapKey m_failed = {.month = 0, .hires = false};
    DayMapKey m_loading = {.month = 0, .hires = false};
    std::thread m_thread;
    std::atomic<bool> m_done{false};
    std::optional<render::WorldMap> m_result; ///< written by m_thread before m_done
};

} // namespace app

#endif // CLAUDE_WORLD_APP_DAY_MAPS_H

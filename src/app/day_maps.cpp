#include "app/day_maps.h"

#include "assets/assets.h"

#include <SDL3/SDL.h>

#include <format>
#include <string>
#include <utility>

namespace app {

namespace {

constexpr int32_t kHiresMemoryMb = 7000; ///< system memory needed for the sharp maps

std::string map_name(const DayMapKey& key)
{
    return std::format("earth_day_{:02d}{}.jpg", key.month, key.hires ? "_hires" : "");
}

bool same(const DayMapKey& a, const DayMapKey& b)
{
    return a.month == b.month && a.hires == b.hires;
}

} // namespace

bool hires_day_maps_usable()
{
    return SDL_GetSystemRAM() >= kHiresMemoryMb && assets::exists(map_name({.month = 1, .hires = true}));
}

std::optional<render::WorldMap> load_day_map(const DayMapKey& key, const bool compress)
{
    const std::string name = map_name(key);
    const std::optional<assets::Blob> file = assets::load(name);
    return file ? render::make_color_map(name, file->bytes(), compress) : std::nullopt;
}

DayMaps::DayMaps(const DayMapKey& shown) : m_hires_usable(hires_day_maps_usable()), m_current(shown) {}

DayMaps::~DayMaps()
{
    if (m_thread.joinable())
        m_thread.join();
}

bool DayMaps::update(render::Renderer& renderer, const uint32_t month)
{
    bool changed = renderer.streaming();
    if (m_done.exchange(false)) {
        m_thread.join();
        // By now another month may be wanted.
        const bool wanted = m_loading.month == month && !(m_current.month == month && m_current.hires);
        if (!m_result) {
            m_failed = m_loading;
        } else if (wanted) {
            if (m_loading.hires)
                renderer.stream_day_map(std::move(*m_result));
            else if (!renderer.set_day_map(std::move(*m_result)))
                m_failed = m_loading;
            m_current = m_loading;
            changed = true;
        }
        m_result.reset();
    }
    if (m_thread.joinable() || (m_current.month == month && (m_current.hires || !m_hires_usable)))
        return changed;
    const DayMapKey next{.month = month, .hires = m_current.month == month};
    if (same(next, m_failed))
        return changed;
    m_loading = next;
    m_thread = std::thread([this, compress = renderer.compressed_maps()]() {
        m_result = load_day_map(m_loading, compress);
        m_done = true;
    });
    return changed;
}

} // namespace app

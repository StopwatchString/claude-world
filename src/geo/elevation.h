#ifndef WORLD_RENDERER_GEO_ELEVATION_H
#define WORLD_RENDERER_GEO_ELEVATION_H

#include "geo/geo.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace geo {

/// @brief Bounds on the ground within a region.
struct CellBounds {
    float max_height_m;
    float max_slope; ///< rise over run (m/m), from neighbouring samples
};

/// @brief A global ground-height grid (metres), sampled on a regular
///        lat/long lattice: column i is longitude -180 + i * 360 / width
///        (the +180 column is the same as -180 and is not stored), row j is
///        latitude 90 - j * 180 / (height - 1). Heights below sea level are
///        clamped to 0, since the renderer's "ground" over the oceans is the
///        sea surface.
class ElevationMap final {
public:
    /// @brief Loads NOAA ETOPO1 (grid-registered, 21601 x 10801 little-endian
    ///        int16, e.g. etopo1_ice_g_i2.bin).
    /// @return nullopt (with a message on stderr) if the file is missing or
    ///         has the wrong size.
    [[nodiscard]] static std::optional<ElevationMap> load_etopo1(const std::string& path);

    /// @brief Builds a map from samples laid out as described above.
    /// @return nullopt if the sizes do not match or are too small.
    [[nodiscard]] static std::optional<ElevationMap> from_samples(uint32_t width, uint32_t height,
                                                                  const std::vector<int16_t>& samples_m);

    ~ElevationMap();

    ElevationMap(const ElevationMap& other) = delete;
    ElevationMap& operator=(const ElevationMap& other) = delete;

    ElevationMap(ElevationMap&& other) noexcept;
    ElevationMap& operator=(ElevationMap&& other) noexcept;

    /// @brief Bilinearly interpolated ground height (metres, >= 0).
    [[nodiscard]] double height_m(const LatLon& position) const;

    /// @brief Highest sample (metres).
    [[nodiscard]] int16_t max_height_m() const;

    [[nodiscard]] uint32_t width() const;
    [[nodiscard]] uint32_t height() const;

    /// @brief Per 1-degree cell (360 x 180, row 0 = 90..89 N, column 0 =
    ///        180..179 W): the highest ground and steepest slope, dilated by
    ///        one cell so they bound the ground within one cell width of
    ///        anywhere in the cell. Used to take long safe ray-march steps.
    [[nodiscard]] std::vector<CellBounds> coarse_bounds() const;

    /// @brief Row-major samples, row 0 at the north pole.
    [[nodiscard]] const std::vector<int16_t>& samples() const;

private:
    ElevationMap(); ///< only the factories build an ElevationMap

    uint32_t m_width = 0;
    uint32_t m_height = 0;
    int16_t m_max = 0;
    std::vector<int16_t> m_samples;
};

} // namespace geo

#endif // WORLD_RENDERER_GEO_ELEVATION_H

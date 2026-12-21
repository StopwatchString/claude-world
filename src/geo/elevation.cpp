#include "geo/elevation.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <format>
#include <iostream>
#include <memory>

namespace geo {

namespace {

constexpr uint32_t kEtopo1Width = 21601; ///< includes the duplicate +180 column
constexpr uint32_t kEtopo1Height = 10801;

/// @brief Closes a FILE* on scope exit.
struct FileCloser {
    void operator()(std::FILE* f) const { std::fclose(f); }
};

} // namespace

ElevationMap::ElevationMap() = default;
ElevationMap::~ElevationMap() = default;
ElevationMap::ElevationMap(ElevationMap&& other) noexcept = default;

ElevationMap& ElevationMap::operator=(ElevationMap&& other) noexcept
{
    if (this != &other) {
        m_width = other.m_width;
        m_height = other.m_height;
        m_max = other.m_max;
        m_samples = std::move(other.m_samples);
    }
    return *this;
}

std::optional<ElevationMap> ElevationMap::load_etopo1(const std::string& path)
{
    const std::unique_ptr<std::FILE, FileCloser> file(std::fopen(path.c_str(), "rb"));
    if (!file) {
        std::cerr << std::format("elevation: cannot open {}\n", path);
        return std::nullopt;
    }
    std::vector<int16_t> row(kEtopo1Width);
    std::vector<int16_t> samples;
    samples.resize(static_cast<size_t>(kEtopo1Width - 1) * kEtopo1Height);
    for (uint32_t j = 0; j < kEtopo1Height; ++j) {
        if (std::fread(row.data(), sizeof(int16_t), kEtopo1Width, file.get()) != kEtopo1Width) {
            std::cerr << std::format("elevation: {} is not a {}x{} int16 grid\n", path, kEtopo1Width,
                                     kEtopo1Height);
            return std::nullopt;
        }
        // Little-endian on disk, as on every Mac this runs on.
        std::copy(row.begin(), row.end() - 1, samples.begin() + static_cast<ptrdiff_t>(j) * (kEtopo1Width - 1));
    }
    if (std::fgetc(file.get()) != EOF) {
        std::cerr << std::format("elevation: {} is larger than a {}x{} int16 grid\n", path, kEtopo1Width,
                                 kEtopo1Height);
        return std::nullopt;
    }
    return from_samples(kEtopo1Width - 1, kEtopo1Height, samples);
}

std::optional<ElevationMap> ElevationMap::from_samples(const uint32_t width, const uint32_t height,
                                                       const std::vector<int16_t>& samples_m)
{
    if (width < 2 || height < 2 || samples_m.size() != static_cast<size_t>(width) * height)
        return std::nullopt;
    ElevationMap map;
    map.m_width = width;
    map.m_height = height;
    map.m_samples.resize(samples_m.size());
    for (size_t i = 0; i < samples_m.size(); ++i) {
        map.m_samples[i] = std::max<int16_t>(samples_m[i], 0);
        map.m_max = std::max(map.m_max, map.m_samples[i]);
    }
    return map;
}

double ElevationMap::height_m(const LatLon& position) const
{
    const double x = (wrap_longitude(position.lon_deg) + 180.0) * static_cast<double>(m_width) / 360.0;
    const double y = (90.0 - std::clamp(position.lat_deg, -90.0, 90.0)) * static_cast<double>(m_height - 1) / 180.0;
    const double fx = std::floor(x);
    const double fy = std::min(std::floor(y), static_cast<double>(m_height - 2));
    const double ax = x - fx;
    const double ay = y - fy;
    const uint32_t x0 = static_cast<uint32_t>(fx) % m_width;
    const uint32_t x1 = (x0 + 1) % m_width; // wraps across the 180 meridian
    const uint32_t y0 = static_cast<uint32_t>(fy);
    const uint32_t y1 = y0 + 1;
    const auto at = [this](const uint32_t col, const uint32_t row) {
        return static_cast<double>(m_samples[static_cast<size_t>(row) * m_width + col]);
    };
    const double top = at(x0, y0) * (1.0 - ax) + at(x1, y0) * ax;
    const double bottom = at(x0, y1) * (1.0 - ax) + at(x1, y1) * ax;
    return top * (1.0 - ay) + bottom * ay;
}

std::vector<CellBounds> ElevationMap::coarse_bounds() const
{
    constexpr uint32_t kCols = 360;
    constexpr uint32_t kRows = 180;
    const double spacing_m = 2.0 * kPi * 6371000.0 / static_cast<double>(m_width);
    std::vector<CellBounds> cells(static_cast<size_t>(kCols) * kRows, CellBounds{0.0f, 0.0f});
    for (uint32_t row = 0; row < m_height; ++row) {
        const double lat_from_north = static_cast<double>(row) * 180.0 / static_cast<double>(m_height - 1);
        const double dx_m = spacing_m * std::max(std::cos(to_radians(90.0 - lat_from_north)), 0.05);
        // Samples on a boundary row/column belong to both neighbouring cells.
        const uint32_t j0 = std::min(static_cast<uint32_t>(std::max(std::ceil(lat_from_north) - 1.0, 0.0)), kRows - 1);
        const uint32_t j1 = std::min(static_cast<uint32_t>(std::floor(lat_from_north)), kRows - 1);
        for (uint32_t col = 0; col < m_width; ++col) {
            const size_t at = static_cast<size_t>(row) * m_width + col;
            const double h = m_samples[at];
            const double east = m_samples[static_cast<size_t>(row) * m_width + (col + 1) % m_width];
            const double south = row + 1 < m_height ? m_samples[at + m_width] : h;
            const double gx = std::fabs(east - h) / dx_m;
            const double gy = std::fabs(south - h) / spacing_m;
            const float slope = static_cast<float>(std::sqrt(gx * gx + gy * gy));
            const double lon_from_west = static_cast<double>(col) * 360.0 / static_cast<double>(m_width);
            const uint32_t i1 = static_cast<uint32_t>(std::floor(lon_from_west)) % kCols;
            const uint32_t i0 = (col * 360) % m_width == 0 ? (i1 + kCols - 1) % kCols : i1;
            for (const uint32_t j : {j0, j1})
                for (const uint32_t i : {i0, i1}) {
                    CellBounds& cell = cells[static_cast<size_t>(j) * kCols + i];
                    cell.max_height_m = std::max(cell.max_height_m, static_cast<float>(h));
                    cell.max_slope = std::max(cell.max_slope, slope);
                }
        }
    }
    std::vector<CellBounds> dilated(cells.size(), CellBounds{0.0f, 0.0f});
    for (uint32_t j = 0; j < kRows; ++j)
        for (uint32_t i = 0; i < kCols; ++i) {
            CellBounds best{0.0f, 0.0f};
            for (int32_t dj = -1; dj <= 1; ++dj)
                for (int32_t di = -1; di <= 1; ++di) {
                    const int32_t jj = std::clamp(static_cast<int32_t>(j) + dj, 0, static_cast<int32_t>(kRows) - 1);
                    const uint32_t ii = (i + kCols + static_cast<uint32_t>(di + 360)) % kCols;
                    const CellBounds& c = cells[static_cast<size_t>(jj) * kCols + ii];
                    best.max_height_m = std::max(best.max_height_m, c.max_height_m);
                    best.max_slope = std::max(best.max_slope, c.max_slope);
                }
            dilated[static_cast<size_t>(j) * kCols + i] = best;
        }
    return dilated;
}

int16_t ElevationMap::max_height_m() const
{
    return m_max;
}

uint32_t ElevationMap::width() const
{
    return m_width;
}

uint32_t ElevationMap::height() const
{
    return m_height;
}

const std::vector<int16_t>& ElevationMap::samples() const
{
    return m_samples;
}

} // namespace geo

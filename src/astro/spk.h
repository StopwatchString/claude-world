#ifndef WORLD_RENDERER_ASTRO_SPK_H
#define WORLD_RENDERER_ASTRO_SPK_H

#include <simd/simd.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace astro {

/// @brief NAIF body IDs used with the JPL planetary ephemerides.
namespace naif {
constexpr int32_t kSolarSystemBarycenter = 0;
constexpr int32_t kEarthMoonBarycenter = 3;
constexpr int32_t kSun = 10;
constexpr int32_t kMoon = 301;
constexpr int32_t kEarth = 399;
} // namespace naif

/// @brief Reader for JPL SPK ephemeris files (NAIF DAF container, segment
///        type 2: Chebyshev position polynomials), such as DE440s.
///
/// Positions are in km in the ICRF (J2000 equatorial) frame; time is TDB
/// seconds past J2000. Only segments of type 2 are indexed, which covers the
/// JPL DE planetary files. Formats follow the NAIF "DAF Required Reading" and
/// "SPK Required Reading" documents.
class SpkFile final {
public:
    /// @brief Loads and indexes an SPK file.
    /// @return nullopt (with a message on stderr) if the file is missing or
    ///         not a little-endian DAF/SPK file.
    [[nodiscard]] static std::optional<SpkFile> open(const std::string& path);

    ~SpkFile();

    SpkFile(const SpkFile& other) = delete;
    SpkFile& operator=(const SpkFile& other) = delete;

    SpkFile(SpkFile&& other) noexcept;
    SpkFile& operator=(SpkFile&& other) noexcept;

    /// @brief Position of `target` relative to `center` from a single segment
    ///        that links them directly (e.g. Moon wrt Earth-Moon barycenter).
    /// @param et TDB seconds past J2000.
    /// @return km in ICRF, or nullopt if no segment covers the pair at `et`.
    [[nodiscard]] std::optional<simd_double3> position(int32_t target, int32_t center, double et) const;

    /// @brief Position of `target` relative to the solar system barycenter,
    ///        following the chain of segments (e.g. 399 -> 3 -> 0).
    [[nodiscard]] std::optional<simd_double3> barycentric(int32_t target, double et) const;

private:
    /// @brief One type-2 segment: Chebyshev records of fixed length.
    struct Segment {
        int32_t target;
        int32_t center;
        double start_et;
        double end_et;
        size_t data_begin; ///< index into m_words of the first record
        double init;       ///< start of the first record interval
        double interval;   ///< record interval length, seconds
        size_t record_size;
        size_t record_count;
    };

    SpkFile();

    /// @brief Evaluates one segment at `et` (which must be inside it).
    [[nodiscard]] simd_double3 evaluate(const Segment& segment, double et) const;

    std::vector<double> m_words; ///< the whole file as 8-byte words
    std::vector<Segment> m_segments;
};

} // namespace astro

#endif // WORLD_RENDERER_ASTRO_SPK_H

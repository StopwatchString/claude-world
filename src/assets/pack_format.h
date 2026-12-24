#ifndef CLAUDE_WORLD_ASSETS_PACK_FORMAT_H
#define CLAUDE_WORLD_ASSETS_PACK_FORMAT_H

#include <cstdint>

// The data pack that tools/pack_assets.cpp writes and bundled executables
// contain: PackHeader, PackEntry[count], then the entries' bytes. All values
// are little-endian.

namespace assets {

constexpr char kPackMagic[8] = {'C', 'W', 'P', 'A', 'C', 'K', '0', '1'};
constexpr uint32_t kEtopoWidth = 21600;   ///< the duplicate +180 column is not stored
constexpr uint32_t kEtopoHeight = 10801;
constexpr uint32_t kHeightBandRows = 256; ///< rows compressed together

/// @brief How an entry's bytes are stored.
enum class Codec : uint32_t {
    Unset = 0,
    Raw,
    Zstd,
    /// Heights (int16 metres, sea clamped to 0), in bands of kHeightBandRows
    /// rows: a uint32 compressed size per band, then the bands. A band is
    /// zstd over the residuals of the "median edge detector" predictor,
    /// zigzag coded, all low bytes first and then all high bytes.
    Heights,
    Size,
};

struct PackHeader {
    char magic[8];
    uint32_t count;
    uint32_t reserved;
};

struct PackEntry {
    char name[48]; ///< NUL-terminated
    uint64_t offset; ///< from the start of the pack
    uint64_t stored_size;
    uint64_t size; ///< when unpacked
    Codec codec;
    uint32_t reserved;
};

/// @brief Predicts a height from its west (a), north (b) and north-west (c)
///        neighbours in the same band.
constexpr int32_t predict_height(const int32_t a, const int32_t b, const int32_t c)
{
    const int32_t lo = a < b ? a : b;
    const int32_t hi = a < b ? b : a;
    return c >= hi ? lo : c <= lo ? hi : a + b - c;
}

} // namespace assets

#endif // CLAUDE_WORLD_ASSETS_PACK_FORMAT_H

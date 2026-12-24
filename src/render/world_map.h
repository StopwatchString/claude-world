#ifndef CLAUDE_WORLD_RENDER_WORLD_MAP_H
#define CLAUDE_WORLD_RENDER_WORLD_MAP_H

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace render {

// World maps as GPU texture arrays. Images wider than the GPU's 16384 texel
// limit are cut into equal vertical slices (west to east), one per array
// layer; narrower ones become a single layer. Slices overlap: each repeats a
// margin of its neighbours' columns (wrapping around the 180 meridian) so that
// filtering is seamless where they meet. The shader derives the margin from
// the 2:1 shape of the map (`slice_core`).
//
// Everything here runs on the CPU only, so it can be done on any thread.

/// @brief How a map's texels are stored.
enum class MapFormat : int8_t {
    Unset = 0,
    Bc7Srgb,   ///< compressed color, 1 byte per texel
    Rgba8Srgb,
    R16Snorm,  ///< metres / 32767
    R32Float,  ///< the same values, for GPUs without filterable R16Snorm
    Size,
};

/// @brief One mip level of one slice.
struct MapImage {
    uint32_t layer;
    uint32_t level;
    uint32_t width;
    uint32_t height;
    std::vector<uint8_t> bytes; ///< tightly packed rows (of blocks)
};

/// @brief A map ready to upload.
struct WorldMap {
    MapFormat format;
    uint32_t width; ///< of a slice, with its margins
    uint32_t height;
    uint32_t layers;
    uint32_t levels;
    std::vector<MapImage> images;
};

/// @brief Decodes a 2:1 equirectangular JPEG and builds its mip levels.
/// @param compress Use Bc7Srgb rather than Rgba8Srgb.
/// @return nullopt (with a message on stderr) if it cannot be decoded.
[[nodiscard]] std::optional<WorldMap> make_color_map(std::string_view name, std::span<const uint8_t> jpeg,
                                                     bool compress);

/// @brief Builds the mip levels of a grid of heights (metres), where texel
///        (i, j) is the grid sample itself, not a cell centre.
/// @param format R16Snorm or R32Float.
[[nodiscard]] WorldMap make_height_map(uint32_t width, uint32_t height, std::span<const int16_t> samples,
                                       MapFormat format);

/// @brief Compresses a 4x4 block of RGB texels (alpha is ignored) as BC7 mode 6.
/// @param rgba 16 texels of 4 bytes, row by row.
/// @param out 16 bytes.
void encode_bc7_block(const uint8_t* rgba, uint8_t* out);

} // namespace render

#endif // CLAUDE_WORLD_RENDER_WORLD_MAP_H

#ifndef WORLD_RENDERER_RENDER_TEXTURE_LOADER_H
#define WORLD_RENDERER_RENDER_TEXTURE_LOADER_H

#include "Foundation/Foundation.hpp"
#include "Metal/Metal.hpp"

#include "geo/elevation.h"

#include <string>

namespace render {

/// Slices overlap: each repeats a margin of its neighbours' columns (wrapping
/// around the 180 meridian) so that filtering is seamless where they meet. The
/// shader derives the margin from the 2:1 shape of the map (`slice_core`).

/// @brief Loads an image file (JPEG, PNG, ...) into an sRGB RGBA8 2D texture
///        array with a full mip chain. Images wider than the GPU's 16384
///        texel limit are cut into equal vertical slices (west to east), one
///        per array layer; narrower images become a single layer.
/// @return An empty pointer (with a message on stderr) on failure.
[[nodiscard]] NS::SharedPtr<MTL::Texture> load_texture(MTL::Device* device, MTL::CommandQueue* queue,
                                                       const std::string& path);

/// @brief Uploads ground heights as an R16Snorm 2D texture array (value =
///        metres / 32767) with a full mip chain, sliced west to east like
///        load_texture(). Texel (i, j) is the grid sample itself (grid
///        registered), not a cell centre.
/// @return An empty pointer (with a message on stderr) on failure.
[[nodiscard]] NS::SharedPtr<MTL::Texture> load_height_texture(MTL::Device* device, MTL::CommandQueue* queue,
                                                              const geo::ElevationMap& map);

} // namespace render

#endif // WORLD_RENDERER_RENDER_TEXTURE_LOADER_H

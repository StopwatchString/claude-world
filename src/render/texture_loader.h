#ifndef WORLD_RENDERER_RENDER_TEXTURE_LOADER_H
#define WORLD_RENDERER_RENDER_TEXTURE_LOADER_H

#include "Foundation/Foundation.hpp"
#include "Metal/Metal.hpp"

#include <string>

namespace render {

/// @brief Loads an image file (JPEG, PNG, ...) into an sRGB RGBA8 2D texture
///        array with a full mip chain. Images wider than the GPU's 16384
///        texel limit are cut into equal vertical slices (west to east), one
///        per array layer; narrower images become a single layer.
/// @return An empty pointer (with a message on stderr) on failure.
[[nodiscard]] NS::SharedPtr<MTL::Texture> load_texture(MTL::Device* device, MTL::CommandQueue* queue,
                                                       const std::string& path);

} // namespace render

#endif // WORLD_RENDERER_RENDER_TEXTURE_LOADER_H

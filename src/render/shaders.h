#ifndef WORLD_RENDERER_RENDER_SHADERS_H
#define WORLD_RENDERER_RENDER_SHADERS_H

#include <string_view>

namespace render {

/// @brief Returns the Metal Shading Language source for all pipelines
///        (sphere_vs/sphere_fs and sky_vs/sky_fs).
[[nodiscard]] std::string_view shader_source();

} // namespace render

#endif // WORLD_RENDERER_RENDER_SHADERS_H

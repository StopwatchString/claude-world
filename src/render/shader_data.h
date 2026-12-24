#ifndef CLAUDE_WORLD_RENDER_SHADER_DATA_H
#define CLAUDE_WORLD_RENDER_SHADER_DATA_H

#include <cstdint>
#include <span>
#include <string_view>

namespace render {

/// @brief One shader compiled for every graphics API.
struct ShaderCode {
    std::string_view name; ///< "scene.frag" = shaders/scene.frag.hlsl
    std::span<const uint8_t> spirv;
    std::span<const uint8_t> dxil;
    std::span<const uint8_t> msl; ///< source text, NUL-terminated
};

/// @brief All shaders in shaders/.
[[nodiscard]] std::span<const ShaderCode> shader_table();

} // namespace render

#endif // CLAUDE_WORLD_RENDER_SHADER_DATA_H

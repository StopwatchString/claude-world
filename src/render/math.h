#ifndef WORLD_RENDERER_RENDER_MATH_H
#define WORLD_RENDERER_RENDER_MATH_H

#include <simd/simd.h>

#include <cmath>

/// @brief Small matrix helpers for Metal (right-handed world, clip depth 0..1).
namespace math {

/// @brief Right-handed perspective projection with Metal's [0, 1] depth.
/// @param fov_y_radians Vertical field of view.
/// @param aspect Width / height.
[[nodiscard]] inline simd_float4x4 perspective(const float fov_y_radians, const float aspect,
                                               const float near_z, const float far_z)
{
    const float ys = 1.0f / std::tan(fov_y_radians * 0.5f);
    const float xs = ys / aspect;
    const float zs = far_z / (near_z - far_z);
    return simd_matrix(simd_make_float4(xs, 0.0f, 0.0f, 0.0f),
                       simd_make_float4(0.0f, ys, 0.0f, 0.0f),
                       simd_make_float4(0.0f, 0.0f, zs, -1.0f),
                       simd_make_float4(0.0f, 0.0f, zs * near_z, 0.0f));
}

/// @brief Right-handed view matrix looking from `eye` toward `target`.
[[nodiscard]] inline simd_float4x4 look_at(const simd_float3 eye, const simd_float3 target,
                                           const simd_float3 up)
{
    const simd_float3 f = simd_normalize(target - eye);
    const simd_float3 s = simd_normalize(simd_cross(f, up));
    const simd_float3 u = simd_cross(s, f);
    return simd_matrix(simd_make_float4(s.x, u.x, -f.x, 0.0f),
                       simd_make_float4(s.y, u.y, -f.y, 0.0f),
                       simd_make_float4(s.z, u.z, -f.z, 0.0f),
                       simd_make_float4(-simd_dot(s, eye), -simd_dot(u, eye), simd_dot(f, eye), 1.0f));
}

} // namespace math

#endif // WORLD_RENDERER_RENDER_MATH_H

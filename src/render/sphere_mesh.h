#ifndef WORLD_RENDERER_RENDER_SPHERE_MESH_H
#define WORLD_RENDERER_RENDER_SPHERE_MESH_H

#include <simd/simd.h>

#include <cstdint>
#include <vector>

namespace render {

/// @brief One sphere vertex. Layout matches `Vertex` in the Metal shader.
struct Vertex {
    simd_float4 position; ///< xyz on the unit sphere (world frame, see geo.h), w = 1
    simd_float4 color;    ///< linear RGBA vertex color
    simd_float2 lat_lon;  ///< degrees; kept for future texturing/picking
    simd_float2 pad;
};

/// @brief CPU-side triangle mesh.
struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
};

/// @brief Builds a unit sphere as a latitude/longitude grid, with a vertex
///        color per grid point: hue follows longitude (shifted by latitude), brightness follows
///        latitude (pale north, deep south), and grid points on every
///        30-degree parallel/meridian are darkened into graticule lines so
///        rotation is easy to read. Lines are crisp only when the grid step
///        divides 30 degrees (e.g. 72 x 144 for 2.5 degrees).
/// @param lat_steps Number of latitude bands (>= 2).
/// @param lon_steps Number of longitude segments (>= 3).
[[nodiscard]] Mesh build_lat_lon_sphere(uint32_t lat_steps, uint32_t lon_steps);

} // namespace render

#endif // WORLD_RENDERER_RENDER_SPHERE_MESH_H

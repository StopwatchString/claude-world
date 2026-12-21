#include "render/sphere_mesh.h"

#include "geo/geo.h"

#include <algorithm>
#include <cassert>
#include <cmath>

namespace render {

namespace {

/// @brief Converts HSV (all in [0, 1]) to linear RGB.
simd_float3 hsv_to_rgb(const float h, const float s, const float v)
{
    const float h6 = (h - std::floor(h)) * 6.0f;
    const float c = v * s;
    const float x = c * (1.0f - std::fabs(std::fmod(h6, 2.0f) - 1.0f));
    const float m = v - c;
    simd_float3 rgb = simd_make_float3(0.0f, 0.0f, 0.0f);
    switch (static_cast<int32_t>(h6)) {
    case 0: rgb = simd_make_float3(c, x, 0.0f); break;
    case 1: rgb = simd_make_float3(x, c, 0.0f); break;
    case 2: rgb = simd_make_float3(0.0f, c, x); break;
    case 3: rgb = simd_make_float3(0.0f, x, c); break;
    case 4: rgb = simd_make_float3(x, 0.0f, c); break;
    default: rgb = simd_make_float3(c, 0.0f, x); break;
    }
    return rgb + m;
}

/// @brief True if `degrees` is within half a grid step of a multiple of 30.
bool on_graticule(const double degrees, const double step_deg)
{
    const double r = std::remainder(degrees, 30.0);
    return std::fabs(r) < step_deg * 0.5;
}

} // namespace

Mesh build_lat_lon_sphere(const uint32_t lat_steps, const uint32_t lon_steps)
{
    assert(lat_steps >= 2 && lon_steps >= 3);
    Mesh mesh;
    // One extra column duplicates the 180-degree seam so lat/lon stay continuous.
    mesh.vertices.reserve(static_cast<size_t>(lat_steps + 1) * (lon_steps + 1));
    mesh.indices.reserve(static_cast<size_t>(lat_steps) * lon_steps * 6);

    const double lat_step = 180.0 / lat_steps;
    const double lon_step = 360.0 / lon_steps;

    for (uint32_t i = 0; i <= lat_steps; ++i) {
        const double lat = 90.0 - lat_step * i;
        for (uint32_t j = 0; j <= lon_steps; ++j) {
            const double lon = -180.0 + lon_step * j;
            const simd_double3 p = geo::to_unit_vector(geo::LatLon{.lat_deg = lat, .lon_deg = lon});

            // Hue sweeps once around the equator and shifts with latitude, so
            // every region of the sphere has its own color.
            const float hue = static_cast<float>((lon + 180.0) / 360.0 + 0.3 * std::sin(geo::to_radians(lat)));
            const float north = static_cast<float>((lat + 90.0) / 180.0); // 0 south .. 1 north
            const float saturation = 0.95f - 0.55f * north * north;
            const float value = 0.35f + 0.65f * std::sqrt(north);
            simd_float3 rgb = hsv_to_rgb(hue, saturation, value);
            if (on_graticule(lat, lat_step) || on_graticule(lon, lon_step))
                rgb *= 0.18f;

            mesh.vertices.emplace_back(Vertex{
                .position = simd_make_float4(static_cast<float>(p.x), static_cast<float>(p.y),
                                             static_cast<float>(p.z), 1.0f),
                .color = simd_make_float4(rgb, 1.0f),
                .lat_lon = simd_make_float2(static_cast<float>(lat), static_cast<float>(lon)),
                .pad = simd_make_float2(0.0f, 0.0f),
            });
        }
    }

    // Counter-clockwise when viewed from outside the sphere.
    const uint32_t row = lon_steps + 1;
    for (uint32_t i = 0; i < lat_steps; ++i) {
        for (uint32_t j = 0; j < lon_steps; ++j) {
            const uint32_t a = i * row + j;   // north-west
            const uint32_t b = a + row;       // south-west
            const uint32_t c = b + 1;         // south-east
            const uint32_t d = a + 1;         // north-east
            if (i != 0)
                mesh.indices.insert(mesh.indices.end(), {a, b, d});
            if (i != lat_steps - 1)
                mesh.indices.insert(mesh.indices.end(), {d, b, c});
        }
    }
    return mesh;
}

} // namespace render

#include "render/shaders.h"

namespace render {

// Compiled at runtime with MTL::Device::newLibrary (no offline `metal`
// compiler needed). Struct layouts must match render/sphere_mesh.h (Vertex)
// and render/renderer.h (FrameUniforms).
std::string_view shader_source()
{
    return R"MSL(
#include <metal_stdlib>
using namespace metal;

struct Vertex {
    float4 position; // unit sphere, w = 1
    float4 color;
    float2 lat_lon;
    float2 pad;
};

struct FrameUniforms {
    float4x4 view_proj;
    float4x4 inv_view_proj;
    float4x4 model;
    float4 sun_dir;    // world space, normalized, w unused
    float4 camera_pos; // world space, w unused
};

// ---------------------------------------------------------------- sphere

struct SphereOut {
    float4 position [[position]];
    float3 world_normal;
    float3 world_pos;
    float4 color;
};

vertex SphereOut sphere_vs(uint vid [[vertex_id]],
                           const device Vertex* vertices [[buffer(0)]],
                           constant FrameUniforms& u [[buffer(1)]])
{
    const Vertex v = vertices[vid];
    const float4 world = u.model * float4(v.position.xyz, 1.0);
    SphereOut out;
    out.position = u.view_proj * world;
    out.world_pos = world.xyz;
    out.world_normal = (u.model * float4(v.position.xyz, 0.0)).xyz;
    out.color = v.color;
    return out;
}

fragment float4 sphere_fs(SphereOut in [[stage_in]],
                          constant FrameUniforms& u [[buffer(1)]])
{
    const float3 n = normalize(in.world_normal);
    const float3 l = u.sun_dir.xyz;
    const float3 v = normalize(u.camera_pos.xyz - in.world_pos);
    const float diffuse = max(dot(n, l), 0.0);
    // Thin bluish rim: a placeholder for the atmosphere pass to come.
    const float rim = pow(1.0 - max(dot(n, v), 0.0), 4.0) * (0.25 + 0.75 * smoothstep(-0.2, 0.4, dot(n, l)));
    const float3 lit = in.color.rgb * (0.12 + 0.88 * diffuse) + float3(0.25, 0.45, 1.0) * rim * 0.6;
    return float4(lit, 1.0);
}

// ---------------------------------------------------------------- sky

struct SkyOut {
    float4 position [[position]];
    float2 ndc;
};

// One oversized triangle covering the screen.
vertex SkyOut sky_vs(uint vid [[vertex_id]])
{
    const float2 p = float2((vid << 1) & 2, vid & 2) * 2.0 - 1.0;
    SkyOut out;
    out.position = float4(p, 0.0, 1.0);
    out.ndc = p;
    return out;
}

float hash13(float3 p)
{
    p = fract(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return fract((p.x + p.y) * p.z);
}

float3 hash33(float3 p)
{
    p = fract(p * float3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.xxy + p.yxx) * p.zyx);
}

// Stars on a jittered 3D grid sampled on the unit direction sphere.
float3 star_layer(float3 dir, float scale, float density)
{
    const float3 p = dir * scale;
    const float3 cell = floor(p);
    float3 color = float3(0.0);
    for (int z = -1; z <= 1; ++z)
    for (int y = -1; y <= 1; ++y)
    for (int x = -1; x <= 1; ++x) {
        const float3 c = cell + float3(x, y, z);
        if (hash13(c) > density)
            continue;
        const float3 star = c + hash33(c);
        const float d = length(p - star);
        const float h = hash13(c + 17.0);
        const float brightness = pow(h, 6.0) * 3.0 + 0.15;
        const float3 tint = mix(float3(1.0, 0.75, 0.55), float3(0.65, 0.8, 1.0), hash13(c + 5.0));
        color += tint * brightness * smoothstep(0.55, 0.0, d);
    }
    return color;
}

fragment float4 sky_fs(SkyOut in [[stage_in]],
                       constant FrameUniforms& u [[buffer(1)]])
{
    const float4 far_point = u.inv_view_proj * float4(in.ndc, 1.0, 1.0);
    const float3 dir = normalize(far_point.xyz / far_point.w - u.camera_pos.xyz);

    // Faint band so motion against the background is readable even
    // without stars (a stand-in for the Milky Way in the future skybox).
    const float3 band_axis = normalize(float3(0.3, 0.9, 0.35));
    const float band = exp(-pow(dot(dir, band_axis) * 3.5, 2.0));
    float3 color = float3(0.004, 0.006, 0.015) + float3(0.025, 0.03, 0.06) * band;

    color += star_layer(dir, 220.0, 0.035);
    color += star_layer(dir, 520.0, 0.02 + 0.03 * band) * 0.6;
    return float4(color, 1.0);
}
)MSL";
}

} // namespace render

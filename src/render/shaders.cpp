#include "render/shaders.h"

namespace render {

// Compiled at runtime with MTL::Device::newLibrary (no offline `metal`
// compiler needed). Struct layouts must match render/sphere_mesh.h (Vertex)
// and render/renderer.h (FrameUniforms, ObjectUniforms).
std::string_view shader_source()
{
    return R"MSL(
#include <metal_stdlib>
using namespace metal;

constant float kPi = 3.14159265358979;

struct Vertex {
    float4 position; // unit sphere, w = 1
    float4 color;
    float2 lat_lon;
    float2 pad;
};

struct FrameUniforms {
    float4x4 view_proj;
    float4x4 inv_view_proj;
    float4x4 sky_from_world; // world (Earth-fixed) -> J2000 celestial rotation
    float4 sun_dir;          // world, normalized
    float4 moon_pos;         // world, Earth radii; w = Moon radius
    float4 camera_pos;       // world, Earth radii
    float4 grid;             // x = on, y = step (deg), z = sun angular radius (rad)
};

struct ObjectUniforms {
    float4x4 model;
};

// ---------------------------------------------------------------- spheres

struct SphereOut {
    float4 position [[position]];
    float3 world_pos;
    float3 normal;    // world space
    float3 object_n;  // object space (Earth: Earth-fixed lat/lon direction)
};

vertex SphereOut sphere_vs(uint vid [[vertex_id]],
                           const device Vertex* vertices [[buffer(0)]],
                           constant FrameUniforms& u [[buffer(1)]],
                           constant ObjectUniforms& o [[buffer(2)]])
{
    const float3 p = vertices[vid].position.xyz;
    const float4 world = o.model * float4(p, 1.0);
    SphereOut out;
    out.position = u.view_proj * world;
    out.world_pos = world.xyz;
    out.normal = (o.model * float4(p, 0.0)).xyz;
    out.object_n = p;
    return out;
}

// Distance (in units of screen pixels) from `value` to the nearest multiple
// of `step`, using `width` = the value's change per pixel.
float grid_line(float value, float step, float width)
{
    const float d = abs(value - step * round(value / step));
    return 1.0 - smoothstep(0.5, 1.5, d / max(width, 1e-6));
}

fragment float4 earth_fs(SphereOut in [[stage_in]],
                         constant FrameUniforms& u [[buffer(1)]],
                         texture2d<float> day_tex [[texture(0)]],
                         texture2d<float> night_tex [[texture(1)]],
                         sampler samp [[sampler(0)]])
{
    const float3 n = normalize(in.normal);
    const float3 e = normalize(in.object_n);
    const float3 l = u.sun_dir.xyz;
    const float3 v = normalize(u.camera_pos.xyz - in.world_pos);

    // Equirectangular lookup by lat/lon. Gradients come from whichever of two
    // u parameterizations is continuous here, so the +-180 seam does not
    // pick the smallest mip level.
    const float lat = asin(clamp(e.z, -1.0, 1.0));
    const float lon = atan2(e.y, e.x);
    const float tu = lon / (2.0 * kPi) + 0.5;
    const float tv = 0.5 - lat / kPi;
    const float tu2 = fract(tu + 0.5) - 0.5;
    const float2 dx1 = dfdx(float2(tu, tv)), dy1 = dfdy(float2(tu, tv));
    const float2 dx2 = dfdx(float2(tu2, tv)), dy2 = dfdy(float2(tu2, tv));
    const bool use2 = abs(dx2.x) + abs(dy2.x) < abs(dx1.x) + abs(dy1.x);
    const gradient2d grad = use2 ? gradient2d(dx2, dy2) : gradient2d(dx1, dy1);
    const float3 albedo = day_tex.sample(samp, float2(tu, tv), grad).rgb;
    const float3 lights = night_tex.sample(samp, float2(tu, tv), grad).rgb;

    const float ndl = dot(n, l);
    const float direct = max(ndl, 0.0);
    const float day = smoothstep(-0.12, 0.08, ndl); // soft twilight band

    // Day side: diffuse plus a sun glint on water. Water is told apart by
    // chromaticity (blue share of the color), which is stable even in the
    // very dark deep ocean; forests are dark too but green-dominant.
    const float lum = dot(albedo, float3(0.2126, 0.7152, 0.0722));
    const float blueness = albedo.b / max(albedo.r + albedo.g + albedo.b, 1e-4);
    const float water = smoothstep(0.42, 0.52, blueness) * smoothstep(0.35, 0.15, lum);
    const float glint = pow(max(dot(reflect(-l, n), v), 0.0), 180.0) * water * direct;
    float3 color = albedo * (direct * 1.3 + 0.015) + float3(1.0, 0.95, 0.85) * glint * 0.3;

    // Night side: city lights (Black Marble), faded out across twilight.
    color += lights * lights * 1.4 * (1.0 - day);

    // Placeholder atmosphere: blue haze toward the limb on the day side.
    const float limb = pow(1.0 - max(dot(n, v), 0.0), 3.0);
    color = mix(color, float3(0.30, 0.55, 1.0) * (0.2 + direct), limb * 0.55 * smoothstep(-0.3, 0.3, ndl));

    if (u.grid.x > 0.5) {
        const float step = u.grid.y;
        const float lat_d = lat * 180.0 / kPi;
        float lon_d = lon * 180.0 / kPi;
        const float lon_shift = fmod(lon_d + 360.0, 360.0);
        const float lat_w = fwidth(lat_d);
        const float lon_w = min(fwidth(lon_d), fwidth(lon_shift));
        const float lines = max(grid_line(lat_d, step, lat_w), grid_line(lon_d, step, lon_w));
        const float major = max(grid_line(lat_d, 1000.0, lat_w), grid_line(lon_d, 1000.0, lon_w)); // equator, prime meridian
        color = mix(color, float3(0.85, 0.9, 1.0), lines * 0.45);
        color = mix(color, float3(1.0, 0.8, 0.3), major * 0.8);

        // Sub-solar (sun overhead) and sub-lunar (moon overhead) markers.
        const float px = fwidth(e.x) + fwidth(e.y) + fwidth(e.z);
        const float sun_d = acos(clamp(dot(e, l), -1.0, 1.0));
        const float moon_d = acos(clamp(dot(e, normalize(u.moon_pos.xyz)), -1.0, 1.0));
        const float r = 0.02;
        color = mix(color, float3(1.0, 0.85, 0.2), 1.0 - smoothstep(r - px, r, sun_d));
        color = mix(color, float3(0.85, 0.9, 1.0), 1.0 - smoothstep(r - px, r, moon_d));
    }
    return float4(color, 1.0);
}

fragment float4 moon_fs(SphereOut in [[stage_in]],
                        constant FrameUniforms& u [[buffer(1)]])
{
    const float3 n = normalize(in.normal);
    // The Sun is effectively at infinity, so the same direction lights the
    // Moon; the lit fraction seen from the camera is the real phase.
    const float direct = max(dot(n, u.sun_dir.xyz), 0.0);
    const float3 e = normalize(in.object_n);
    const float maria = 0.75 + 0.25 * sin(e.x * 7.0 + 1.3) * sin(e.y * 5.0 + 0.4) * sin(e.z * 6.0 + 2.1);
    return float4(float3(0.55, 0.54, 0.52) * maria * direct + 0.004, 1.0);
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

    // Stars and the Milky Way are fixed in the celestial (J2000) frame, so
    // they turn with sidereal time. Procedural for now; a real catalog later.
    const float3 sky = normalize((u.sky_from_world * float4(dir, 0.0)).xyz);
    const float3 galactic_pole = float3(-0.8677, -0.1981, 0.4560); // RA 192.86, Dec 27.13
    const float band = exp(-pow(dot(sky, galactic_pole) * 3.5, 2.0));
    float3 color = float3(0.004, 0.006, 0.015) + float3(0.025, 0.03, 0.06) * band;
    color += star_layer(sky, 220.0, 0.035);
    color += star_layer(sky, 520.0, 0.02 + 0.03 * band) * 0.6;

    // The Sun: true angular size disc plus glare.
    const float angle = acos(clamp(dot(dir, u.sun_dir.xyz), -1.0, 1.0));
    const float px = fwidth(angle);
    const float disc = 1.0 - smoothstep(u.grid.z - px, u.grid.z + px, angle);
    const float glare = 0.5 * exp(-angle / 0.03) + 0.12 * exp(-angle / 0.25);
    color = color * (1.0 - disc) + float3(1.0, 0.97, 0.9) * disc + float3(1.0, 0.85, 0.6) * glare;
    return float4(color, 1.0);
}
)MSL";
}

} // namespace render

#include "render/shaders.h"

namespace render {

// Compiled at runtime with MTL::Device::newLibrary (no offline `metal`
// compiler needed). Struct layouts must match render/renderer.h.
//
// The Earth, Moon and sky are ray traced per pixel (no meshes), so the
// planet is an exact sphere at every zoom level. The atmosphere follows
// S. Hillaire, "A Scalable and Production Ready Sky and Atmosphere Rendering
// Technique" (EGSR 2020): a transmittance LUT, a multiple-scattering LUT,
// and a per-pixel ray march whose segment to the ground is the aerial
// perspective (haze) in front of the surface. Units are km.
std::string_view shader_source()
{
    return R"MSL(
#include <metal_stdlib>
using namespace metal;

constant float kPi = 3.14159265358979;

// ------------------------------------------------------------ atmosphere

constant float kBottom = 6371.0;          // ground radius (km)
constant float kTop = 6471.0;             // top of the atmosphere
constant float3 kRayleighScat = float3(5.802, 13.558, 33.1) * 1e-3;  // per km
constant float kRayleighH = 8.0;
constant float kMieScat = 3.996e-3;
constant float kMieExt = 4.40e-3;
constant float kMieH = 1.2;
constant float kMieG = 0.8;
constant float3 kOzoneAbs = float3(0.650, 1.881, 0.085) * 1e-3;
constant float3 kGroundAlbedo = float3(0.3);

struct Medium {
    float3 rayleigh; // scattering
    float mie;       // scattering
    float3 extinction;
};

Medium medium_at(float r)
{
    const float h = max(r - kBottom, 0.0);
    const float dr = exp(-h / kRayleighH);
    const float dm = exp(-h / kMieH);
    const float doz = max(0.0, 1.0 - abs(h - 25.0) / 15.0);
    Medium m;
    m.rayleigh = kRayleighScat * dr;
    m.mie = kMieScat * dm;
    m.extinction = kRayleighScat * dr + kMieExt * dm + kOzoneAbs * doz;
    return m;
}

// Nearest positive hit of a ray (origin o, unit dir d) with a sphere of
// radius R at the origin; -1 if none. `c` = |o|^2 - R^2 may be passed in
// precisely from the CPU (it cancels badly in float near the surface).
float ray_sphere_c(float3 o, float3 d, float c)
{
    const float b = dot(o, d);
    const float disc = b * b - c;
    if (disc < 0.0)
        return -1.0;
    const float s = sqrt(disc);
    if (c > 0.0) // outside: near root, written to avoid cancellation
        return b < 0.0 ? c / (-b + s) : -1.0;
    return -b + s; // inside: far root
}

float ray_sphere(float3 o, float3 d, float radius)
{
    return ray_sphere_c(o, d, dot(o, o) - radius * radius);
}

// Transmittance LUT parameterization (Bruneton / Hillaire).
float2 transmittance_uv(float r, float mu)
{
    const float H = sqrt(kTop * kTop - kBottom * kBottom);
    const float rho = sqrt(max(r * r - kBottom * kBottom, 0.0));
    const float disc = r * r * (mu * mu - 1.0) + kTop * kTop;
    const float d = max(0.0, -r * mu + sqrt(max(disc, 0.0)));
    const float d_min = kTop - r;
    const float d_max = rho + H;
    return float2((d - d_min) / (d_max - d_min), rho / H);
}

void transmittance_r_mu(float2 uv, thread float& r, thread float& mu)
{
    const float H = sqrt(kTop * kTop - kBottom * kBottom);
    const float rho = H * uv.y;
    r = sqrt(rho * rho + kBottom * kBottom);
    const float d_min = kTop - r;
    const float d_max = rho + H;
    const float d = d_min + uv.x * (d_max - d_min);
    mu = d == 0.0 ? 1.0 : (H * H - rho * rho - d * d) / (2.0 * r * d);
    mu = clamp(mu, -1.0, 1.0);
}

constexpr sampler kLutSampler(filter::linear, address::clamp_to_edge);

float3 sun_transmittance(texture2d<float> lut, float r, float mu)
{
    return lut.sample(kLutSampler, transmittance_uv(r, mu)).rgb;
}

float3 multiscatter(texture2d<float> lut, float r, float mu_s)
{
    const float2 uv = float2(mu_s * 0.5 + 0.5, (r - kBottom) / (kTop - kBottom));
    return lut.sample(kLutSampler, uv).rgb;
}

float rayleigh_phase(float c) { return 3.0 / (16.0 * kPi) * (1.0 + c * c); }

float mie_phase(float c)
{
    // Cornette-Shanks.
    const float g2 = kMieG * kMieG;
    const float k = 3.0 / (8.0 * kPi) * (1.0 - g2) / (2.0 + g2);
    return k * (1.0 + c * c) / pow(1.0 + g2 - 2.0 * kMieG * c, 1.5);
}

kernel void transmittance_lut(texture2d<float, access::write> out [[texture(0)]],
                              uint2 gid [[thread_position_in_grid]])
{
    const float2 uv = (float2(gid) + 0.5) / float2(out.get_width(), out.get_height());
    float r, mu;
    transmittance_r_mu(uv, r, mu);
    const float3 o = float3(0.0, 0.0, r);
    const float3 d = float3(sqrt(1.0 - mu * mu), 0.0, mu);
    const float len = ray_sphere(o, d, kTop);
    const int kSteps = 40;
    float3 depth = float3(0.0);
    for (int i = 0; i < kSteps; ++i) {
        const float t = (float(i) + 0.5) / kSteps * len;
        depth += medium_at(length(o + d * t)).extinction * (len / kSteps);
    }
    out.write(float4(exp(-depth), 1.0), gid);
}

// Second-order scattering with an isotropic phase, summed as a geometric
// series to approximate all higher orders (Hillaire 2020, section 5.5).
kernel void multiscatter_lut(texture2d<float> trans [[texture(0)]],
                             texture2d<float, access::write> out [[texture(1)]],
                             uint2 gid [[thread_position_in_grid]])
{
    const float2 uv = (float2(gid) + 0.5) / float2(out.get_width(), out.get_height());
    const float mu_s = uv.x * 2.0 - 1.0;
    const float r = kBottom + max(uv.y * (kTop - kBottom), 0.01);
    const float3 o = float3(0.0, 0.0, r);
    const float3 sun = float3(sqrt(1.0 - mu_s * mu_s), 0.0, mu_s);
    const float iso = 1.0 / (4.0 * kPi);

    float3 l2 = float3(0.0);
    float3 fms = float3(0.0);
    const int kDirs = 8;
    const int kSteps = 20;
    for (int i = 0; i < kDirs; ++i)
    for (int j = 0; j < kDirs; ++j) {
        const float cos_t = 1.0 - 2.0 * (float(i) + 0.5) / kDirs;
        const float sin_t = sqrt(1.0 - cos_t * cos_t);
        const float phi = 2.0 * kPi * (float(j) + 0.5) / kDirs;
        const float3 d = float3(sin_t * cos(phi), sin_t * sin(phi), cos_t);
        const float t_ground = ray_sphere(o, d, kBottom);
        const float len = t_ground > 0.0 ? t_ground : ray_sphere(o, d, kTop);
        float3 throughput = float3(1.0);
        float3 lum = float3(0.0);
        float3 transfer = float3(0.0);
        for (int s = 0; s < kSteps; ++s) {
            const float dt = len / kSteps;
            const float3 p = o + d * ((float(s) + 0.5) * dt);
            const float pr = length(p);
            const Medium m = medium_at(pr);
            const float3 scat = m.rayleigh + m.mie;
            const float3 step_t = exp(-m.extinction * dt);
            const float mu = dot(p / pr, sun);
            const float shadow = ray_sphere(p, sun, kBottom) > 0.0 ? 0.0 : 1.0;
            const float3 s_in = shadow * sun_transmittance(trans, pr, mu) * scat * iso;
            const float3 ext = max(m.extinction, 1e-7);
            lum += throughput * (s_in - s_in * step_t) / ext;
            transfer += throughput * (scat - scat * step_t) / ext;
            throughput *= step_t;
        }
        if (t_ground > 0.0) {
            const float3 p = o + d * t_ground;
            const float3 n = normalize(p);
            const float mu = dot(n, sun);
            lum += throughput * sun_transmittance(trans, kBottom, mu) * saturate(mu) * kGroundAlbedo / kPi;
        }
        l2 += lum;
        fms += transfer;
    }
    l2 /= float(kDirs * kDirs);
    fms /= float(kDirs * kDirs);
    out.write(float4(l2 / (1.0 - fms), 1.0), gid);
}

// ------------------------------------------------------------ scene

struct SceneUniforms {
    float4 cam_pos;     // km, Earth-fixed; w = camera altitude (precise)
    float4 cam_right;   // w = tan(fov_x / 2)
    float4 cam_up;      // w = tan(fov_y / 2)
    float4 cam_forward; // w = exposure
    float4 sun_dir;     // w = sun angular radius (rad)
    float4 moon_pos;    // km; w = moon radius (km)
    float4x4 sky_from_world; // Earth-fixed -> J2000 celestial rotation
    float4 grid;        // x = mode (0 off, 1 degrees, 2 + minutes/seconds), y = width px, z = height px, w = scale
    float4 misc;        // x = |cam|^2 - kBottom^2 (precise), y = night light gain
    float4 terrain;     // x = height exaggeration (0 = sea-level sphere), y = top of terrain (km)
};

struct FullscreenOut {
    float4 position [[position]];
};

vertex FullscreenOut fullscreen_vs(uint vid [[vertex_id]])
{
    const float2 p = float2((vid << 1) & 2, vid & 2) * 2.0 - 1.0;
    FullscreenOut out;
    out.position = float4(p, 0.0, 1.0);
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

// Equirectangular sample from a texture array whose layers are equal
// west-to-east slices of the map (see texture_loader.h). Gradients come from
// the lat/lon screen derivatives, with longitude wrapped, so neither the
// +-180 seam nor slice borders force the smallest mip level.
float3 sample_equirect(texture2d_array<float> tex, sampler s, float lat, float lon, float2 dlat, float2 dlon)
{
    const float slices = float(tex.get_array_size());
    const float u = clamp(lon / (2.0 * kPi) + 0.5, 0.0, 0.999999) * slices;
    const float v = 0.5 - lat / kPi;
    const float slice = floor(u);
    const float2 du = dlon / (2.0 * kPi) * slices;
    const float2 dv = -dlat / kPi;
    return tex.sample(s, float2(u - slice, v), uint(slice), gradient2d(float2(du.x, dv.x), float2(du.y, dv.y))).rgb;
}

// ------------------------------------------------------------ terrain
// Ground heights (ETOPO1, grid registered: texel (i, j) is the sample at
// lon -180 + i * 360 / W, lat 90 - j * 180 / (H - 1)), R16Snorm = m / 32767,
// sliced west to east into array layers like the day texture.

constant float kSnormKm = 32.767;

// One level-0 sample (Snorm value) at global column x (wrapped) and row y.
float terrain_texel(texture2d_array<float> tex, int x, int y)
{
    const int slice_w = int(tex.get_width());
    const int width = slice_w * int(tex.get_array_size());
    x = (x % width + width) % width;
    y = clamp(y, 0, int(tex.get_height()) - 1);
    const int slice = x / slice_w;
    return tex.read(uint2(x - slice * slice_w, y), uint(slice), 0).r;
}

// Ground height (km, exaggerated) under unit direction n. `lod` is
// log2(pixel footprint / texel) and may be negative (magnified).
float terrain_height(texture2d_array<float> tex, sampler s, float3 n, float lod, float exaggeration)
{
    const float slices = float(tex.get_array_size());
    const float slice_w = float(tex.get_width());
    const float h = float(tex.get_height());
    const float lat = asin(clamp(n.z, -1.0, 1.0));
    const float lon = atan2(n.y, n.x);
    const float x = (lon / (2.0 * kPi) + 0.5) * slice_w * slices; // in samples
    const float y = (0.5 - lat / kPi) * (h - 1.0);
    if (lod < -1.0) {
        // Close up (a texel spans 2+ pixels): bilinear in full float precision. Hardware filtering
        // quantizes weights to 1/256 of a texel (~7 m at 1 arc-minute),
        // which shows as steps on slopes and skylines.
        const float fx = floor(x);
        const float fy = min(floor(y), h - 2.0);
        const float2 a = float2(x - fx, y - fy);
        const float h00 = terrain_texel(tex, int(fx), int(fy));
        const float h10 = terrain_texel(tex, int(fx) + 1, int(fy));
        const float h01 = terrain_texel(tex, int(fx), int(fy) + 1);
        const float h11 = terrain_texel(tex, int(fx) + 1, int(fy) + 1);
        const float v = mix(mix(h00, h10, a.x), mix(h01, h11, a.x), a.y);
        return v * kSnormKm * exaggeration;
    }
    const float slice = clamp(floor((x + 0.5) / slice_w), 0.0, slices - 1.0);
    const float2 uv = float2((x - slice * slice_w + 0.5) / slice_w, (y + 0.5) / h);
    return tex.sample(s, uv, uint(slice), level(max(lod, 0.0))).r * kSnormKm * exaggeration;
}

struct TerrainHit {
    float t; // distance along the ray, -1 if the ray misses the ground
    float h; // ground height at the hit (km)
    float lod;
};

// Ray march against the height field between the top of the terrain
// (R + shell) and the sea-level sphere. Altitudes use the precise
// c = |ro|^2 - R^2 so marching stays stable a few metres above the ground.
// Steps are a fraction of the height above the ground (safe for slopes up
// to ~1:1 at 1x), never shorter than half a pixel's footprint; the march
// stops once it is below the ground and bisects back to the surface.
TerrainHit march_terrain(float3 ro, float3 rd, float c, float t_sea, float shell, float exaggeration,
                         float pix_angle, texture2d_array<float> tex, texture2d<float> coarse, sampler s)
{
    TerrainHit out;
    out.t = t_sea;
    out.h = 0.0;
    out.lod = 0.0;
    const float b = dot(ro, rd);
    const float c_shell = c - shell * (2.0 * kBottom + shell);
    const float disc = b * b - c_shell;
    if (disc <= 0.0)
        return out; // misses the terrain shell, so the sea sphere too
    const float sq = sqrt(disc);
    float t0 = 0.0;
    if (c_shell > 0.0) {
        if (b >= 0.0)
            return out; // above the shell and looking away from it
        t0 = c_shell / (-b + sq); // near root, without cancellation
    }
    float t1 = -b + sq; // leaves the shell
    if (t_sea > 0.0)
        t1 = min(t1, t_sea);

    const float texel_km = 2.0 * kPi * kBottom / (float(tex.get_width()) * float(tex.get_array_size()));
    float t = t0;
    float t_prev = t0;
    bool hit = false;
    for (int i = 0; i < 200; ++i) {
        const float q = c + t * (2.0 * b + t);                  // |p|^2 - R^2
        const float alt = q / (sqrt(kBottom * kBottom + q) + kBottom);
        const float foot = max(t * pix_angle, 1e-4);
        const float lod = log2(foot / texel_km);
        const float3 n = normalize(ro + rd * t);
        const float d = alt - terrain_height(tex, s, n, lod, exaggeration);
        if (d <= 0.0) {
            hit = true; // crossed into the ground: refine below
            break;
        }
        // Region bounds (1-degree cell, dilated): highest ground and steepest
        // slope within a cell width. Height field with slope <= m: a ray
        // that loses `descent` km of altitude per km and moves `horiz` km
        // sideways cannot reach the ground within d / (descent + m * horiz).
        const float lat = asin(clamp(n.z, -1.0, 1.0));
        const float lon = atan2(n.y, n.x);
        const uint2 cell = uint2(clamp(int((lon / kPi * 0.5 + 0.5) * 360.0), 0, 359),
                                 clamp(int((0.5 - lat / kPi) * 180.0), 0, 179));
        const float2 bound = coarse.read(cell).xy;
        const float cell_km = 0.9 * (kPi / 180.0) * kBottom * max(cos(lat), 0.02);
        const float vert = dot(rd, n);
        const float descent = max(-vert, 0.0);
        const float horiz = sqrt(max(1.0 - vert * vert, 0.0));
        float skip = min(0.9 * d / max(descent + bound.y * exaggeration * horiz, 1e-3), cell_km);
        const float clear = alt - bound.x * exaggeration;
        if (clear > 0.0)
            skip = max(skip, min(cell_km, clear / max(descent, 1e-3)));
        t_prev = t;
        t += max(skip, foot);
        if (t >= t1)
            break;
    }
    if (!hit) {
        if (t < t1) {
            hit = true; // out of steps while skimming the ground: call it ground
        } else {
            out.t = t_sea > 0.0 ? t_sea : -1.0;
            return out;
        }
    }
    // Refine between the last point above and the first below the ground.
    float lo = t_prev;
    float hi = t;
    for (int i = 0; i < 8; ++i) {
        const float mid = 0.5 * (lo + hi);
        const float q = c + mid * (2.0 * b + mid);
        const float alt = q / (sqrt(kBottom * kBottom + q) + kBottom);
        const float lod = log2(max(mid * pix_angle, 1e-4) / texel_km);
        if (alt > terrain_height(tex, s, normalize(ro + rd * mid), lod, exaggeration))
            lo = mid;
        else
            hi = mid;
    }
    out.t = hi;
    out.lod = log2(max(hi * pix_angle, 1e-4) / texel_km);
    out.h = terrain_height(tex, s, normalize(ro + rd * hi), out.lod, exaggeration);
    return out;
}

// Surface normal of the height field at unit direction n (world frame).
float3 terrain_normal(texture2d_array<float> tex, sampler s, float3 n, float lod, float exaggeration)
{
    const float texel = 2.0 * kPi / (float(tex.get_width()) * float(tex.get_array_size()));
    const float delta = texel * exp2(max(lod, 0.0)); // radians on the sphere
    const float3 east = normalize(float3(-n.y, n.x, 0.0) + float3(1e-9, 0.0, 0.0));
    const float3 north = cross(n, east);
    const float he = terrain_height(tex, s, normalize(n + east * delta), lod, exaggeration);
    const float hw = terrain_height(tex, s, normalize(n - east * delta), lod, exaggeration);
    const float hn = terrain_height(tex, s, normalize(n + north * delta), lod, exaggeration);
    const float hs = terrain_height(tex, s, normalize(n - north * delta), lod, exaggeration);
    const float span = 2.0 * delta * kBottom; // km
    return normalize(n - east * ((he - hw) / span) - north * ((hn - hs) / span));
}

float wrap_pi(float a) { return a - 2.0 * kPi * round(a / (2.0 * kPi)); }

// 1 on a line at multiples of `step` (same units as `value`), 0 elsewhere,
// antialiased by `width` = value change per pixel.
float grid_line(float value, float step, float width)
{
    const float d = abs(value - step * round(value / step));
    return 1.0 - smoothstep(0.5, 1.5, d / max(width, 1e-9));
}

// Line strength for one level of the lat/lon grid, faded in by on-screen spacing.
float grid_level(float lat_d, float lon_d, float w_lat, float w_lon, float step)
{
    const float spacing = step / max(max(w_lat, w_lon), 1e-9); // pixels between lines
    const float vis = smoothstep(14.0, 48.0, spacing);
    if (vis <= 0.0)
        return 0.0;
    return vis * max(grid_line(lat_d, step, w_lat), grid_line(lon_d, step, w_lon));
}

float3 aces(float3 x)
{
    return saturate((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14));
}

fragment float4 scene_fs(FullscreenOut in [[stage_in]],
                         constant SceneUniforms& u [[buffer(0)]],
                         texture2d<float> trans [[texture(0)]],
                         texture2d<float> ms [[texture(1)]],
                         texture2d_array<float> day_tex [[texture(2)]],
                         texture2d_array<float> night_tex [[texture(3)]],
                         texture2d_array<float> height_tex [[texture(4)]],
                         texture2d<float> height_max [[texture(5)]],
                         sampler samp [[sampler(0)]])
{
    const float2 size = u.grid.yz;
    const float2 ndc = float2(in.position.x / size.x * 2.0 - 1.0, 1.0 - in.position.y / size.y * 2.0);
    const float3 rd = normalize(u.cam_forward.xyz + ndc.x * u.cam_right.w * u.cam_right.xyz +
                                ndc.y * u.cam_up.w * u.cam_up.xyz);
    const float3 ro = u.cam_pos.xyz;
    const float3 sun = u.sun_dir.xyz;
    const float exposure = u.cam_forward.w;

    // --- what does the ray hit?
    const float exaggeration = u.terrain.x;
    const float pix_angle = 2.0 * u.cam_up.w / size.y; // radians per pixel
    float t_ground = ray_sphere_c(ro, rd, u.misc.x);
    float ground_h = 0.0;
    float ground_lod = 0.0;
    if (exaggeration > 0.0) {
        const TerrainHit th = march_terrain(ro, rd, u.misc.x, t_ground, u.terrain.y, exaggeration, pix_angle,
                                            height_tex, height_max, samp);
        t_ground = th.t;
        ground_h = th.h;
        ground_lod = th.lod;
    }
    const float3 moon_rel = ro - u.moon_pos.xyz;
    const float t_moon = ray_sphere(moon_rel, rd, u.moon_pos.w);
    const bool hits_ground = t_ground > 0.0;

    // --- beyond the atmosphere: stars (faded by sky brightness later),
    // and the Sun disc or the Moon, which are never faded.
    float3 stars = float3(0.0);
    float3 bodies = float3(0.0);
    if (!hits_ground) {
        if (t_moon > 0.0) {
            const float3 p = moon_rel + rd * t_moon;
            const float3 n = normalize(p);
            const float maria = 0.75 + 0.25 * sin(n.x * 7.0 + 1.3) * sin(n.y * 5.0 + 0.4) * sin(n.z * 6.0 + 2.1);
            bodies = float3(0.12) * maria / kPi * saturate(dot(n, sun));
        } else {
            const float3 sky = normalize((u.sky_from_world * float4(rd, 0.0)).xyz);
            const float3 galactic_pole = float3(-0.8677, -0.1981, 0.4560);
            const float band = exp(-pow(dot(sky, galactic_pole) * 3.5, 2.0));
            stars = float3(0.004, 0.006, 0.015) + float3(0.025, 0.03, 0.06) * band;
            stars += star_layer(sky, 220.0, 0.035);
            stars += star_layer(sky, 520.0, 0.02 + 0.03 * band) * 0.6;
            stars *= 0.6 / exposure; // display-referred: same look at any exposure

            const float angle = acos(clamp(dot(rd, sun), -1.0, 1.0));
            const float px = fwidth(angle);
            const float disc = 1.0 - smoothstep(u.sun_dir.w - px, u.sun_dir.w + px, angle);
            bodies = float3(1.0, 0.97, 0.92) * disc * 4000.0;
        }
    }

    // --- atmosphere segment along the ray (Hillaire per-pixel ray march)
    float3 lum = float3(0.0);
    float3 throughput = float3(1.0);
    const float r0 = length(ro);
    float t_start = 0.0;
    float t_end = -1.0;
    if (r0 > kTop) {
        // Outside: enter at the near intersection with the top sphere.
        const float b = dot(ro, rd);
        const float c = r0 * r0 - kTop * kTop;
        const float disc = b * b - c;
        if (disc > 0.0 && b < 0.0) {
            t_start = c / (-b + sqrt(disc));
            t_end = -b + sqrt(disc);
        }
    } else {
        t_end = ray_sphere(ro, rd, kTop);
    }
    if (hits_ground)
        t_end = t_ground;
    if (t_end > t_start) {
        const float cos_sun = dot(rd, sun);
        const float ph_r = rayleigh_phase(cos_sun);
        const float ph_m = mie_phase(cos_sun);
        const float seg = t_end - t_start;
        const int kSteps = 32;
        float t_prev = t_start;
        for (int i = 1; i <= kSteps; ++i) {
            // Quadratic spacing puts more samples near the camera.
            const float f = float(i) / kSteps;
            const float t = t_start + seg * f * f;
            const float dt = t - t_prev;
            const float3 p = ro + rd * (t_prev + 0.5 * dt);
            t_prev = t;
            const float pr = length(p);
            const Medium m = medium_at(pr);
            const float mu_s = dot(p / pr, sun);
            const float shadow = ray_sphere(p, sun, kBottom) > 0.0 ? 0.0 : 1.0;
            const float3 t_sun = sun_transmittance(trans, pr, mu_s);
            const float3 scat = m.rayleigh + m.mie;
            const float3 s_in = shadow * t_sun * (m.rayleigh * ph_r + m.mie * ph_m) +
                                multiscatter(ms, pr, mu_s) * scat;
            const float3 step_t = exp(-m.extinction * dt);
            const float3 ext = max(m.extinction, 1e-7);
            lum += throughput * (s_in - s_in * step_t) / ext;
            throughput *= step_t;
        }
    }

    // Stars, like the real ones, disappear against a bright sky.
    const float sky_bright = dot(lum, float3(0.2126, 0.7152, 0.0722)) * exposure;
    float3 surface = bodies + stars * exp(-sky_bright * 40.0);

    // --- ground surface
    float lat = 0.0;
    float lon = 0.0;
    float2 dlat = float2(0.0);
    float2 dlon = float2(0.0);
    if (hits_ground) {
        const float3 p = ro + rd * t_ground;
        const float3 n = normalize(p);
        lat = asin(clamp(n.z, -1.0, 1.0));
        lon = atan2(n.y, n.x);
        dlat = float2(dfdx(lat), dfdy(lat));
        dlon = float2(wrap_pi(dfdx(lon)), wrap_pi(dfdy(lon)));
        const float3 albedo = sample_equirect(day_tex, samp, lat, lon, dlat, dlon);
        const float3 lights = sample_equirect(night_tex, samp, lat, lon, dlat, dlon);
        const float mu_s = dot(n, sun);
        const float3 t_sun = sun_transmittance(trans, kBottom + ground_h, mu_s);
        const float3 sky_light = multiscatter(ms, kBottom + ground_h, mu_s) * 2.0 * kPi; // rough skylight
        // Relief lighting: slopes facing the Sun brighten, away darken. The
        // geometric terminator (mu_s) still decides day and night.
        float sun_term = saturate(mu_s);
        float sky_term = 1.0;
        if (exaggeration > 0.0) {
            const float3 tn = terrain_normal(height_tex, samp, n, ground_lod, exaggeration);
            sun_term = saturate(dot(tn, sun)) * smoothstep(-0.02, 0.04, mu_s);
            sky_term = 0.5 + 0.5 * dot(tn, n);
        }
        surface = albedo / kPi * (t_sun * sun_term + sky_light * 0.25 * sky_term);
        const float night = 1.0 - smoothstep(-0.12, 0.05, mu_s);
        surface += lights * lights * u.misc.y * night / exposure;
    }

    float3 color = lum + throughput * surface;
    color = aces(color * exposure);

    // --- lat/long grid (display space, so it stays crisp)
    if (hits_ground && u.grid.x > 0.5) {
        const float lat_d = lat * 180.0 / kPi;
        const float lon_d = lon * 180.0 / kPi;
        const float w_lat = abs(dlat.x) + abs(dlat.y);
        const float w_lon = (abs(dlon.x) + abs(dlon.y)) * 180.0 / kPi;
        const float wl = w_lat * 180.0 / kPi;
        float deg = 0.0;
        deg = max(deg, grid_level(lat_d, lon_d, wl, w_lon, 30.0));
        deg = max(deg, grid_level(lat_d, lon_d, wl, w_lon, 10.0) * 0.8);
        deg = max(deg, grid_level(lat_d, lon_d, wl, w_lon, 5.0) * 0.7);
        deg = max(deg, grid_level(lat_d, lon_d, wl, w_lon, 1.0) * 0.6);
        float minutes = 0.0;
        float seconds = 0.0;
        if (u.grid.x > 1.5) {
            minutes = max(minutes, grid_level(lat_d, lon_d, wl, w_lon, 30.0 / 60.0));
            minutes = max(minutes, grid_level(lat_d, lon_d, wl, w_lon, 10.0 / 60.0) * 0.8);
            minutes = max(minutes, grid_level(lat_d, lon_d, wl, w_lon, 5.0 / 60.0) * 0.7);
            minutes = max(minutes, grid_level(lat_d, lon_d, wl, w_lon, 1.0 / 60.0) * 0.6);
            seconds = max(seconds, grid_level(lat_d, lon_d, wl, w_lon, 30.0 / 3600.0));
            seconds = max(seconds, grid_level(lat_d, lon_d, wl, w_lon, 10.0 / 3600.0) * 0.8);
            seconds = max(seconds, grid_level(lat_d, lon_d, wl, w_lon, 5.0 / 3600.0) * 0.7);
            seconds = max(seconds, grid_level(lat_d, lon_d, wl, w_lon, 1.0 / 3600.0) * 0.6);
        }
        const float major = max(grid_line(lat_d, 1000.0, wl), grid_line(lon_d, 1000.0, w_lon));
        color = mix(color, float3(1.0, 0.55, 0.85), seconds * 0.35); // arc-seconds: pink
        color = mix(color, float3(0.35, 0.9, 1.0), minutes * 0.45);  // arc-minutes: cyan
        color = mix(color, float3(0.95, 0.95, 1.0), deg * 0.6);      // degrees: white
        color = mix(color, float3(1.0, 0.8, 0.3), major * 0.85);     // equator, prime meridian
    }

    // --- focus reticle at the centre of the view (the orbit pivot)
    const float2 c = in.position.xy - size * 0.5;
    const float s = u.grid.w;
    const float dist = length(c);
    const float ring = 1.0 - smoothstep(0.75 * s, 1.75 * s, abs(dist - 9.0 * s));
    const float cross_h = (abs(c.y) < 0.9 * s && abs(c.x) > 13.0 * s && abs(c.x) < 22.0 * s) ? 1.0 : 0.0;
    const float cross_v = (abs(c.x) < 0.9 * s && abs(c.y) > 13.0 * s && abs(c.y) < 22.0 * s) ? 1.0 : 0.0;
    const float dot_c = 1.0 - smoothstep(1.2 * s, 2.0 * s, dist);
    const float reticle = max(max(ring, dot_c), max(cross_h, cross_v));
    color = mix(color, float3(1.0, 0.35, 0.2), reticle * 0.9);

    return float4(color, 1.0);
}

// ------------------------------------------------------------ overlay

struct OverlayOut {
    float4 position [[position]];
    float2 uv;
};

// rect = (x, y, w, h) in NDC (y up), drawn as a 4-vertex strip.
vertex OverlayOut overlay_vs(uint vid [[vertex_id]], constant float4& rect [[buffer(0)]])
{
    const float2 corner = float2(vid & 1, vid >> 1);
    OverlayOut out;
    out.position = float4(rect.x + corner.x * rect.z, rect.y - corner.y * rect.w, 0.0, 1.0);
    out.uv = corner;
    return out;
}

fragment float4 overlay_fs(OverlayOut in [[stage_in]], texture2d<float> tex [[texture(0)]])
{
    constexpr sampler s(filter::nearest);
    return tex.sample(s, in.uv); // premultiplied alpha
}

// ------------------------------------------------------------ annotations
// Instanced screen-space quads. Colors arrive as sRGB with straight alpha;
// the target is an sRGB format, so convert to linear and premultiply.

float3 srgb_to_linear(float3 c) { return pow(c, float3(2.2)); }

float2 px_to_ndc(float2 px, float2 viewport)
{
    return float2(px.x / viewport.x * 2.0 - 1.0, 1.0 - px.y / viewport.y * 2.0);
}

struct MarkerQuad {
    float4 geometry; // centre xy px, radius px, angle
    float4 color;
    float4 style;    // x = shape (1 ring, 2 dashed, 3 dot, 4 arrow), y = line width px
};

struct MarkerOut {
    float4 position [[position]];
    float2 local;    // pixels from the centre
    float4 geometry [[flat]];
    float4 color [[flat]];
    float4 style [[flat]];
};

vertex MarkerOut marker_vs(uint vid [[vertex_id]], uint iid [[instance_id]],
                           const device MarkerQuad* quads [[buffer(0)]], constant float2& viewport [[buffer(1)]])
{
    const MarkerQuad q = quads[iid];
    const float extent = q.geometry.z + q.style.y + 4.0;
    const float2 corner = float2(vid & 1, vid >> 1) * 2.0 - 1.0;
    MarkerOut out;
    out.local = corner * extent;
    out.position = float4(px_to_ndc(q.geometry.xy + out.local, viewport), 0.0, 1.0);
    out.geometry = q.geometry;
    out.color = q.color;
    out.style = q.style;
    return out;
}

fragment float4 marker_fs(MarkerOut in [[stage_in]])
{
    const float r = in.geometry.z;
    const float w = in.style.y;
    const int shape = int(in.style.x + 0.5);
    const float2 p = in.local;
    float d;
    if (shape == 4) {
        // Triangle pointing along the angle: tip at +r, base at -0.6 r.
        const float ca = cos(in.geometry.w);
        const float sa = sin(in.geometry.w);
        const float2 q = float2(ca * p.x + sa * p.y, -sa * p.x + ca * p.y);
        const float2 tip = float2(r, 0.0);
        const float2 b0 = float2(-0.6 * r, 0.75 * r);
        const float2 b1 = float2(-0.6 * r, -0.75 * r);
        const float2 n0 = normalize(float2(b0.y - tip.y, tip.x - b0.x));
        const float2 n1 = normalize(float2(tip.y - b1.y, b1.x - tip.x));
        d = max(max(dot(q - tip, n0), dot(q - tip, n1)), -0.6 * r - q.x);
    } else if (shape == 3) {
        d = length(p) - r;
    } else {
        d = abs(length(p) - r) - 0.5 * w;
        if (shape == 2 && fract(atan2(p.y, p.x) / (2.0 * kPi) * 20.0) > 0.55)
            d = max(d, 1.0);
    }
    const float coverage = 1.0 - smoothstep(-0.5, 0.5, d);
    const float halo = 1.0 - smoothstep(-0.5, 0.5, d - 1.5 * max(w * 0.5, 1.0));
    const float a = in.color.a;
    return float4(srgb_to_linear(in.color.rgb) * coverage * a, max(coverage, halo * 0.55) * a);
}

struct GlyphQuad {
    float4 rect;  // top-left xy px, size px
    float4 uv;    // u0 v0 u1 v1
    float4 color;
};

struct GlyphOut {
    float4 position [[position]];
    float2 uv;
    float4 color [[flat]];
};

vertex GlyphOut glyph_vs(uint vid [[vertex_id]], uint iid [[instance_id]],
                         const device GlyphQuad* quads [[buffer(0)]], constant float2& viewport [[buffer(1)]])
{
    const GlyphQuad q = quads[iid];
    const float2 corner = float2(vid & 1, vid >> 1);
    GlyphOut out;
    out.position = float4(px_to_ndc(q.rect.xy + corner * q.rect.zw, viewport), 0.0, 1.0);
    out.uv = mix(q.uv.xy, q.uv.zw, corner);
    out.color = q.color;
    return out;
}

fragment float4 glyph_fs(GlyphOut in [[stage_in]], texture2d<float> atlas [[texture(0)]])
{
    constexpr sampler s(filter::linear, address::clamp_to_zero);
    const float2 texel = 1.0 / float2(atlas.get_width(), atlas.get_height());
    const float coverage = atlas.sample(s, in.uv).r;
    // Dark halo: the coverage dilated by ~2 px, so text reads on any ground.
    float halo = coverage;
    for (int i = 0; i < 8; ++i) {
        const float angle = float(i) * (kPi / 4.0);
        halo = max(halo, atlas.sample(s, in.uv + float2(cos(angle), sin(angle)) * 2.0 * texel).r);
        halo = max(halo, atlas.sample(s, in.uv + float2(cos(angle), sin(angle)) * 1.0 * texel).r);
    }
    const float a = in.color.a;
    return float4(srgb_to_linear(in.color.rgb) * coverage * a, max(coverage, halo * 0.75) * a);
}
)MSL";
}

} // namespace render

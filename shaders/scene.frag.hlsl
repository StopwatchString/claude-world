// The Earth, Moon and sky, ray traced per pixel (no meshes), so the planet is
// an exact sphere at every zoom level. Struct layouts must match
// src/render/renderer.h.
#include "atmosphere.hlsli"

struct SceneUniforms {
    float4 cam_pos;     // km, Earth-fixed; w = camera altitude (precise)
    float4 cam_right;   // w = tan(fov_x / 2)
    float4 cam_up;      // w = tan(fov_y / 2)
    float4 cam_forward; // w = exposure
    float4 sun_dir;     // w = sun angular radius (rad)
    float4 moon_pos;    // km; w = moon radius (km)
    float4x4 sky_from_world; // Earth-fixed -> J2000 celestial rotation
    float4 grid;        // x = mode (0 off, 1 degrees, 2 + minutes/seconds), y = width px, z = height px, w = scale
    float4 misc;        // x = |cam|^2 - kBottom^2 (precise), y = night light gain, z = animation clock
    float4 terrain;     // x = height exaggeration (0 = sea-level sphere), y = top of terrain (km), z = craters, w = fish
    float4 light_dir;   // the Sun; w = 2: always-day (each point lit by a sun 50 deg up in its NW, no disc)
    float4 aim;         // crosshair: xy pixels, z = 1 when detached from the centre
    float4 horse;       // North Pole horse: xyz base relative to the camera (km), w = scale (0 = none)
    float4 horse_spin;  // xyz = axis * angle, w = char
    float4 day_dims;    // map texture sizes: x = slice width, y = height, z = slices
    float4 night_dims;
    float4 height_dims;
};

struct BorderUniforms {
    int4 origin;  // point below the camera: lon, lat (2^32 units per turn); z = levels, 0 = off
    float4 east;  // local axes there; w = line half width (pixels)
    float4 north; // w = camera distance from the Earth's centre (km)
    float4 up;    // w = cos(latitude)
    float4 style; // x = reach of the tint inside a border (pixels)
};

struct BorderLevel {
    float margin_deg;
    float cell_deg;
    uint columns;
    uint rows;
    uint first_cell;
};

struct BorderSegment {
    int lon0;
    int lat0;
    int lon1;
    int lat1;
    uint countries; // right | left << 16
};

ConstantBuffer<SceneUniforms> u : register(b0, space3);
cbuffer Craters : register(b1, space3)
{
    float4 craters[64];
};
ConstantBuffer<BorderUniforms> borders : register(b2, space3);

Texture2D<float4> transmittance_tex : register(t0, space2);
SamplerState transmittance_smp : register(s0, space2);
Texture2D<float4> multiscatter_tex : register(t1, space2);
SamplerState multiscatter_smp : register(s1, space2);
Texture2DArray<float4> day_tex : register(t2, space2);
SamplerState day_smp : register(s2, space2);
Texture2DArray<float4> night_tex : register(t3, space2);
SamplerState night_smp : register(s3, space2);
Texture2DArray<float> height_tex : register(t4, space2);
SamplerState height_smp : register(s4, space2);
Texture2D<float2> height_max_tex : register(t5, space2);
SamplerState height_max_smp : register(s5, space2); // unused: SDL pairs every texture with a sampler

StructuredBuffer<BorderLevel> border_levels : register(t6, space2);
StructuredBuffer<uint> border_cells : register(t7, space2);
StructuredBuffer<BorderSegment> border_segments : register(t8, space2);
StructuredBuffer<float4> border_colors : register(t9, space2);
StructuredBuffer<float4> fish : register(t10, space2);

float3 sun_transmittance(float r, float mu)
{
    return transmittance_tex.SampleLevel(transmittance_smp, transmittance_uv(r, mu), 0.0).rgb;
}

float3 multiscatter(float r, float mu_s)
{
    const float2 uv = float2(mu_s * 0.5 + 0.5, (r - kBottom) / (kTop - kBottom));
    return multiscatter_tex.SampleLevel(multiscatter_smp, uv, 0.0).rgb;
}

// Columns a slice of a 2:1 world map owns, given the rows from pole to pole.
// The rest of its width repeats its neighbours, half on each side, so that
// filtering never runs out of map at a slice's edge (see world_map.h).
float slice_core(float4 dims, float rows)
{
    return 2.0 * rows / dims.z;
}

// ------------------------------------------------------------ scene

float hash13(float3 p)
{
    p = frac(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return frac((p.x + p.y) * p.z);
}

float3 hash33(float3 p)
{
    p = frac(p * float3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return frac((p.xxy + p.yxx) * p.zyx);
}

// Stars on a jittered 3D grid sampled on the unit direction sphere.
float3 star_layer(float3 dir, float scale, float density)
{
    const float3 p = dir * scale;
    const float3 cell = floor(p);
    float3 color = splat3(0.0);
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
        const float3 tint = lerp(float3(1.0, 0.75, 0.55), float3(0.65, 0.8, 1.0), hash13(c + 5.0));
        color += tint * brightness * (1.0 - smoothstep(0.0, 0.55, d));
    }
    return color;
}

// Equirectangular sample from a texture array whose layers are equal
// west-to-east slices of the map (see texture_loader.h). Gradients come from
// the lat/lon screen derivatives, with longitude wrapped, so neither the
// +-180 seam nor slice borders force the smallest mip level.
float3 sample_equirect(Texture2DArray<float4> tex, SamplerState s, float4 dims, float lat, float lon, float2 dlat, float2 dlon)
{
    const float slices = dims.z;
    const float u = clamp(lon / (2.0 * kPi) + 0.5, 0.0, 0.999999) * slices;
    const float v = 0.5 - lat / kPi;
    const float slice = floor(u);
    const float width = dims.x;
    const float core = slice_core(dims, dims.y);
    const float2 du = dlon / (2.0 * kPi) * slices * core / width;
    const float2 dv = -dlat / kPi;
    return tex.SampleGrad(s, float3(0.5 + (u - slice - 0.5) * core / width, v, slice), float2(du.x, dv.x), float2(du.y, dv.y)).rgb;
}

// ------------------------------------------------------------ terrain
// Ground heights (ETOPO1, grid registered: texel (i, j) is the sample at
// lon -180 + i * 360 / W, lat 90 - j * 180 / (H - 1)), R16Snorm = m / 32767,
// sliced west to east into array layers like the day texture.

static const float kSnormKm = 32.767;

// One level-0 sample (Snorm value) at global column x (wrapped) and row y.
float terrain_texel(int x, int y)
{
    const float4 dims = u.height_dims;
    const int slice_w = int(slice_core(dims, (dims.y - 1.0)));
    const int gutter = (int(dims.x) - slice_w) / 2;
    const int width = slice_w * int(dims.z);
    x = (x % width + width) % width;
    y = clamp(y, 0, int(dims.y) - 1);
    const int slice = x / slice_w;
    return height_tex.Load(int4(x - slice * slice_w + gutter, y, slice, 0)).r;
}

// Ground height (km, exaggerated) under unit direction n. `lod` is
// log2(pixel footprint / texel) and may be negative (magnified).
float terrain_height(float3 n, float lod, float exaggeration)
{
    const float4 dims = u.height_dims;
    const float slices = dims.z;
    const float h = dims.y;
    const float slice_w = slice_core(dims, h - 1.0);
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
        const float h00 = terrain_texel(int(fx), int(fy));
        const float h10 = terrain_texel(int(fx) + 1, int(fy));
        const float h01 = terrain_texel(int(fx), int(fy) + 1);
        const float h11 = terrain_texel(int(fx) + 1, int(fy) + 1);
        const float v = lerp(lerp(h00, h10, a.x), lerp(h01, h11, a.x), a.y);
        return v * kSnormKm * exaggeration;
    }
    const float slice = clamp(floor((x + 0.5) / slice_w), 0.0, slices - 1.0);
    const float2 uv = float2(0.5 + (x - (slice + 0.5) * slice_w + 0.5) / dims.x, (y + 0.5) / h);
    return height_tex.SampleLevel(height_smp, float3(uv, slice), max(lod, 0.0)).r * kSnormKm * exaggeration;
}

// ------------------------------------------------------------ craters
// Explosion craters are analytic (resolution independent) offsets added to
// the height field. Each crater is two float4: (centre direction, radius km)
// and (current depth km, scorch radius km, ground height at centre km, 0).
// Each pixel first picks the few craters its ray passes near (CraterSet),
// so the march only evaluates those.

static const int kMaxPixelCraters = 4;

struct CraterSet {
    int idx[kMaxPixelCraters];
    int count;
};

// Bowl with a raised rim; r = distance / radius. Same profile as the CPU's
// app::crater_offset_km.
float crater_profile(float r, float depth)
{
    const float bowl = r < 1.0 ? depth * (r * r - 1.0) : 0.0;
    const float x = (r - 1.0) / 0.35;
    return bowl + 0.18 * depth * exp(-x * x);
}

float crater_offset(CraterSet cs, float3 n)
{
    float h = 0.0;
    for (int k = 0; k < cs.count; ++k) {
        const float4 a = craters[cs.idx[k] * 2];
        const float4 b = craters[cs.idx[k] * 2 + 1];
        const float r = length(n - a.xyz) * kBottom / a.w;
        if (r < 2.5)
            h += crater_profile(r, b.x);
    }
    return h;
}

// Ground height (km): terrain plus craters, never below the sea surface.
float ground_height(float3 n, float lod, float exaggeration,
                    CraterSet cs)
{
    // Relief off (exaggeration 0) still shows craters, on the sea-level sphere.
    const float h = exaggeration > 0.0 ? terrain_height(n, lod, exaggeration) : 0.0;
    return cs.count > 0 ? max(h + crater_offset(cs, n), 0.0) : h;
}

// Picks the craters whose bounding sphere the ray (ro, rd) passes through.
CraterSet craters_for_ray(int total, float3 ro, float3 rd)
{
    CraterSet cs;
    cs.count = 0;
    for (int k = 0; k < total && cs.count < kMaxPixelCraters; ++k) {
        const float4 a = craters[k * 2];
        const float4 b = craters[k * 2 + 1];
        const float3 centre = a.xyz * (kBottom + b.z);
        const float radius = 2.5 * a.w + b.x;
        const float3 oc = ro - centre;
        const float bq = dot(oc, rd);
        const float cq = dot(oc, oc) - radius * radius;
        if (cq < 0.0 || (bq < 0.0 && bq * bq > cq))
            cs.idx[cs.count++] = k;
    }
    return cs;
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
// kCraters = false compiles res the crater terms (most pixels).
TerrainHit march_terrain(bool kCraters, float3 ro, float3 rd, float c, float t_sea, float shell, float exaggeration,
                         float pix_angle, CraterSet cs)
{
    const float4 dims = u.height_dims;
    TerrainHit res;
    res.t = t_sea;
    res.h = 0.0;
    res.lod = 0.0;
    const float b = dot(ro, rd);
    const float c_shell = c - shell * (2.0 * kBottom + shell);
    const float disc = b * b - c_shell;
    if (disc <= 0.0)
        return res; // misses the terrain shell, so the sea sphere too
    const float sq = sqrt(disc);
    float t0 = 0.0;
    if (c_shell > 0.0) {
        if (b >= 0.0)
            return res; // above the shell and looking away from it
        t0 = c_shell / (-b + sq); // near root, without cancellation
    }
    float t1 = -b + sq; // leaves the shell
    if (t_sea > 0.0)
        t1 = min(t1, t_sea);

    const float texel_km = 2.0 * kPi * kBottom / (2.0 * (dims.y - 1.0));
    float t = t0;
    float t_prev = t0;
    bool hit = false;
    for (int i = 0; i < 200; ++i) {
        const float q = c + t * (2.0 * b + t);                  // |p|^2 - R^2
        const float alt = q / (sqrt(kBottom * kBottom + q) + kBottom);
        const float foot = max(t * pix_angle, 1e-4);
        const float lod = log2(foot / texel_km);
        const float3 n = normalize(ro + rd * t);
        const float d = alt - (kCraters ? ground_height(n, lod, exaggeration, cs) : terrain_height(n, lod, exaggeration));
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
        float2 bound = height_max_tex.Load(int3(cell, 0)).xy * exaggeration;
        if (kCraters)
            bound = float2(1e9, max(bound.y, 1.5)); // crater walls and rims: slope bound only
        const float cell_km = 0.9 * (kPi / 180.0) * kBottom * max(cos(lat), 0.02);
        const float vert = dot(rd, n);
        const float descent = max(-vert, 0.0);
        const float horiz = sqrt(max(1.0 - vert * vert, 0.0));
        float skip = min(0.9 * d / max(descent + bound.y * horiz, 1e-3), cell_km);
        const float clear = alt - bound.x;
        if (clear > 0.0)
            skip = max(skip, min(cell_km, clear / max(descent, 1e-3)));
        t_prev = t;
        t += max(skip, foot);
        if (t >= t1)
            break;
    }
    if (!hit) {
        if (t < t1) {
            hit = true; // res of steps while skimming the ground: call it ground
        } else {
            res.t = t_sea > 0.0 ? t_sea : -1.0;
            return res;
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
        if (alt > (kCraters ? ground_height(normalize(ro + rd * mid), lod, exaggeration, cs) : terrain_height(normalize(ro + rd * mid), lod, exaggeration)))
            lo = mid;
        else
            hi = mid;
    }
    res.t = hi;
    res.lod = log2(max(hi * pix_angle, 1e-4) / texel_km);
    res.h = kCraters ? ground_height(normalize(ro + rd * hi), res.lod, exaggeration, cs)
                     : terrain_height(normalize(ro + rd * hi), res.lod, exaggeration);
    return res;
}

// Surface normal of the height field at unit direction n (world frame).
float3 terrain_normal(float3 n, float lod, float exaggeration,
                      CraterSet cs)
{
    const float texel = 2.0 * kPi / 21600.0; // ETOPO1 spacing (radians)
    // Terrain slope over at least a texel (finer steps would show the creases
    // of bilinear filtering at texel edges); crater slope over a pixel.
    const float delta = max(texel * exp2(max(lod, 0.0)), 5e-7);
    const float3 east = normalize(float3(-n.y, n.x, 0.0) + float3(1e-9, 0.0, 0.0));
    const float3 north = cross(n, east);
    float2 grad = splat2(0.0);
    if (exaggeration > 0.0) {
        const float he = terrain_height(normalize(n + east * delta), lod, exaggeration);
        const float hw = terrain_height(normalize(n - east * delta), lod, exaggeration);
        const float hn = terrain_height(normalize(n + north * delta), lod, exaggeration);
        const float hs = terrain_height(normalize(n - north * delta), lod, exaggeration);
        const float span = 2.0 * delta * kBottom; // km
        grad = float2(he - hw, hn - hs) / span;
    }
    if (cs.count > 0) {
        const float dc = max(texel * exp2(lod), 5e-7);
        const float cspan = 2.0 * dc * kBottom;
        grad += float2(crater_offset(cs, normalize(n + east * dc)) - crater_offset(cs, normalize(n - east * dc)),
                       crater_offset(cs, normalize(n + north * dc)) - crater_offset(cs, normalize(n - north * dc))) /
                cspan;
    }
    return normalize(n - east * grad.x - north * grad.y);
}

// ------------------------------------------------------------ the horse
// A small toy horse standing on the North Pole, as a signed distance field
// in its own frame (metres; x forward, y left, z up), ray marched only for
// pixels whose ray passes its bounding sphere.

float sd_capsule(float3 p, float3 a, float3 b, float r)
{
    const float3 pa = p - a;
    const float3 ba = b - a;
    const float h = clamp(dot(pa, ba) / dot(ba, ba), 0.0, 1.0);
    return length(pa - ba * h) - r;
}

float sd_ellipsoid(float3 p, float3 r)
{
    const float k0 = length(p / r);
    const float k1 = length(p / (r * r));
    return k0 * (k0 - 1.0) / k1;
}

float smin(float a, float b, float k)
{
    const float h = clamp(0.5 + 0.5 * (b - a) / k, 0.0, 1.0);
    return lerp(b, a, h) - k * h * (1.0 - h);
}

// x = distance (m), y = material: 0 coat, 1 mane/tail/hooves, 2 eyes, 3 blaze,
// 4 the crossed-res eyes of a dead horse.
float2 horse_sdf(float3 p, float time, bool dead)
{
    const float bob = 0.07 * sin(time * 1.7);
    const float swish = 0.18 * sin(time * 2.3);
    float coat = sd_ellipsoid(p - float3(0.0, 0.0, 1.3), float3(1.05, 0.42, 0.48));
    // Dead: the neck hangs limp, level with the back it lies on.
    const float3 neck = dead ? float3(1.4, 0.0, 1.55) : float3(1.15, 0.0, 2.15 + bob);
    const float3 poll = dead ? float3(1.45, 0.0, 1.58) : float3(1.15, 0.0, 2.2 + bob);
    const float3 nose = dead ? float3(1.98, 0.0, 1.5) : float3(1.62, 0.0, 1.92 + bob);
    coat = smin(coat, sd_capsule(p, float3(0.75, 0.0, 1.45), neck, 0.21), 0.12);
    coat = smin(coat, sd_capsule(p, poll, nose, 0.17), 0.08);
    float hooves = 1e9;
    for (int i = 0; i < 4; ++i) {
        const float x = (i & 1) != 0 ? 0.68 : -0.68;
        const float y = (i & 2) != 0 ? 0.22 : -0.22;
        coat = smin(coat, sd_capsule(p, float3(x, y, 1.15), float3(x * 1.04, y, 0.12), 0.095), 0.1);
        hooves = min(hooves, sd_capsule(p, float3(x * 1.04, y, 0.16), float3(x * 1.04, y, 0.05), 0.11));
    }
    for (int side = -1; side <= 1; side += 2) {
        const float y = 0.09 * float(side);
        const float3 ear = dead ? float3(1.36, y * 1.7, 1.6) : float3(1.12, y, 2.38 + bob);
        const float3 tip = dead ? float3(1.18, y * 3.2, 1.68) : float3(1.05, y * 1.3, 2.62 + bob);
        coat = min(coat, sd_capsule(p, ear, tip, 0.045));
    }
    const float mane = sd_capsule(p, float3(0.66, 0.0, dead ? 1.66 : 1.8),
                                  dead ? float3(1.35, 0.0, 1.7) : float3(1.03, 0.0, 2.45 + bob), 0.09);
    const float tail = sd_capsule(p, float3(-1.0, 0.0, 1.5), float3(-1.32, swish, 0.75), 0.085);
    const float dark = min(min(mane, tail), hooves);
    float eyes;
    if (dead) {
        const float3 q = float3(p.x, abs(p.y), p.z) - float3(1.66, 0.165, 1.55);
        eyes = min(sd_capsule(q, float3(-0.08, 0.0, -0.08), float3(0.08, 0.0, 0.08), 0.028),
                   sd_capsule(q, float3(-0.08, 0.0, 0.08), float3(0.08, 0.0, -0.08), 0.028));
    } else {
        eyes = min(length(p - float3(1.34, 0.15, 2.2 + bob)), length(p - float3(1.34, -0.15, 2.2 + bob))) - 0.045;
    }
    float2 res = float2(coat, (dead ? p.x > 1.86 : p.x > 1.5 && p.z > 1.85 + bob) ? 3.0 : 0.0);
    if (dark < res.x)
        res = float2(dark, 1.0);
    if (eyes < res.x)
        res = float2(eyes, dead ? 4.0 : 2.0);
    return res;
}

// Rotates v by the axis-angle vector `aa` (Rodrigues).
float3 rotate_aa(float3 v, float3 aa)
{
    const float angle = length(aa);
    if (angle < 1e-6)
        return v;
    const float3 k = aa / angle;
    const float c = cos(angle);
    return v * c + cross(k, v) * sin(angle) + k * dot(k, v) * (1.0 - c);
}

// Distance (km) along rd (from the camera) to the horse, or -1. `base`
// is where the feet would be standing; `spin` tumbles it about its body.
// Fills `material` and the world-frame normal.
float trace_horse(float3 rd, float4 horse, float3 spin, float time, bool dead, float pix_angle, inout float material,
                  inout float3 normal)
{
    const float s = horse.w;
    const float3 base = horse.xyz;
    const float3 pivot = float3(0.0, 0.0, 1.4e-3 * s); // body centre above the feet
    const float3 centre = base + pivot; // tumbles about here
    const float radius = 2.4e-3 * s;
    const float bq = dot(-centre, rd);
    const float cq = dot(centre, centre) - radius * radius;
    const float disc = bq * bq - cq;
    if (disc <= 0.0)
        return -1.0;
    const float t0 = max(-bq - sqrt(disc), 0.0);
    const float t1 = -bq + sqrt(disc);
    if (t1 <= 0.0 || radius < t0 * pix_angle * 0.5)
        return -1.0; // behind, or smaller than half a pixel
    float t = t0;
    for (int i = 0; i < 96 && t < t1; ++i) {
        // Horse metres, undoing the tumble about the body centre.
        const float3 p = (rotate_aa(rd * t - centre, -spin) + pivot) * (1000.0 / s);
        const float2 h = horse_sdf(p, time, dead);
        if (h.x < 0.002) {
            material = h.y;
            const float e = 0.004;
            normal = rotate_aa(normalize(float3(horse_sdf(p + float3(e, 0, 0), time, dead).x - horse_sdf(p - float3(e, 0, 0), time, dead).x,
                                      horse_sdf(p + float3(0, e, 0), time, dead).x - horse_sdf(p - float3(0, e, 0), time, dead).x,
                                      horse_sdf(p + float3(0, 0, e), time, dead).x - horse_sdf(p - float3(0, 0, e), time, dead).x)), spin);
            return t;
        }
        t += h.x * s * 1e-3;
    }
    return -1.0;
}

// ------------------------------------------------------------ the fish
// Giant koi seen from above through the water: painted on the sea surface,
// so they never rise into the camera or cover land.

struct FishSample {
    float3 albedo;
    float cover; // 0..1
    float3 lean; // added to the surface normal: rounds the back
};

// The fish covering the sea at the unit direction `n`. `pixel` = change of n
// per pixel. `fish`: three float4 each, see FrameParams::fish.
FishSample fish_at(int count, float3 n, float pixel)
{
    FishSample res = {float3(0.0, 0.0, 0.0), 0.0, float3(0.0, 0.0, 0.0)};
    for (int i = 0; i < count; ++i) {
        const float4 a = fish[i * 3];
        const float4 b = fish[i * 3 + 1];
        const float4 c = fish[i * 3 + 2];
        const float3 v = (n - a.xyz) * (kBottom / a.w); // in body lengths
        if (dot(v, v) > 0.4)
            continue;
        const float3 left = cross(a.xyz, b.xyz);
        const float s = 0.5 - dot(v, b.xyz); // 0 nose .. 1 tail tip
        // The swimming wave runs from head to tail and grows on the way.
        const float sway = 0.012 + 0.065 * s * s;
        const float y = dot(v, left) - sway * sin(b.w - 5.5 * s);
        const float ay = abs(y);
        const float aa = max(pixel * kBottom / a.w, 1e-4);

        // Signed distances (roughly), in body lengths.
        const float width = max(0.30 * sqrt(max(s, 0.0)) * (1.0 - s / 0.82), 0.016);
        const float body = max(max(ay - width, -s), s - 0.84);
        const float fan = 0.016 + 0.6 * max(s - 0.78, 0.0);
        const float tail = max(max(ay - fan, 0.78 - s), s - (0.92 + 0.5 * ay)); // forked
        const float flap = 0.02 * sin(b.w * 2.0 + 1.0);
        const float2 f = float2(s - 0.33 - flap, ay - 0.135);
        const float2 g = float2(f.x * 0.77 - f.y * 0.64, f.x * 0.64 + f.y * 0.77);
        const float pectoral = (length(g / float2(0.035, 0.085)) - 1.0) * 0.035;
        const float2 h = float2(s - 0.60, ay - 0.06);
        const float2 k = float2(h.x * 0.77 - h.y * 0.64, h.x * 0.64 + h.y * 0.77);
        const float pelvic = (length(k / float2(0.02, 0.05)) - 1.0) * 0.02;
        const float fins = min(tail, min(pectoral, pelvic));
        const float in_body = 1.0 - smoothstep(-aa, aa, body);
        const float in_fins = 1.0 - smoothstep(-aa, aa, fins);
        const float cover = max(in_body, in_fins * 0.75);
        if (cover <= res.cover)
            continue;

        const float blotch = sin(s * 13.0 + 5.0 * a.w) + sin(y * 31.0 + s * 7.0 + a.w) * 0.8;
        float3 back = lerp(c.rgb, float3(0.85, 0.82, 0.76), c.w * smoothstep(-0.1, 0.1, blotch));
        // Scales, once they are a few pixels across.
        const float2 cell = float2(s * 45.0, y * 45.0);
        const float row = floor(cell.x);
        const float2 q = float2(frac(cell.x), frac(cell.y + 0.5 * fmod(row, 2.0)) - 0.5);
        const float rim = 1.0 - smoothstep(0.0, 0.12, abs(length(q) - 0.6));
        back *= 1.0 - 0.3 * rim * smoothstep(0.2, 0.28, s) * (1.0 - smoothstep(0.1, 0.3, aa * 45.0));
        // Dorsal fin: a darker ridge along the back.
        const float dorsal = max(ay - 0.012, abs(s - 0.42) - 0.15);
        back *= 1.0 - 0.55 * (1.0 - smoothstep(-aa, aa, dorsal));
        const float eye = length(float2(s - 0.075, ay - 0.056)) - 0.014;
        back = lerp(back, splat3(0.01), 1.0 - smoothstep(-aa, aa, eye));
        const float rays = 0.8 + 0.2 * sin(y / max(s - 0.7, 0.05) * 40.0);
        res.albedo = lerp(c.rgb * 0.7 * rays, back, in_body);
        res.cover = cover;
        res.lean = left * (0.7 * clamp(y / width, -1.0, 1.0) * in_body);
    }
    return res;
}

// Crosshair: ring with a centre dot and four ticks, `s` = UI scale.
float reticle_mask(float2 c, float s, float ring_r)
{
    const float dist = length(c);
    const float ring = 1.0 - smoothstep(0.75 * s, 1.75 * s, abs(dist - ring_r * s));
    const float lo = (ring_r + 4.0) * s;
    const float hi = (ring_r + 13.0) * s;
    const float cross_h = (abs(c.y) < 0.9 * s && abs(c.x) > lo && abs(c.x) < hi) ? 1.0 : 0.0;
    const float cross_v = (abs(c.x) < 0.9 * s && abs(c.y) > lo && abs(c.y) < hi) ? 1.0 : 0.0;
    const float dot_c = 1.0 - smoothstep(1.2 * s, 2.0 * s, dist);
    return max(max(ring, dot_c), max(cross_h, cross_v));
}

// Always-day lighting: a sun 50 degrees up in the north-west of `nd`.
static const float kAlwaysDayMu = 0.766;
// The camera's north-west (a fixed direction at the poles).
float3 sun_heading(float3 camera_up)
{
    float3 east = cross(float3(0.0, 0.0, 1.0), camera_up);
    east = length(east) > 1e-4 ? normalize(east) : float3(0.0, 1.0, 0.0);
    return normalize(cross(camera_up, east) - east);
}

// Always-day Sun over the point `nd`: 50 degrees up, toward `heading` laid
// into the local horizontal (smooth everywhere but the far limb).
float3 local_sun(float3 nd, float3 heading)
{
    const float3 h = heading - nd * dot(heading, nd);
    const float len = length(h);
    return normalize(nd * kAlwaysDayMu + (len > 1e-6 ? h / len : splat3(0.0)) * 0.643);
}

float wrap_pi(float a) { return a - 2.0 * kPi * round(a / (2.0 * kPi)); }

// 1 on a stroke at multiples of `step` (same units as `value`), 0 elsewhere,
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

// ------------------------------------------------------------ country borders
// Each pixel finds the nearest border and which side of it it is on, and
// takes that side's color: neighbours split the stroke down the middle and
// cannot overlap. Distances are measured in screen pixels on the plane of the
// ground under the pixel, so lines lie on the terrain at an even width.

float2 angle_offset(int lon, int lat, int2 origin)
{
    // Unsigned subtraction wraps, so the antimeridian needs no special case.
    return float2(asint(uint2(asuint(lon), asuint(lat)) - asuint(origin)));
}

float2 border_px(float2 km, float2 px_east, float2 px_north) { return px_east * km.x + px_north * km.y; }

// Border color (premultiplied) at the ground point ro + rd * t with surface
// normal `ground_n`. drdx/drdy: change of rd per pixel.
float4 country_border(float3 ro, float3 rd,
                      float t, float3 ground_n, float3 drdx, float3 drdy)
{
    const float kUnit = 2.0 * kPi / 4294967296.0;
    const float half_px = borders.east.w;

    // Position as an offset from the point below the camera: exact close up,
    // where 32-bit world coordinates are only good to half a metre.
    const float3 d = rd * t;
    const float sin0 = borders.up.z;
    const float cos0 = borders.up.w;
    const float e = dot(d, borders.east.xyz);
    const float n = dot(d, borders.north.xyz);
    const float r = borders.north.w + dot(d, borders.up.xyz);
    const float axis0 = r * cos0 - n * sin0;    // from the polar axis, along the camera's meridian
    const float axis = length(float2(e, axis0));
    const float bulge = e * e / max(axis + abs(axis0), 1e-6) + max(-2.0 * axis0, 0.0); // axis - axis0
    const float2 here = float2(atan2(e, axis0), atan2(n - bulge * sin0, r + bulge * cos0)); // radians

    // Ground movement per pixel (km east, km north), and its inverse.
    const float3 p = ro + d;
    const float3 up = normalize(p);
    const float3 east = normalize(float3(-p.y, p.x, 0.0) + float3(0.0, 1e-9, 0.0));
    const float3 north = cross(up, east);
    // Slopes seen edge-on would smear the stroke into specks: stretch it at most
    // 2.5 times as much as level ground there would.
    const float facing = min(min(dot(rd, ground_n), 0.4 * dot(rd, up)), -0.03);
    const float3 dpx = t * (drdx - rd * (dot(drdx, ground_n) / facing));
    const float3 dpy = t * (drdy - rd * (dot(drdy, ground_n) / facing));
    const float2 jx = float2(dot(dpx, east), dot(dpx, north));
    const float2 jy = float2(dot(dpy, east), dot(dpy, north));
    const float det = jx.x * jy.y - jx.y * jy.x;
    if (abs(det) < 1e-20)
        return splat4(0.0);
    const float2 px_east = float2(jy.y, -jx.y) / det; // pixels per km east
    const float2 px_north = float2(-jy.x, jx.x) / det;

    // The finest level whose cells list everything the glow can reach. Far
    // res, where even the coarsest falls short, the glow narrows instead.
    const float px_deg = sqrt(dot(jx, jx) + dot(jy, jy)) / kBottom * 180.0 / kPi;
    const float reach_px = min(borders.style.x, border_levels[borders.origin.z - 1].margin_deg / px_deg * 0.999);
    if (reach_px < half_px + 1.0)
        return splat4(0.0);
    const float need_deg = reach_px * px_deg;
    int level = 0;
    while (level < borders.origin.z && border_levels[level].margin_deg < need_deg)
        ++level;
    if (level == borders.origin.z)
        return splat4(0.0);
    const BorderLevel grid = border_levels[level];
    const float lat = asin(clamp(up.z, -1.0, 1.0));
    const float lon = atan2(p.y, p.x);
    const uint col = min(uint((lon * 180.0 / kPi + 180.0) / grid.cell_deg), grid.columns - 1);
    const uint row = min(uint((lat * 180.0 / kPi + 90.0) / grid.cell_deg), grid.rows - 1);
    const uint cell = grid.first_cell + row * grid.columns + col;

    const float2 km = float2(kBottom * cos(lat), kBottom);
    float best = reach_px * reach_px;
    float best_turn = 0.0;
    float side = 0.0;
    uint pair = 0;
    for (uint i = border_cells[cell]; i < border_cells[cell + 1]; ++i) {
        const BorderSegment s = border_segments[border_cells[uint(borders.origin.w) + i]];
        const float2 p0 = border_px((angle_offset(s.lon0, s.lat0, borders.origin.xy) * kUnit - here) * km, px_east, px_north);
        const float2 p1 = border_px((angle_offset(s.lon1, s.lat1, borders.origin.xy) * kUnit - here) * km, px_east, px_north);
        const float2 dir = p1 - p0;
        const float along = -dot(p0, dir) / max(dot(dir, dir), 1e-12);
        const float2 q = along <= 0.0 ? p0 : along >= 1.0 ? p1 : p0 + dir * along;
        const float dist2 = dot(q, q);
        if (dist2 > best)
            continue;
        // At a corner both segments are equally near. The one seen more
        // squarely tells the side correctly.
        const float turn = (dir.x * -q.y + dir.y * q.x) / max(length(dir) * length(q), 1e-12);
        if (dist2 == best && abs(turn) <= abs(best_turn))
            continue;
        best = dist2;
        best_turn = turn;
        side = turn;
        pair = s.countries;
    }
    if (pair == 0)
        return splat4(0.0);

    // to_px may mirror the map; `det` says whether it does.
    const bool left = (side > 0.0) == (det > 0.0);
    const float4 own = border_colors[left ? pair >> 16 : pair & 0xffff];
    const float4 other = border_colors[left ? pair & 0xffff : pair >> 16];
    const float dist = sqrt(best);
    const float4 stroke = lerp(other, own, saturate(0.5 + dist));
    const float body = 1.0 - smoothstep(half_px - 0.5, half_px + 0.5, dist);
    // A tint of the country's color fading inland from its border.
    const float fade = 1.0 - dist / reach_px;
    const float glow = own.a * 0.5 * fade * fade;
    const float a = stroke.a * body;
    return float4(stroke.rgb * body + own.rgb * glow * (1.0 - a), a + glow * (1.0 - a));
}

float3 aces(float3 x)
{
    return saturate((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14));
}

float4 main(float4 frag_pos : SV_Position) : SV_Target0
{
    const float2 size = u.grid.yz;
    const float2 ndc = float2(frag_pos.x / size.x * 2.0 - 1.0, 1.0 - frag_pos.y / size.y * 2.0);
    const float3 rd = normalize(u.cam_forward.xyz + ndc.x * u.cam_right.w * u.cam_right.xyz +
                                ndc.y * u.cam_up.w * u.cam_up.xyz);
    const float3 ro = u.cam_pos.xyz;
    const bool always_day = u.light_dir.w > 1.5;
    const float3 day_heading = sun_heading(normalize(ro));
    const float3 sun = always_day ? local_sun(normalize(ro), day_heading) : u.sun_dir.xyz;
    const float exposure = u.cam_forward.w;

    // --- what does the ray hit?
    const float exaggeration = u.terrain.x;
    const float pix_angle = 2.0 * u.cam_up.w / size.y; // radians per pixel
    float t_ground = ray_sphere_c(ro, rd, u.misc.x);
    float ground_h = 0.0;
    float ground_lod = 0.0;
    const CraterSet cs = craters_for_ray(int(u.terrain.z), ro, rd);
    if (exaggeration > 0.0 || cs.count > 0) {
        TerrainHit th;
        if (cs.count > 0)
            th = march_terrain(true, ro, rd, u.misc.x, t_ground, u.terrain.y, exaggeration, pix_angle, cs);
        else
            th = march_terrain(false, ro, rd, u.misc.x, t_ground, u.terrain.y, exaggeration, pix_angle, cs);
        t_ground = th.t;
        ground_h = th.h;
        ground_lod = th.lod;
    }
    const float3 moon_rel = ro - u.moon_pos.xyz;
    const float t_moon = ray_sphere(moon_rel, rd, u.moon_pos.w);
    const bool hits_ground = t_ground > 0.0;
    float horse_material = 0.0;
    float3 horse_normal = float3(0.0, 0.0, 1.0);
    float t_horse = -1.0;
    if (u.horse.w > 0.0)
        t_horse = trace_horse(rd, u.horse, u.horse_spin.xyz, u.horse_spin.w > 0.0 ? 0.0 : u.misc.z,
                              u.horse_spin.w > 0.0, pix_angle, horse_material, horse_normal);
    const bool hits_horse = t_horse > 0.0 && (!hits_ground || t_horse < t_ground);

    // --- beyond the atmosphere: stars (faded by sky brightness later),
    // and the Sun disc or the Moon, which are never faded.
    float3 stars = splat3(0.0);
    float3 bodies = splat3(0.0);
    if (!hits_ground && !hits_horse) {
        if (t_moon > 0.0) {
            const float3 p = moon_rel + rd * t_moon;
            const float3 n = normalize(p);
            const float maria = 0.75 + 0.25 * sin(n.x * 7.0 + 1.3) * sin(n.y * 5.0 + 0.4) * sin(n.z * 6.0 + 2.1);
            bodies = splat3(0.12) * maria / kPi * saturate(dot(n, sun));
        } else {
            const float3 sky = normalize(mul(u.sky_from_world, float4(rd, 0.0)).xyz);
            const float3 galactic_pole = float3(-0.8677, -0.1981, 0.4560);
            const float off_plane = dot(sky, galactic_pole) * 3.5;
            const float band = exp(-off_plane * off_plane);
            stars = float3(0.004, 0.006, 0.015) + float3(0.025, 0.03, 0.06) * band;
            stars += star_layer(sky, 220.0, 0.035);
            stars += star_layer(sky, 520.0, 0.02 + 0.03 * band) * 0.6;
            stars *= 0.6 / exposure; // display-referred: same look at any exposure

            const float angle = acos(clamp(dot(rd, sun), -1.0, 1.0));
            const float px = fwidth(angle);
            const float angle_sun = acos(clamp(dot(rd, u.sun_dir.xyz), -1.0, 1.0));
            const float disc = 1.0 - smoothstep(u.sun_dir.w - px, u.sun_dir.w + px, angle_sun);
            bodies = float3(1.0, 0.97, 0.92) * disc * 4000.0 * (always_day ? 0.0 : 1.0);
        }
    }

    // --- atmosphere segment along the ray (Hillaire per-pixel ray march)
    float3 lum = splat3(0.0);
    float3 throughput = splat3(1.0);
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
    if (hits_horse)
        t_end = t_horse;
    else if (hits_ground)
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
            const float mu_s = always_day ? kAlwaysDayMu : dot(p / pr, sun);
            const float shadow = always_day || ray_sphere(p, sun, kBottom) <= 0.0 ? 1.0 : 0.0;
            const float3 t_sun = sun_transmittance(pr, mu_s);
            const float3 scat = m.rayleigh + m.mie;
            const float3 s_in = shadow * t_sun * (m.rayleigh * ph_r + m.mie * ph_m) +
                                multiscatter(pr, mu_s) * scat;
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
    float2 dlat = splat2(0.0);
    float2 dlon = splat2(0.0);
    float3 ground_n = float3(0.0, 0.0, 1.0);
    if (hits_horse) {
        const float3 hn = horse_normal;
        const float mu = dot(float3(0.0, 0.0, 1.0), sun);
        const float3 t_sun = sun_transmittance(kBottom, mu);
        const float3 sky_light = multiscatter(kBottom, mu) * 2.0 * kPi;
        const float3 coat = horse_material > 3.5 ? splat3(0.8)
                            : horse_material > 2.5 ? float3(0.85, 0.82, 0.78)
                            : horse_material > 1.5 ? splat3(0.01)
                            : horse_material > 0.5 ? float3(0.05, 0.035, 0.025)
                                                   : float3(0.42, 0.2, 0.07);
        const float3 albedo = lerp(coat, float3(0.025, 0.02, 0.018),
                                  horse_material > 3.5 ? 0.0 : u.horse_spin.w); // scorched
        const float lit = saturate(dot(hn, sun)) * smoothstep(-0.02, 0.04, mu);
        // A faint glow so the horse is findable in the polar night.
        surface = albedo / kPi * (t_sun * lit + sky_light * 0.3 * (0.5 + 0.5 * hn.z)) +
                  albedo * 0.02 / exposure;
    } else if (hits_ground) {
        const float3 p = ro + rd * t_ground;
        const float3 n = normalize(p);
        ground_n = n;
        lat = asin(clamp(n.z, -1.0, 1.0));
        lon = atan2(n.y, n.x);
        dlat = float2(ddx(lat), ddy(lat));
        dlon = float2(wrap_pi(ddx(lon)), wrap_pi(ddy(lon)));
        float3 albedo = sample_equirect(day_tex, day_smp, u.day_dims, lat, lon, dlat, dlon);
        // The map's last rows near a pole put each longitude on its own
        // texel (radial wedges up close): blend to the ring average there.
        if (abs(lat) > kPi / 2.0 - 0.0175) {
            float3 ring = splat3(0.0);
            const float ring_lat = sign(lat) * (kPi / 2.0 - 0.0175);
            for (int k = 0; k < 12; ++k)
                ring += sample_equirect(day_tex, day_smp, u.day_dims, ring_lat, (float(k) / 12.0 - 0.5) * 2.0 * kPi,
                                        float2(0.002, 0.0), float2(0.0, 0.03)) / 12.0;
            albedo = lerp(albedo, ring, smoothstep(kPi / 2.0 - 0.0175, kPi / 2.0 - 0.006, abs(lat)));
        }
        // Craters: charred floor, pale ejecta with rays, ragged scorch edge.
        for (int k = 0; k < int(u.terrain.z); ++k) {
            const float4 a = craters[k * 2];
            const float4 b = craters[k * 2 + 1];
            const float3 v = n - a.xyz;
            if (dot(v, v) * kBottom * kBottom > 1.6 * b.y * b.y)
                continue;
            const float r = length(v) * kBottom / a.w; // in crater radii
            float3 e = cross(float3(0.0, 0.0, 1.0), a.xyz);
            e = length(e) > 1e-6 ? normalize(e) : float3(0.0, 1.0, 0.0);
            const float ang = atan2(dot(v, cross(a.xyz, e)), dot(v, e));
            const float rag = 0.5 * sin(7.0 * ang + a.x * 40.0) + 0.3 * sin(13.0 * ang + 1.7) + 0.2 * sin(29.0 * ang + 0.4);
            const float scorch_r = b.y / a.w * (0.8 + 0.18 * rag);
            const float burn = 1.0 - smoothstep(0.55 * scorch_r, scorch_r, r);
            // Uneven rays: a few long streaks over a short blanket.
            const float streak = sin(5.0 * ang + 11.0 * a.z) * sin(11.0 * ang + 2.0) * sin(17.0 * ang + 7.0 * a.x);
            const float reach = 1.35 + 0.25 * rag + 1.4 * saturate(streak * 3.0);
            const float ejecta = smoothstep(0.85, 1.02, r) * (1.0 - smoothstep(0.6 * reach, reach, r)) *
                                 (0.45 + 0.55 * saturate(0.5 + streak * 2.0));
            const float floor_char = 1.0 - smoothstep(0.1, 0.8, r);
            albedo = lerp(albedo, float3(0.05, 0.045, 0.04), burn * 0.8);
            albedo = lerp(albedo, float3(0.34, 0.31, 0.27), ejecta * 0.5);
            albedo = lerp(albedo, float3(0.03, 0.026, 0.022), floor_char * 0.6);
        }
        // Fish: only where the ground is the sea.
        const float n_pixel = max(length(ddx(n)), length(ddy(n)));
        FishSample swimmer = fish_at(int(u.terrain.w), n, n_pixel);
        swimmer.cover *= 0.9 * (1.0 - smoothstep(0.0, 0.01, ground_h));
        albedo = lerp(albedo, swimmer.albedo, swimmer.cover);
        const float3 lights = sample_equirect(night_tex, night_smp, u.night_dims, lat, lon, dlat, dlon);
        const float3 gsun = always_day ? local_sun(n, day_heading) : sun;
        const float mu_s = dot(n, gsun);
        const float3 t_sun = sun_transmittance(kBottom + ground_h, mu_s);
        const float3 sky_light = multiscatter(kBottom + ground_h, mu_s) * 2.0 * kPi; // rough skylight
        // Relief lighting: slopes facing the Sun brighten, away darken. The
        // geometric terminator (mu_s) still decides day and night.
        float sun_term = saturate(mu_s);
        float sky_term = 1.0;
        if (exaggeration > 0.0 || cs.count > 0) {
            const float3 tn = terrain_normal(n, ground_lod, exaggeration, cs);
            ground_n = tn;
            sun_term = saturate(dot(tn, gsun)) * smoothstep(-0.02, 0.04, mu_s);
            sky_term = 0.5 + 0.5 * dot(tn, n);
        }
        if (swimmer.cover > 0.0) {
            const float round_back = saturate(dot(normalize(n + swimmer.lean), gsun)) * smoothstep(-0.02, 0.04, mu_s);
            sun_term = lerp(sun_term, round_back, swimmer.cover);
        }
        surface = albedo / kPi * (t_sun * sun_term + sky_light * 0.25 * sky_term);
        const float night = 1.0 - smoothstep(-0.12, 0.05, mu_s);
        surface += lights * lights * u.misc.y * night / exposure;
        // A faint glow, so the fish can be found at night.
        surface += swimmer.albedo * swimmer.cover * 0.03 * night / exposure;
    }

    float3 color = lum + throughput * surface;
    color = aces(color * exposure);

    // --- country borders (display space, like the grid)
    if (hits_ground && !hits_horse && borders.origin.z > 0) {
        const float3 view = u.cam_forward.xyz + ndc.x * u.cam_right.w * u.cam_right.xyz +
                            ndc.y * u.cam_up.w * u.cam_up.xyz;
        const float3 vx = u.cam_right.xyz * (2.0 * u.cam_right.w / size.x);
        const float3 vy = u.cam_up.xyz * (-2.0 * u.cam_up.w / size.y);
        const float inv = 1.0 / length(view);
        const float4 stroke = country_border(ro, rd, t_ground, ground_n, (vx - rd * dot(vx, rd)) * inv,
                                           (vy - rd * dot(vy, rd)) * inv);
        color = color * (1.0 - stroke.a) + stroke.rgb;
    }

    // --- lat/long grid (display space, so it stays crisp)
    if (hits_ground && !hits_horse && u.grid.x > 0.5) {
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
        color = lerp(color, float3(1.0, 0.55, 0.85), seconds * 0.35); // arc-seconds: pink
        color = lerp(color, float3(0.35, 0.9, 1.0), minutes * 0.45);  // arc-minutes: cyan
        color = lerp(color, float3(0.95, 0.95, 1.0), deg * 0.6);      // degrees: white
        color = lerp(color, float3(1.0, 0.8, 0.3), major * 0.85);     // equator, prime meridian
    }

    // --- crosshair. Attached: one reticle at the centre (the orbit pivot).
    // Detached: the crosshair is where it was aimed, and the pivot is a
    // small dim mark at the centre.
    const float ui = u.grid.w;
    if (u.aim.z > 0.5) {
        const float pivot = reticle_mask(frag_pos.xy - size * 0.5, ui * 0.6, 6.0);
        color = lerp(color, float3(1.0, 0.75, 0.55), pivot * 0.45);
        const float aim = reticle_mask(frag_pos.xy - u.aim.xy, ui, 9.0);
        color = lerp(color, float3(1.0, 0.15, 0.1), aim * 0.95);
    } else {
        const float reticle = reticle_mask(frag_pos.xy - size * 0.5, ui, 9.0);
        color = lerp(color, float3(1.0, 0.35, 0.2), reticle * 0.9);
    }

    return float4(color, 1.0);
}

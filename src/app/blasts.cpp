#include "app/blasts.h"

#include <algorithm>
#include <cmath>

namespace app {

namespace {

constexpr double kTau = 6.283185307179586;
constexpr double kChargeLife = 5.0;
constexpr double kChargeSize = 0.2;       ///< crater radius / aim distance
constexpr double kChargeMaxDepthKm = 4.4; ///< keeps the rims of huge craters mountain-sized
constexpr double kNukeLife = 42.0;
constexpr double kNukeCloudTopKm = 7.0;
constexpr double kSoundKmPerS = 0.34;

/// @brief A sprite in the world before projection.
struct Sprite {
    simd_double3 pos;   ///< km
    double radius_km;
    simd_float4 color;  ///< sRGB, straight alpha
    render::MarkerShape shape;
    float intensity;    ///< glow strength
    float seed;         ///< puff shape
};

/// @brief Deterministic random number in [0, 1) for particle `i`, value `k`.
double rand01(const uint32_t seed, const uint32_t i, const uint32_t k)
{
    uint32_t h = seed * 0x9E3779B9u ^ (i * 0x85EBCA6Bu) ^ (k * 0xC2B2AE35u);
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    h ^= h >> 16;
    return static_cast<double>(h) / 4294967296.0;
}

/// @brief Fire colour ramp: white-hot (0) through yellow and orange to dull red (1).
simd_float3 fire(const double u)
{
    const simd_float3 stops[] = {
        simd_make_float3(1.0f, 0.97f, 0.88f), simd_make_float3(1.0f, 0.82f, 0.35f),
        simd_make_float3(1.0f, 0.45f, 0.1f), simd_make_float3(0.55f, 0.12f, 0.04f)};
    const double x = std::clamp(u, 0.0, 1.0) * 3.0;
    const int32_t i = std::min(static_cast<int32_t>(x), 2);
    return simd_mix(stops[i], stops[i + 1], static_cast<float>(x - i));
}

double smoothstep(const double a, const double b, const double x)
{
    const double t = std::clamp((x - a) / (b - a), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

/// @brief World point at local offsets (km) from the impact.
simd_double3 local(const Blast& b, const double x, const double y, const double z)
{
    return b.ground + b.east * x + b.north * y + b.up * z;
}

/// @brief Random unit direction in the upper hemisphere, biased upward by `lift`.
simd_double3 spray_dir(const Blast& b, const uint32_t i, const double lift)
{
    const double az = kTau * rand01(b.seed, i, 1);
    const double el = std::asin(std::pow(rand01(b.seed, i, 2), 1.0 / (1.0 + lift)));
    return b.east * (std::cos(el) * std::cos(az)) + b.north * (std::cos(el) * std::sin(az)) + b.up * std::sin(el);
}

/// @brief How much sunlight reaches the blast (smoke is dark at night).
float daylight(const Blast& b, const render::FrameParams& frame)
{
    if (frame.always_day)
        return 1.0f;
    const simd_double3 sun = simd_make_double3(frame.sun_dir.x, frame.sun_dir.y, frame.sun_dir.z);
    return static_cast<float>(0.08 + 0.92 * smoothstep(-0.12, 0.15, simd_dot(simd_normalize(sun), b.up)));
}

simd_float4 with_alpha(const simd_float3 c, const double a)
{
    return simd_make_float4(c, static_cast<float>(std::clamp(a, 0.0, 1.0)));
}

void charge_sprites(const Blast& b, const float light, std::vector<Sprite>& out)
{
    const double t = b.age_s;
    const double s = b.scale_km;
    const simd_float3 white = simd_make_float3(1.0f, 0.95f, 0.85f);
    const render::MarkerShape glow = render::MarkerShape::Glow;
    const render::MarkerShape puff = render::MarkerShape::Puff;
    if (t < 0.12)
        out.emplace_back(Sprite{local(b, 0, 0, 0.2 * s), 2.2 * s, with_alpha(white, 1.0), glow,
                                static_cast<float>(5.0 * (1.0 - t / 0.12)), 0.0f});
    // Smoke: rises, spreads and drifts; lit by the fire at first.
    for (uint32_t i = 200; i < 240; ++i) {
        const double life = 3.2 + 1.6 * rand01(b.seed, i, 3);
        const double t0 = 0.08 * rand01(b.seed, i, 9);
        if (t > life || t < t0)
            continue;
        const double ts = t - t0;
        const simd_double3 dir = spray_dir(b, i, 2.0);
        const double out_km = s * (0.25 + 0.5 * rand01(b.seed, i, 4)) * (1.0 - std::exp(-ts * 5.0));
        const double rise = s * (0.4 + 1.2 * rand01(b.seed, i, 6)) * (1.0 - std::exp(-ts / 1.4));
        const double radius = s * (0.12 + 0.35 * (1.0 - std::exp(-ts * 1.2))) * (0.7 + 0.6 * rand01(b.seed, i, 7));
        const double alpha = 0.85 * std::pow(1.0 - t / life, 1.3) * smoothstep(0.0, 0.1, ts);
        const float grey = static_cast<float>(0.24 + 0.16 * rand01(b.seed, i, 8));
        const simd_float3 smoke = simd_make_float3(grey * 1.05f, grey, grey * 0.92f) * light;
        const simd_float3 c = simd_mix(fire(0.55 + 0.3 * rand01(b.seed, i, 5)), smoke,
                                       static_cast<float>(smoothstep(0.15, 0.6, ts)));
        const simd_double3 p = b.ground + dir * out_km + b.up * (0.1 * s + rise) + b.east * (0.15 * s * ts);
        out.emplace_back(Sprite{p, radius, with_alpha(c, alpha), puff, 0.0f, static_cast<float>(i)});
    }
    // Fireball: billowing fire puffs over a glowing core.
    if (t < 0.9) {
        for (uint32_t i = 0; i < 18; ++i) {
            const simd_double3 dir = spray_dir(b, i, 1.0);
            const double e = 1.0 - std::exp(-t * 10.0);
            const double radius = s * (0.15 + 0.3 * e) * (0.7 + 0.6 * rand01(b.seed, i, 7));
            const double alpha = 1.0 - smoothstep(0.35, 0.9, t);
            const simd_double3 p = b.ground + dir * (s * 0.45 * e) + b.up * (0.12 * s + 0.4 * s * t);
            out.emplace_back(Sprite{p, radius, with_alpha(fire(0.15 + 0.7 * t + 0.2 * rand01(b.seed, i, 8)), alpha),
                                    puff, 0.0f, static_cast<float>(i)});
        }
        out.emplace_back(Sprite{local(b, 0, 0, 0.3 * s), s * (0.5 + 0.6 * (1.0 - std::exp(-t * 8.0))),
                                with_alpha(fire(0.1 + t / 0.9 * 0.6), 1.0), glow,
                                static_cast<float>(2.0 * (1.0 - smoothstep(0.2, 0.9, t))), 0.0f});
    }
    // Sparks: ballistic, white-hot to red.
    const double g = 5.0 * s;
    for (uint32_t i = 40; i < 90; ++i) {
        const double life = 0.4 + 0.7 * rand01(b.seed, i, 3);
        if (t > life)
            continue;
        const simd_double3 v = spray_dir(b, i, 1.0) * (s * (2.5 + 4.0 * rand01(b.seed, i, 4)));
        const simd_double3 p = local(b, 0, 0, 0.2 * s) + v * t - b.up * (0.5 * g * t * t);
        out.emplace_back(Sprite{p, 0.04 * s, with_alpha(fire(0.1 + 0.6 * t / life), 1.0), glow,
                                static_cast<float>(3.0 * (1.0 - t / life)), 0.0f});
    }
    // Debris: dirt clods that fly out and land.
    for (uint32_t i = 100; i < 150; ++i) {
        const simd_double3 dir = spray_dir(b, i, 0.3);
        const double speed = s * (1.5 + 3.0 * rand01(b.seed, i, 4));
        const double land = 2.0 * speed * simd_dot(dir, b.up) / g;
        const double tf = std::min(t, land);
        const simd_double3 p = b.ground + dir * (speed * tf) - b.up * (0.5 * g * tf * tf) + b.up * (0.02 * s);
        const double fade = 1.0 - smoothstep(1.4, 2.4, t);
        if (fade <= 0.0)
            continue;
        const simd_float3 dirt = simd_make_float3(0.2f, 0.15f, 0.11f) * light;
        out.emplace_back(Sprite{p, s * (0.025 + 0.05 * rand01(b.seed, i, 5)), with_alpha(dirt, fade), puff, 0.0f,
                                static_cast<float>(i)});
    }
}

void nuke_sprites(const Blast& b, const float light, std::vector<Sprite>& out)
{
    const double t = b.age_s;
    const double fade_all = 1.0 - smoothstep(30.0, kNukeLife, t);
    if (t < 0.5)
        out.emplace_back(Sprite{local(b, 0, 0, 0.3), 15.0, with_alpha(simd_make_float3(1.0f, 0.97f, 0.9f), 1.0),
                                render::MarkerShape::Glow, static_cast<float>(12.0 * std::pow(1.0 - t / 0.5, 2.0)), 0.0f});
    const double h = kNukeCloudTopKm * (1.0 - std::exp(-t / 7.0)); // cloud height
    if (t < 9.0) {
        const double z = 0.3 + 1.6 * (1.0 - std::exp(-t / 4.0));
        const double r = 0.2 + 0.45 * (1.0 - std::exp(-t * 2.0));
        out.emplace_back(Sprite{local(b, 0, 0, z), r * 1.6, with_alpha(fire(t / 9.0), 1.0), render::MarkerShape::Glow,
                                static_cast<float>(3.0 * (1.0 - smoothstep(1.5, 9.0, t))), 0.0f});
    }
    // Colour of the cloud: fiery while young, then dusty grey-brown.
    const double hot = 1.0 - smoothstep(1.5, 5.0, t);
    const simd_float3 dust = simd_make_float3(0.55f, 0.48f, 0.42f) * light;
    const simd_float3 stem_dust = simd_make_float3(0.46f, 0.39f, 0.33f) * light;
    // Stem.
    for (uint32_t i = 0; i < 48; ++i) {
        const double f = (static_cast<double>(i) + rand01(b.seed, i, 1)) / 48.0;
        const double z = 0.15 + f * 0.9 * h;
        const double rs = (0.16 + 0.3 * f) * (0.5 + 0.5 * h / kNukeCloudTopKm);
        const double a = kTau * rand01(b.seed, i, 2);
        const double off = rs * 0.5 * rand01(b.seed, i, 3);
        const simd_float3 c = simd_mix(stem_dust, fire(0.5 + 0.4 * f), static_cast<float>(hot * (1.0 - f * 0.5)));
        out.emplace_back(Sprite{local(b, off * std::cos(a), off * std::sin(a), z), rs * (0.9 + 0.4 * rand01(b.seed, i, 4)),
                                with_alpha(c, 0.9 * fade_all * smoothstep(0.2, 1.0, t)), render::MarkerShape::Puff,
                                0.0f, static_cast<float>(i)});
    }
    // Cap: a rolling torus (outside flows down, inside up) over a dome.
    const double rm = 0.42 * h + 0.2;
    const double rt = 0.45 * rm;
    for (uint32_t i = 100; i < 210; ++i) {
        const double u = kTau * rand01(b.seed, i, 1);
        const double v = kTau * rand01(b.seed, i, 2) - 0.5 * t;
        const double spread = 0.6 + 0.4 * rand01(b.seed, i, 5);
        const double radial = rm + rt * spread * std::cos(v);
        const simd_double3 p = local(b, radial * std::cos(u), radial * std::sin(u), h + rt * spread * std::sin(v));
        const float tone = static_cast<float>(0.85 + 0.3 * rand01(b.seed, i, 6));
        const simd_float3 c = simd_mix(dust * tone, fire(0.3 + 0.35 * rand01(b.seed, i, 3)), static_cast<float>(hot));
        out.emplace_back(Sprite{p, rt * (0.6 + 0.3 * rand01(b.seed, i, 4)), with_alpha(c, 0.95 * fade_all),
                                render::MarkerShape::Puff, 0.0f, static_cast<float>(i)});
    }
    for (uint32_t i = 220; i < 256; ++i) {
        const double a = kTau * rand01(b.seed, i, 1);
        const double d = rm * 0.9 * std::sqrt(rand01(b.seed, i, 2));
        const simd_double3 p = local(b, d * std::cos(a), d * std::sin(a), h + rt * (0.5 + 0.4 * rand01(b.seed, i, 3)));
        const float tone = static_cast<float>(0.95 + 0.25 * rand01(b.seed, i, 6));
        const simd_float3 c = simd_mix(dust * tone, fire(0.3), static_cast<float>(hot));
        out.emplace_back(Sprite{p, rt * (0.7 + 0.3 * rand01(b.seed, i, 4)), with_alpha(c, 0.95 * fade_all),
                                render::MarkerShape::Puff, 0.0f, static_cast<float>(i)});
    }
    if (t < 10.0)
        out.emplace_back(Sprite{local(b, 0, 0, h * 0.95), rm * 0.9, with_alpha(fire(0.45), 1.0),
                                render::MarkerShape::Glow, static_cast<float>(1.5 * (1.0 - smoothstep(2.0, 10.0, t))),
                                0.0f});
    // Base surge: a low dust cloud rolling out along the ground.
    const double front = 0.4 + 2.2 * (1.0 - std::exp(-t / 3.5));
    const double surge_alpha = 0.85 * smoothstep(0.5, 2.0, t) * (1.0 - smoothstep(12.0, 28.0, t));
    if (surge_alpha > 0.0) {
        for (uint32_t i = 300; i < 400; ++i) {
            const double a = kTau * rand01(b.seed, i, 1);
            const double d = front * (0.55 + 0.45 * std::sqrt(rand01(b.seed, i, 2)));
            const double z = 0.08 + 0.25 * rand01(b.seed, i, 5) * (d / front);
            const float tone = static_cast<float>(0.9 + 0.2 * rand01(b.seed, i, 6));
            const simd_float3 c = simd_make_float3(0.6f, 0.53f, 0.45f) * (light * tone);
            out.emplace_back(Sprite{local(b, d * std::cos(a), d * std::sin(a), z),
                                    front * (0.14 + 0.08 * rand01(b.seed, i, 3)), with_alpha(c, surge_alpha),
                                    render::MarkerShape::Puff, 0.0f, static_cast<float>(i)});
        }
    }
}

/// @brief True if the straight line from the camera to `p` clears the sea-level sphere.
bool line_of_sight(const simd_double3 camera, const simd_double3 p)
{
    const simd_double3 d = p - camera;
    const double len = simd_length(d);
    const simd_double3 dir = d / len;
    const double b = simd_dot(camera, dir);
    const double c = simd_length_squared(camera) - (kEarthRadiusKm - 0.05) * (kEarthRadiusKm - 0.05);
    const double disc = b * b - c;
    if (disc <= 0.0)
        return true;
    const double t0 = -b - std::sqrt(disc);
    return !(t0 > 0.0 && t0 < len);
}

} // namespace

Crater make_crater(const Weapon weapon, const simd_double3 ground, const double distance_km, const double now_s)
{
    const simd_double3 dir = simd_normalize(ground);
    if (weapon == Weapon::Nuke)
        return Crater{.dir = dir, .radius_km = 0.2, .depth_km = 0.05, .scorch_km = 2.5, .created_s = now_s,
                      .grow_s = 1.5};
    const double radius = std::clamp(distance_km * kChargeSize, 0.15, 200.0);
    return Crater{.dir = dir, .radius_km = radius, .depth_km = std::min(0.22 * radius, kChargeMaxDepthKm),
                  .scorch_km = 3.2 * radius,
                  .created_s = now_s, .grow_s = 0.25};
}

Blast make_blast(const Weapon weapon, const Crater& crater, const simd_double3 ground, const uint32_t seed)
{
    const simd_double3 up = simd_normalize(ground);
    simd_double3 east = simd_cross(simd_make_double3(0.0, 0.0, 1.0), up);
    east = simd_length(east) > 1e-9 ? simd_normalize(east) : simd_make_double3(0.0, 1.0, 0.0);
    return Blast{
        .weapon = weapon,
        .ground = ground,
        .up = up,
        .east = east,
        .north = simd_cross(up, east),
        .scale_km = weapon == Weapon::Nuke ? 1.0 : crater.radius_km * 1.5,
        .age_s = 0.0,
        .seed = seed,
    };
}

bool blast_finished(const Blast& blast)
{
    return blast.age_s > (blast.weapon == Weapon::Nuke ? kNukeLife : kChargeLife);
}

std::vector<render::MarkerQuad> blast_markers(const Blast& blast, const render::FrameParams& frame,
                                              const Viewport& viewport)
{
    std::vector<Sprite> sprites;
    sprites.reserve(256);
    const float light = daylight(blast, frame);
    if (blast.weapon == Weapon::Nuke)
        nuke_sprites(blast, light, sprites);
    else
        charge_sprites(blast, light, sprites);

    struct Placed {
        double distance;
        render::MarkerQuad quad;
    };
    std::vector<Placed> placed;
    placed.reserve(sprites.size() + 1);
    const float w = static_cast<float>(viewport.width);
    const float h = static_cast<float>(viewport.height);
    for (const Sprite& s : sprites) {
        if (!line_of_sight(frame.camera_pos, s.pos))
            continue;
        const ScreenPoint sp = project_point(frame, viewport, s.pos);
        if (!sp.in_front)
            continue;
        const double distance = simd_distance(frame.camera_pos, s.pos);
        const float radius = static_cast<float>(s.radius_km * pixels_per_km(frame, viewport, distance));
        if (radius < 0.4f || sp.px.x < -radius || sp.px.y < -radius || sp.px.x > w + radius || sp.px.y > h + radius)
            continue;
        placed.emplace_back(Placed{
            .distance = distance,
            .quad = render::MarkerQuad{
                .geometry = simd_make_float4(sp.px.x, sp.px.y, std::min(radius, 4.0f * (w + h)), s.seed),
                .color = s.color,
                .style = simd_make_float4(static_cast<float>(s.shape), 0.0f, s.intensity, 0.0f),
            },
        });
    }
    // Back to front, so nearer smoke covers farther smoke.
    std::sort(placed.begin(), placed.end(), [](const Placed& a, const Placed& b) { return a.distance > b.distance; });

    std::vector<render::MarkerQuad> quads;
    quads.reserve(placed.size() + 1);
    for (const Placed& p : placed)
        quads.emplace_back(p.quad);

    // A nuke's flash whites out the screen when its fireball is in sight.
    if (blast.weapon == Weapon::Nuke && blast.age_s < 0.7) {
        const simd_double3 core = local(blast, 0, 0, 0.3);
        if (line_of_sight(frame.camera_pos, core)) {
            const double distance = simd_distance(frame.camera_pos, core);
            const double strength = std::pow(1.0 - blast.age_s / 0.7, 2.0) * std::clamp(25.0 / distance, 0.1, 1.0);
            quads.emplace_back(render::MarkerQuad{
                .geometry = simd_make_float4(w * 0.5f, h * 0.5f, w + h, 0.0f),
                .color = simd_make_float4(1.0f, 0.98f, 0.94f, static_cast<float>(strength)),
                .style = simd_make_float4(static_cast<float>(render::MarkerShape::Puff), 0.0f, 0.0f, 0.0f),
            });
        }
    }
    return quads;
}

double blast_shake(const Blast& blast, const simd_double3 camera)
{
    const double distance = simd_distance(camera, blast.ground);
    if (blast.weapon == Weapon::Nuke) {
        // The shock arrives at the speed of sound.
        const double since = blast.age_s - distance / kSoundKmPerS;
        if (since < 0.0)
            return 0.0;
        return 0.015 * std::clamp(10.0 / distance, 0.0, 1.0) * std::exp(-since * 1.5);
    }
    return 0.004 * std::clamp(blast.scale_km * 6.0 / distance, 0.0, 1.0) * std::exp(-blast.age_s * 6.0);
}

} // namespace app

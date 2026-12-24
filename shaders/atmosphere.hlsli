// The atmosphere follows S. Hillaire, "A Scalable and Production Ready Sky and
// Atmosphere Rendering Technique" (EGSR 2020): a transmittance LUT, a
// multiple-scattering LUT, and a per-pixel ray march whose segment to the
// ground is the aerial perspective (haze) in front of the surface. Units are km.

static const float kPi = 3.14159265358979;

float2 splat2(float v) { return float2(v, v); }
float3 splat3(float v) { return float3(v, v, v); }
float4 splat4(float v) { return float4(v, v, v, v); }



// ------------------------------------------------------------ atmosphere

static const float kBottom = 6371.0;          // ground radius (km)
static const float kTop = 6471.0;             // top of the atmosphere
static const float3 kRayleighScat = float3(5.802, 13.558, 33.1) * 1e-3;  // per km
static const float kRayleighH = 8.0;
static const float kMieScat = 3.996e-3;
static const float kMieExt = 4.40e-3;
static const float kMieH = 1.2;
static const float kMieG = 0.8;
static const float3 kOzoneAbs = float3(0.650, 1.881, 0.085) * 1e-3;
static const float3 kGroundAlbedo = float3(0.3, 0.3, 0.3);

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

void transmittance_r_mu(float2 uv, out float r, out float mu)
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

float rayleigh_phase(float c) { return 3.0 / (16.0 * kPi) * (1.0 + c * c); }

float mie_phase(float c)
{
    // Cornette-Shanks.
    const float g2 = kMieG * kMieG;
    const float k = 3.0 / (8.0 * kPi) * (1.0 - g2) / (2.0 + g2);
    return k * (1.0 + c * c) / pow(1.0 + g2 - 2.0 * kMieG * c, 1.5);
}

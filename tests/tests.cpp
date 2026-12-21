// Minimal self-contained unit tests for the non-GPU code (no framework
// dependency): geo conversions, astro time, and the sphere mesh.

#include "astro/frames.h"
#include "astro/spk.h"
#include "astro/sun_moon.h"
#include "astro/time.h"
#include "geo/geo.h"
#include "render/sphere_mesh.h"

#include <simd/simd.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <iostream>
#include <optional>
#include <string_view>

namespace {

int32_t g_failures = 0;

/// @brief Records a failure if `|actual - expected| > tolerance`.
///        Touches g_failures.
void expect_near_g(const std::string_view what, const double actual, const double expected,
                   const double tolerance)
{
    if (std::fabs(actual - expected) <= tolerance)
        return;
    ++g_failures;
    std::cout << std::format("FAIL {}: got {:.9f}, expected {:.9f} (+/- {})\n", what, actual, expected,
                             tolerance);
}

/// @brief Records a failure if `condition` is false. Touches g_failures.
void expect_g(const std::string_view what, const bool condition)
{
    if (condition)
        return;
    ++g_failures;
    std::cout << std::format("FAIL {}\n", what);
}

void test_geo()
{
    const simd_double3 greenwich = geo::to_unit_vector({.lat_deg = 0.0, .lon_deg = 0.0});
    expect_near_g("lat0 lon0 -> +X", greenwich.x, 1.0, 1e-12);
    const simd_double3 east = geo::to_unit_vector({.lat_deg = 0.0, .lon_deg = 90.0});
    expect_near_g("lon 90E -> +Y", east.y, 1.0, 1e-12);
    const simd_double3 north = geo::to_unit_vector({.lat_deg = 90.0, .lon_deg = 0.0});
    expect_near_g("north pole -> +Z", north.z, 1.0, 1e-12);

    const geo::LatLon places[] = {{51.4779, -0.0015}, {-33.8688, 151.2093}, {40.7128, -74.0060}, {-89.0, 179.5}};
    for (const geo::LatLon& p : places) {
        const geo::LatLon back = geo::from_vector(geo::to_unit_vector(p) * 6371.0);
        expect_near_g("round trip lat", back.lat_deg, p.lat_deg, 1e-9);
        expect_near_g("round trip lon", back.lon_deg, p.lon_deg, 1e-9);
    }
    expect_near_g("wrap 190", geo::wrap_longitude(190.0), -170.0, 1e-12);
    expect_near_g("wrap -180", geo::wrap_longitude(-180.0), 180.0, 1e-12);
    expect_near_g("wrap 540", geo::wrap_longitude(540.0), 180.0, 1e-12);
}

void test_astro()
{
    // 2000-01-01T12:00:00Z is 946728000 s after the Unix epoch.
    const std::chrono::system_clock::time_point j2000{std::chrono::seconds(946728000)};
    expect_near_g("JD of J2000", astro::julian_date(j2000), astro::kJ2000, 1e-9);
    expect_near_g("GMST at J2000", astro::gmst_degrees(astro::kJ2000), 280.46061837, 1e-6);
    // Meeus, Astronomical Algorithms, example 12.a: 1987-04-10 0h UT,
    // GMST = 13h10m46.3668s = 197.693195 deg.
    expect_near_g("GMST Meeus 12.a", astro::gmst_degrees(2446895.5), 197.693195, 1e-5);
}

void test_sphere_mesh()
{
    const render::Mesh mesh = render::build_lat_lon_sphere(72, 144);
    expect_g("vertex count", mesh.vertices.size() == 73u * 145u);
    // Poles contribute one triangle per segment instead of two.
    expect_g("index count", mesh.indices.size() == (72u * 144u * 2u - 2u * 144u) * 3u);

    bool all_unit = true;
    for (const render::Vertex& v : mesh.vertices)
        all_unit = all_unit && std::fabs(simd_length(v.position.xyz) - 1.0f) < 1e-5f;
    expect_g("vertices on the unit sphere", all_unit);

    // Every triangle winds counter-clockwise seen from outside, i.e. its
    // geometric normal points away from the centre.
    bool outward = true;
    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const simd_float3 a = mesh.vertices[mesh.indices[i]].position.xyz;
        const simd_float3 b = mesh.vertices[mesh.indices[i + 1]].position.xyz;
        const simd_float3 c = mesh.vertices[mesh.indices[i + 2]].position.xyz;
        outward = outward && simd_dot(simd_cross(b - a, c - a), a + b + c) > 0.0f;
    }
    expect_g("triangles face outward", outward);
}

/// @brief Right ascension / declination (degrees) of a vector.
geo::LatLon ra_dec(const simd_double3 v)
{
    const geo::LatLon ll = geo::from_vector(v);
    return {.lat_deg = ll.lat_deg, .lon_deg = ll.lon_deg < 0.0 ? ll.lon_deg + 360.0 : ll.lon_deg};
}

/// @brief Checks the DE440s reader and frame chain against JPL Horizons.
/// Reference values: Horizons API, 2026-12-21 (fetched 2026-12-21).
void test_ephemeris()
{
    const std::optional<astro::SpkFile> spk = astro::SpkFile::open("assets/de440s.bsp");
    if (!spk) {
        std::cout << "SKIP ephemeris tests: assets/de440s.bsp missing (scripts/fetch-assets.sh)\n";
        return;
    }

    // Geometric geocentric ICRF vectors at JD 2461395.5 TDB (VEC_CORR=NONE), km.
    const double et = (2461395.5 - astro::kJ2000) * 86400.0;
    const simd_double3 earth = *spk->barycentric(astro::naif::kEarth, et);
    const simd_double3 sun = *spk->barycentric(astro::naif::kSun, et) - earth;
    const simd_double3 moon = *spk->barycentric(astro::naif::kMoon, et) - earth;
    expect_near_g("sun x", sun.x, -3.231815235322593e+06, 1.0);
    expect_near_g("sun y", sun.y, -1.350004128083011e+08, 1.0);
    expect_near_g("sun z", sun.z, -5.851935489929536e+07, 1.0);
    expect_near_g("moon x", moon.x, 2.545251257885644e+05, 0.01);
    expect_near_g("moon y", moon.y, 2.278400541710348e+05, 0.01);
    expect_near_g("moon z", moon.z, 1.342073709888459e+05, 0.01);

    // Apparent RA/Dec of date at 2026-12-21 00:00 UTC (Horizons quantity 2).
    // We apply precession but not nutation/aberration/light-time, which
    // together stay under ~0.015 deg; the ~0.4 deg of precession since
    // J2000 must be right for this to pass.
    const std::chrono::system_clock::time_point utc{std::chrono::seconds(1797811200)};
    const std::optional<astro::SunMoon> sm = astro::sun_moon(*spk, utc);
    expect_g("sun_moon covers 2026", sm.has_value());
    if (!sm)
        return;
    const simd_double3x3 p = astro::precession_j2000_to_date(astro::julian_date_tt(utc));
    const geo::LatLon sun_app = ra_dec(simd_mul(p, sm->sun_j2000_km));
    const geo::LatLon moon_app = ra_dec(simd_mul(p, sm->moon_j2000_km));
    expect_near_g("sun RA of date", sun_app.lon_deg, 269.036712195, 0.02);
    expect_near_g("sun Dec of date", sun_app.lat_deg, -23.434473958, 0.02);
    expect_near_g("moon RA of date", moon_app.lon_deg, 42.232486150, 0.02);
    expect_near_g("moon Dec of date", moon_app.lat_deg, 21.565530906, 0.02);

    // Sub-solar point at the December solstice, 00:00 UTC: latitude is the
    // Sun's declination, and the Sun is over the antimeridian give or take
    // the equation of time (~0.5 deg).
    const geo::LatLon subsolar = geo::from_vector(sm->sun_km);
    expect_near_g("sub-solar latitude", subsolar.lat_deg, -23.43, 0.05);
    expect_g("sub-solar longitude near 180", std::fabs(subsolar.lon_deg) > 179.0);
}

} // namespace

int main()
{
    test_geo();
    test_astro();
    test_sphere_mesh();
    test_ephemeris();
    if (g_failures == 0)
        std::cout << "all tests passed\n";
    return g_failures == 0 ? 0 : 1;
}

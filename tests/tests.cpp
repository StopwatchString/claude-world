// Minimal self-contained unit tests for the non-GPU code (no framework
// dependency): geo conversions, astro time, and the sphere mesh.

#include "astro/time.h"
#include "geo/geo.h"
#include "render/sphere_mesh.h"

#include <simd/simd.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <iostream>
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

} // namespace

int main()
{
    test_geo();
    test_astro();
    test_sphere_mesh();
    if (g_failures == 0)
        std::cout << "all tests passed\n";
    return g_failures == 0 ? 0 : 1;
}

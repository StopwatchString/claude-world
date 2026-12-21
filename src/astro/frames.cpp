#include "astro/frames.h"

#include "astro/time.h"
#include "geo/geo.h"

#include <cmath>

namespace astro {

namespace {

constexpr double kArcsecToRad = geo::kPi / (180.0 * 3600.0);

/// @brief Builds a matrix from rows (simd matrices are column-major).
simd_double3x3 from_rows(const simd_double3 r0, const simd_double3 r1, const simd_double3 r2)
{
    return simd_transpose(simd_matrix(r0, r1, r2));
}

} // namespace

simd_double3x3 precession_j2000_to_date(const double jd_tt)
{
    const double t = (jd_tt - kJ2000) / 36525.0;
    const double zeta = (2306.2181 + (0.30188 + 0.017998 * t) * t) * t * kArcsecToRad;
    const double z = (2306.2181 + (1.09468 + 0.018203 * t) * t) * t * kArcsecToRad;
    const double theta = (2004.3109 - (0.42665 + 0.041833 * t) * t) * t * kArcsecToRad;

    const double cze = std::cos(zeta);
    const double sze = std::sin(zeta);
    const double cz = std::cos(z);
    const double sz = std::sin(z);
    const double ct = std::cos(theta);
    const double st = std::sin(theta);
    return from_rows(simd_make_double3(cze * ct * cz - sze * sz, -sze * ct * cz - cze * sz, -st * cz),
                     simd_make_double3(cze * ct * sz + sze * cz, -sze * ct * sz + cze * cz, -st * sz),
                     simd_make_double3(cze * st, -sze * st, ct));
}

simd_double3x3 celestial_to_earth_fixed(const double jd_ut, const double jd_tt)
{
    const double g = geo::to_radians(gmst_degrees(jd_ut));
    const double c = std::cos(g);
    const double s = std::sin(g);
    // The Earth-fixed frame is the equator-of-date frame rotated by +GMST
    // about +Z, so coordinates rotate by -GMST.
    const simd_double3x3 spin = from_rows(simd_make_double3(c, s, 0.0), simd_make_double3(-s, c, 0.0),
                                          simd_make_double3(0.0, 0.0, 1.0));
    return simd_mul(spin, precession_j2000_to_date(jd_tt));
}

} // namespace astro

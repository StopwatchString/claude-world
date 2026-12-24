#ifndef CLAUDE_WORLD_COMPAT_SIMD_SIMD_H
#define CLAUDE_WORLD_COMPAT_SIMD_SIMD_H

// The part of Apple's <simd/simd.h> this project uses, for other platforms.
// Same names, layouts and semantics, built on the same Clang vector extension
// (so it needs Clang). On macOS the system header is used instead.

#include <cmath>
#include <cstdint>

typedef float simd_float2 __attribute__((ext_vector_type(2)));
typedef float simd_float3 __attribute__((ext_vector_type(3)));
typedef float simd_float4 __attribute__((ext_vector_type(4)));
typedef double simd_double2 __attribute__((ext_vector_type(2)));
typedef double simd_double3 __attribute__((ext_vector_type(3)));
typedef double simd_double4 __attribute__((ext_vector_type(4)));
typedef int32_t simd_int2 __attribute__((ext_vector_type(2)));
typedef int32_t simd_int4 __attribute__((ext_vector_type(4)));

/// @brief Column-major matrices.
struct simd_float3x3 {
    simd_float3 columns[3];
};
struct simd_float4x4 {
    simd_float4 columns[4];
};
struct simd_double3x3 {
    simd_double3 columns[3];
};

inline simd_float2 simd_make_float2(const float x, const float y) { return simd_float2{x, y}; }
inline simd_float3 simd_make_float3(const float x, const float y, const float z) { return simd_float3{x, y, z}; }
inline simd_float4 simd_make_float4(const float x, const float y, const float z, const float w)
{
    return simd_float4{x, y, z, w};
}
inline simd_float4 simd_make_float4(const simd_float3 v, const float w) { return simd_float4{v.x, v.y, v.z, w}; }
inline simd_float4 simd_make_float4(const simd_float2 a, const simd_float2 b)
{
    return simd_float4{a.x, a.y, b.x, b.y};
}
inline simd_double2 simd_make_double2(const double x, const double y) { return simd_double2{x, y}; }
inline simd_double3 simd_make_double3(const double x, const double y, const double z)
{
    return simd_double3{x, y, z};
}
inline simd_double4 simd_make_double4(const simd_double3 v, const double w)
{
    return simd_double4{v.x, v.y, v.z, w};
}
inline simd_int2 simd_make_int2(const int32_t x, const int32_t y) { return simd_int2{x, y}; }
inline simd_int4 simd_make_int4(const int32_t x, const int32_t y, const int32_t z, const int32_t w)
{
    return simd_int4{x, y, z, w};
}

inline float simd_dot(const simd_float2 a, const simd_float2 b) { return a.x * b.x + a.y * b.y; }
inline float simd_dot(const simd_float3 a, const simd_float3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline double simd_dot(const simd_double2 a, const simd_double2 b) { return a.x * b.x + a.y * b.y; }
inline double simd_dot(const simd_double3 a, const simd_double3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

inline simd_float3 simd_cross(const simd_float3 a, const simd_float3 b)
{
    return simd_float3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline simd_double3 simd_cross(const simd_double3 a, const simd_double3 b)
{
    return simd_double3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

inline float simd_length_squared(const simd_float2 v) { return simd_dot(v, v); }
inline float simd_length_squared(const simd_float3 v) { return simd_dot(v, v); }
inline double simd_length_squared(const simd_double2 v) { return simd_dot(v, v); }
inline double simd_length_squared(const simd_double3 v) { return simd_dot(v, v); }
inline float simd_length(const simd_float2 v) { return std::sqrt(simd_dot(v, v)); }
inline float simd_length(const simd_float3 v) { return std::sqrt(simd_dot(v, v)); }
inline double simd_length(const simd_double2 v) { return std::sqrt(simd_dot(v, v)); }
inline double simd_length(const simd_double3 v) { return std::sqrt(simd_dot(v, v)); }

/// @brief Unit vector; a zero vector stays zero.
inline simd_float2 simd_normalize(const simd_float2 v)
{
    const float n = simd_length(v);
    return n > 0.0f ? v / n : v;
}
inline simd_float3 simd_normalize(const simd_float3 v)
{
    const float n = simd_length(v);
    return n > 0.0f ? v / n : v;
}
inline simd_double2 simd_normalize(const simd_double2 v)
{
    const double n = simd_length(v);
    return n > 0.0 ? v / n : v;
}
inline simd_double3 simd_normalize(const simd_double3 v)
{
    const double n = simd_length(v);
    return n > 0.0 ? v / n : v;
}

inline float simd_distance(const simd_float2 a, const simd_float2 b) { return simd_length(a - b); }
inline float simd_distance(const simd_float3 a, const simd_float3 b) { return simd_length(a - b); }
inline double simd_distance(const simd_double2 a, const simd_double2 b) { return simd_length(a - b); }
inline double simd_distance(const simd_double3 a, const simd_double3 b) { return simd_length(a - b); }
inline float simd_distance_squared(const simd_float2 a, const simd_float2 b) { return simd_length_squared(a - b); }
inline float simd_distance_squared(const simd_float3 a, const simd_float3 b) { return simd_length_squared(a - b); }
inline double simd_distance_squared(const simd_double2 a, const simd_double2 b) { return simd_length_squared(a - b); }
inline double simd_distance_squared(const simd_double3 a, const simd_double3 b) { return simd_length_squared(a - b); }

inline simd_float2 simd_min(const simd_float2 a, const simd_float2 b)
{
    return simd_float2{std::fmin(a.x, b.x), std::fmin(a.y, b.y)};
}
inline simd_float2 simd_max(const simd_float2 a, const simd_float2 b)
{
    return simd_float2{std::fmax(a.x, b.x), std::fmax(a.y, b.y)};
}
inline simd_double2 simd_min(const simd_double2 a, const simd_double2 b)
{
    return simd_double2{std::fmin(a.x, b.x), std::fmin(a.y, b.y)};
}
inline simd_double2 simd_max(const simd_double2 a, const simd_double2 b)
{
    return simd_double2{std::fmax(a.x, b.x), std::fmax(a.y, b.y)};
}
inline simd_float2 simd_clamp(const simd_float2 v, const simd_float2 lo, const simd_float2 hi)
{
    return simd_min(simd_max(v, lo), hi);
}
inline simd_float3 simd_clamp(const simd_float3 v, const float lo, const float hi)
{
    return simd_float3{std::fmin(std::fmax(v.x, lo), hi), std::fmin(std::fmax(v.y, lo), hi),
                       std::fmin(std::fmax(v.z, lo), hi)};
}
inline float simd_reduce_min(const simd_float3 v) { return std::fmin(std::fmin(v.x, v.y), v.z); }
inline float simd_reduce_max(const simd_float3 v) { return std::fmax(std::fmax(v.x, v.y), v.z); }

inline simd_float3 simd_mix(const simd_float3 a, const simd_float3 b, const float t) { return a + (b - a) * t; }
inline simd_float4 simd_mix(const simd_float4 a, const simd_float4 b, const float t) { return a + (b - a) * t; }
inline simd_double3 simd_mix(const simd_double3 a, const simd_double3 b, const double t) { return a + (b - a) * t; }

inline bool simd_equal(const simd_float2 a, const simd_float2 b) { return a.x == b.x && a.y == b.y; }
inline bool simd_equal(const simd_double3 a, const simd_double3 b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

inline simd_double3x3 simd_matrix(const simd_double3 c0, const simd_double3 c1, const simd_double3 c2)
{
    return simd_double3x3{{c0, c1, c2}};
}
inline simd_float4x4 simd_matrix(const simd_float4 c0, const simd_float4 c1, const simd_float4 c2,
                                 const simd_float4 c3)
{
    return simd_float4x4{{c0, c1, c2, c3}};
}
inline simd_double3 simd_mul(const simd_double3x3& m, const simd_double3 v)
{
    return m.columns[0] * v.x + m.columns[1] * v.y + m.columns[2] * v.z;
}
inline simd_double3x3 simd_mul(const simd_double3x3& a, const simd_double3x3& b)
{
    return simd_double3x3{{simd_mul(a, b.columns[0]), simd_mul(a, b.columns[1]), simd_mul(a, b.columns[2])}};
}
inline simd_double3x3 simd_transpose(const simd_double3x3& m)
{
    return simd_double3x3{{simd_double3{m.columns[0].x, m.columns[1].x, m.columns[2].x},
                           simd_double3{m.columns[0].y, m.columns[1].y, m.columns[2].y},
                           simd_double3{m.columns[0].z, m.columns[1].z, m.columns[2].z}}};
}

#endif // CLAUDE_WORLD_COMPAT_SIMD_SIMD_H

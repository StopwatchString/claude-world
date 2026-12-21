#include "geo/dms.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <format>

namespace geo {

namespace {

constexpr double kMinute = 1.0 / 60.0;
constexpr double kSecond = 1.0 / 3600.0;

/// @brief Ascending ladder of nice steps, in degrees.
constexpr std::array<double, 22> kSteps = {
    0.1 * kSecond, 0.2 * kSecond, 0.5 * kSecond, 1 * kSecond,  2 * kSecond,  5 * kSecond,
    10 * kSecond,  15 * kSecond,  30 * kSecond,  1 * kMinute,  2 * kMinute,  5 * kMinute,
    10 * kMinute,  15 * kMinute,  30 * kMinute,  1.0,          2.0,          5.0,
    10.0,          15.0,          30.0,          45.0,
};

} // namespace

std::string format_dms(const double degrees, const bool is_latitude)
{
    const char hemisphere = is_latitude ? (degrees < 0.0 ? 'S' : 'N') : (degrees < 0.0 ? 'W' : 'E');
    // Round to 0.1″ first so carries propagate (no 59.99…″ displays).
    const int64_t tenths = std::llround(std::fabs(degrees) * 36000.0);
    const int64_t d = tenths / 36000;
    const int64_t m = (tenths / 600) % 60;
    const double s = static_cast<double>(tenths % 600) / 10.0;
    return std::format("{}°{:02d}′{:04.1f}″{}", d, m, s, hemisphere);
}

std::string format_grid_value(const double degrees, const bool is_latitude, const double step_degrees)
{
    // Count in the smallest unit the step needs, so carries are exact.
    const double unit = step_degrees >= 1.0 - 1e-9        ? 1.0
                        : step_degrees >= kMinute - 1e-12 ? kMinute
                        : step_degrees >= kSecond - 1e-12 ? kSecond
                                                          : 0.1 * kSecond;
    const int64_t n = std::llround(std::fabs(degrees) / unit);
    const int64_t per_degree = std::llround(1.0 / unit);
    const int64_t d = n / per_degree;
    char hemisphere = is_latitude ? (degrees < 0.0 ? 'S' : 'N') : (degrees < 0.0 ? 'W' : 'E');
    if (n == 0 || (!is_latitude && n == 180 * per_degree))
        hemisphere = ' ';
    std::string text = std::format("{}°", d);
    if (unit < 1.0) {
        const int64_t per_minute = per_degree / 60;
        text += std::format("{:02d}′", (n / per_minute) % 60);
        if (unit < kMinute) {
            const int64_t sub = n % per_minute; // seconds, or tenths of seconds
            text += unit < kSecond ? std::format("{:04.1f}″", static_cast<double>(sub) / 10.0)
                                   : std::format("{:02d}″", sub);
        }
    }
    if (hemisphere != ' ')
        text += hemisphere;
    return text;
}

std::string format_step(const double degrees)
{
    if (degrees >= 1.0 - 1e-9)
        return std::format("{:g}°", degrees);
    if (degrees >= kMinute - 1e-12)
        return std::format("{:g}′", std::round(degrees / kMinute * 10.0) / 10.0);
    return std::format("{:g}″", std::round(degrees / kSecond * 10.0) / 10.0);
}

double nice_step(const double degrees)
{
    double best = kSteps.front();
    for (const double step : kSteps)
        if (step <= degrees * (1.0 + 1e-9))
            best = step;
    return best;
}

} // namespace geo

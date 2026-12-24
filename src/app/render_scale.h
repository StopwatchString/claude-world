#ifndef CLAUDE_WORLD_APP_RENDER_SCALE_H
#define CLAUDE_WORLD_APP_RENDER_SCALE_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace app {

/// @brief Chooses the scene's resolution so that motion stays smooth on
///        slower graphics hardware. Text is always sharp, and so is a
///        picture that holds still.
struct RenderScale {
    size_t level;      ///< index into kRenderScales
    double time_s;     ///< measured so far at this level
    uint32_t frames;
    double hold_s;     ///< before trying a higher resolution again
    double fast_s;     ///< how long it has been fast enough for that
};

constexpr std::array<float, 5> kRenderScales = {1.0f, 0.75f, 0.55f, 0.4f, 0.3f};
constexpr double kSlowFrame = 1.0 / 42.0;  ///< average frame time that calls for fewer pixels
constexpr double kFastFrame = 1.0 / 55.0;  ///< and one that leaves room for more
constexpr double kMeasureSeconds = 0.4;
constexpr double kFirstHoldSeconds = 4.0;
constexpr double kLongestHoldSeconds = 120.0;

/// @brief Accounts for one frame drawn at full speed that took `dt` seconds.
constexpr void update_render_scale(RenderScale& s, const double dt)
{
    if (dt > 0.5)
        return; // a hiccup, not the graphics
    s.time_s += dt;
    ++s.frames;
    if (s.time_s < kMeasureSeconds || s.frames < 4)
        return;
    const double average = s.time_s / s.frames;
    const double measured = s.time_s;
    s.time_s = 0.0;
    s.frames = 0;
    if (average > kSlowFrame) {
        // Going back up was a mistake if it did not last: wait longer next time.
        s.hold_s = std::clamp(s.hold_s * 2.0, kFirstHoldSeconds, kLongestHoldSeconds);
        s.fast_s = 0.0;
        if (s.level + 1 < kRenderScales.size())
            ++s.level;
    } else if (average < kFastFrame && s.level > 0) {
        s.fast_s += measured;
        if (s.fast_s >= s.hold_s) {
            s.fast_s = 0.0;
            --s.level;
        }
    }
}

} // namespace app

#endif // CLAUDE_WORLD_APP_RENDER_SCALE_H

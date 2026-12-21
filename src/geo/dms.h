#ifndef WORLD_RENDERER_GEO_DMS_H
#define WORLD_RENDERER_GEO_DMS_H

#include <string>

/// @brief Degree / arc-minute / arc-second helpers.
namespace geo {

/// @brief Formats an angle as degrees, minutes and seconds with a hemisphere
///        letter, e.g. 40°26′46.3″N.
/// @param is_latitude Chooses N/S (true) or E/W (false).
[[nodiscard]] std::string format_dms(double degrees, bool is_latitude);

/// @brief Formats a grid-line value with only the precision its grid step
///        needs: 40°N for degree steps, 40°26′N for minutes, 40°26′30″N for
///        seconds (0.1″ below 1″). Zero and 180° get no hemisphere letter.
/// @param step_degrees Spacing of the grid level being labelled.
[[nodiscard]] std::string format_grid_value(double degrees, bool is_latitude, double step_degrees);

/// @brief Formats a positive angular step compactly: 5°, 10′, 30″, 0.5″.
[[nodiscard]] std::string format_step(double degrees);

/// @brief The largest "nice" angle (1-2-5-10-15-30 ladder through degrees,
///        arc-minutes and arc-seconds, down to 0.1″) that is <= `degrees`.
[[nodiscard]] double nice_step(double degrees);

} // namespace geo

#endif // WORLD_RENDERER_GEO_DMS_H

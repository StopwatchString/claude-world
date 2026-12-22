#include "app/annotations.h"

#include "app/surface_camera.h"
#include "geo/dms.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <utility>

namespace app {

namespace {

constexpr double kMinLabelSpacingPoints = 56.0; ///< between neighbouring labels of one axis
constexpr int32_t kMaxLabelsPerSide = 60;
constexpr float kReticleClearPoints = 26.0f;
constexpr float kEdgeInsetPoints = 44.0f;
constexpr double kMoonRadiusKm = 1737.4;
constexpr double kSunAngularRadius = 0.004654;
constexpr double kMinute = 1.0 / 60.0;
constexpr double kSecond = 1.0 / 3600.0;

const simd_float4 kSunColor = simd_make_float4(1.0f, 0.82f, 0.3f, 1.0f);
const simd_float4 kMoonColor = simd_make_float4(0.78f, 0.86f, 1.0f, 1.0f);
const simd_float4 kDegreeColor = simd_make_float4(0.95f, 0.95f, 1.0f, 1.0f);
const simd_float4 kMinuteColor = simd_make_float4(0.45f, 0.92f, 1.0f, 1.0f);
const simd_float4 kSecondColor = simd_make_float4(1.0f, 0.6f, 0.88f, 1.0f);
const simd_float4 kZeroColor = simd_make_float4(1.0f, 0.8f, 0.3f, 1.0f);

/// @brief Camera basis matching the renderer's (right = forward x up).
struct Basis {
    simd_double3 position;
    simd_double3 right;
    simd_double3 up;
    simd_double3 forward;
    double tan_x;
    double tan_y;
};

/// @brief Accumulates annotations and keeps text from overlapping.
struct Builder {
    render::Annotations out;
    std::vector<ScreenRect> taken;
};

Basis basis(const render::FrameParams& frame, const Viewport& viewport)
{
    const simd_double3 forward = simd_normalize(frame.camera_forward);
    const simd_double3 right = simd_normalize(simd_cross(forward, frame.camera_up));
    const double tan_y = std::tan(static_cast<double>(frame.fov_y_radians) * 0.5);
    return Basis{
        .position = frame.camera_pos,
        .right = right,
        .up = simd_cross(right, forward),
        .forward = forward,
        .tan_x = tan_y * static_cast<double>(viewport.width) / static_cast<double>(viewport.height),
        .tan_y = tan_y,
    };
}

// to_screen(): points behind the camera keep their true sideways direction
// from the screen centre (not mirrored), which edge arrows rely on.

ScreenPoint to_screen(const Basis& b, const Viewport& viewport, const simd_double3 d)
{
    const double z = simd_dot(d, b.forward);
    const double zz = std::max(std::fabs(z), 1e-9);
    const double x = simd_dot(d, b.right) / zz / b.tan_x;
    const double y = simd_dot(d, b.up) / zz / b.tan_y;
    return ScreenPoint{
        .px = simd_make_float2(static_cast<float>((x * 0.5 + 0.5) * viewport.width),
                               static_cast<float>((0.5 - y * 0.5) * viewport.height)),
        .in_front = z > 1e-9,
    };
}

bool on_screen(const Viewport& viewport, const simd_float2 p, const float margin)
{
    return p.x >= margin && p.y >= margin && p.x <= static_cast<float>(viewport.width) - margin &&
           p.y <= static_cast<float>(viewport.height) - margin;
}

bool overlaps(const ScreenRect& a, const ScreenRect& b)
{
    return a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1;
}

/// @brief A point on the Earth's surface faces the camera (not over the horizon).
bool surface_visible(const simd_double3 camera, const simd_double3 point)
{
    return simd_dot(point - camera, point) < 0.0;
}

/// @brief Adds a label unless it would overlap one already placed, a
///        reserved area, or the focus reticle.
/// @return true if it was placed.
bool add_label(Builder& builder, const ui::GlyphAtlas& atlas, const Viewport& viewport, const std::string& text,
               simd_float2 position, const simd_float2 anchor, const simd_float4 color, const bool keep_on_screen)
{
    const simd_float2 size = ui::text_size(atlas, text);
    const float gap = 3.0f * viewport.scale;
    if (keep_on_screen) {
        // Slide the box back inside the screen instead of dropping it.
        const float left = position.x - anchor.x * size.x - gap;
        const float top = position.y - anchor.y * size.y - gap;
        position.x += std::max(0.0f, -left) -
                      std::max(0.0f, left + size.x + 2.0f * gap - static_cast<float>(viewport.width));
        position.y += std::max(0.0f, -top) -
                      std::max(0.0f, top + size.y + 2.0f * gap - static_cast<float>(viewport.height));
    }
    const ScreenRect rect{
        .x0 = position.x - anchor.x * size.x - gap,
        .y0 = position.y - anchor.y * size.y - gap,
        .x1 = position.x + (1.0f - anchor.x) * size.x + gap,
        .y1 = position.y + (1.0f - anchor.y) * size.y + gap,
    };
    if (rect.x0 < 0.0f || rect.y0 < 0.0f || rect.x1 > static_cast<float>(viewport.width) ||
        rect.y1 > static_cast<float>(viewport.height))
        return false;
    const float clear = kReticleClearPoints * viewport.scale;
    const float cx = static_cast<float>(viewport.width) * 0.5f;
    const float cy = static_cast<float>(viewport.height) * 0.5f;
    if (overlaps(rect, ScreenRect{cx - clear, cy - clear, cx + clear, cy + clear}))
        return false;
    for (const ScreenRect& other : builder.taken)
        if (overlaps(rect, other))
            return false;
    builder.taken.emplace_back(rect);
    const std::vector<render::GlyphQuad> quads = ui::layout_text(atlas, text, position, anchor, color);
    builder.out.glyphs.insert(builder.out.glyphs.end(), quads.begin(), quads.end());
    return true;
}

/// @brief Places a label at the first candidate (position, anchor) that is
///        free, sliding each onto the screen.
/// @return true if one was placed.
bool add_label_near(Builder& builder, const ui::GlyphAtlas& atlas, const Viewport& viewport,
                    const std::string& text, const std::vector<std::pair<simd_float2, simd_float2>>& candidates,
                    const simd_float4 color)
{
    for (const std::pair<simd_float2, simd_float2>& c : candidates)
        if (add_label(builder, atlas, viewport, text, c.first, c.second, color, true))
            return true;
    return false;
}

/// @brief Moves a point out of any reserved rectangle (e.g. from under the
///        panel), to just below or right of it, whichever is closer.
simd_float2 avoid_reserved(const std::vector<ScreenRect>& reserved, simd_float2 p, const float clearance)
{
    for (const ScreenRect& r : reserved) {
        if (p.x < r.x0 || p.x > r.x1 || p.y < r.y0 || p.y > r.y1)
            continue;
        if (r.y1 - p.y < r.x1 - p.x)
            p.y = r.y1 + clearance;
        else
            p.x = r.x1 + clearance;
    }
    return p;
}

render::MarkerQuad marker(const simd_float2 at, const float radius, const float angle, const simd_float4 color,
                          const render::MarkerShape shape, const float line_width)
{
    return render::MarkerQuad{
        .geometry = simd_make_float4(at.x, at.y, radius, angle),
        .color = color,
        .style = simd_make_float4(static_cast<float>(shape), line_width, 0.0f, 0.0f),
    };
}

/// @brief Highlights a body in the sky: a ring around it when on screen
///        (dashed when the Earth hides it), else an arrow at the screen edge.
void add_body(Builder& builder, const Basis& b, const Viewport& viewport, const ui::GlyphAtlas& atlas,
              const simd_double3 to_body, const double distance_km, const double angular_radius,
              const std::string& name, const simd_float4 color)
{
    const float pt = viewport.scale;
    const simd_double3 dir = simd_normalize(to_body);
    const ScreenPoint sp = to_screen(b, viewport, dir);
    const simd_float2 p = sp.px;
    const bool in_front = sp.in_front;

    // Elevation above the camera's local horizontal.
    const double elevation = geo::to_degrees(std::asin(std::clamp(simd_dot(dir, simd_normalize(b.position)), -1.0, 1.0)));
    std::string text = std::format("{}  {:+.1f}°", name, elevation);

    const double bb = simd_dot(b.position, dir);
    const double c = simd_length_squared(b.position) - kEarthRadiusKm * kEarthRadiusKm;
    const double disc = bb * bb - c;
    const bool hidden = disc > 0.0 && (-bb - std::sqrt(disc)) > 0.0 && (-bb - std::sqrt(disc)) < distance_km;
    if (hidden)
        text += " (behind Earth)";

    if (in_front && on_screen(viewport, p, kEdgeInsetPoints * pt * 0.5f)) {
        const double px_per_rad = static_cast<double>(viewport.height) * 0.5 / b.tan_y;
        const float disc_px = static_cast<float>(std::atan(angular_radius) * px_per_rad);
        const float radius = std::max(disc_px + 9.0f * pt, 15.0f * pt);
        builder.out.markers.emplace_back(marker(p, radius, 0.0f, color,
                                                hidden ? render::MarkerShape::Dashed : render::MarkerShape::Ring,
                                                2.0f * pt));
        const float off = radius + 5.0f * pt;
        add_label_near(builder, atlas, viewport, text,
                       {{simd_make_float2(p.x, p.y + off), simd_make_float2(0.5f, 0.0f)},
                        {simd_make_float2(p.x, p.y - off), simd_make_float2(0.5f, 1.0f)},
                        {simd_make_float2(p.x + off, p.y), simd_make_float2(0.0f, 0.5f)},
                        {simd_make_float2(p.x - off, p.y), simd_make_float2(1.0f, 0.5f)}},
                       color);
        return;
    }

    // Off screen: an arrow on the screen edge pointing toward the body.
    const simd_float2 centre = simd_make_float2(viewport.width * 0.5f, viewport.height * 0.5f);
    // to_screen() divides by |z|, so even for a body behind the camera this
    // is the direction to turn toward.
    simd_float2 v = p - centre;
    if (simd_length(v) < 1e-3f)
        v = simd_make_float2(0.0f, 1.0f);
    v = simd_normalize(v);
    const float inset = kEdgeInsetPoints * pt;
    const float tx = std::fabs(v.x) > 1e-6f ? (centre.x - inset) / std::fabs(v.x) : 1e9f;
    const float ty = std::fabs(v.y) > 1e-6f ? (centre.y - inset) / std::fabs(v.y) : 1e9f;
    const simd_float2 at = avoid_reserved(builder.taken, centre + v * std::min(tx, ty), 16.0f * pt);
    builder.out.markers.emplace_back(marker(at, 12.0f * pt, std::atan2(v.y, v.x), color,
                                            render::MarkerShape::Arrow, 0.0f));
    add_label_near(builder, atlas, viewport, text,
                   {{at - v * (20.0f * pt), simd_make_float2(0.5f + 0.5f * v.x, 0.5f + 0.5f * v.y)},
                    {simd_make_float2(at.x, at.y + 20.0f * pt), simd_make_float2(0.5f, 0.0f)},
                    {simd_make_float2(at.x + 20.0f * pt, at.y), simd_make_float2(0.0f, 0.5f)}},
                   color);
}

/// @brief World position of the ground at `position`.
simd_double3 ground_point(const Terrain& terrain, const geo::LatLon& position)
{
    return geo::to_unit_vector(position) * (kEarthRadiusKm + ground_km(terrain, position));
}

/// @brief Marks the ground point with `body` straight overhead.
void add_overhead(Builder& builder, const Basis& b, const Viewport& viewport, const ui::GlyphAtlas& atlas,
                  const Terrain& terrain, const simd_double3 body_dir, const std::string& name,
                  const simd_float4 color)
{
    const simd_double3 ground = ground_point(terrain, geo::from_vector(body_dir));
    if (!surface_visible(b.position, simd_normalize(ground) * kEarthRadiusKm))
        return;
    const ScreenPoint sp = to_screen(b, viewport, ground - b.position);
    const simd_float2 p = sp.px;
    if (!sp.in_front || !on_screen(viewport, p, 0.0f))
        return;
    const float pt = viewport.scale;
    builder.out.markers.emplace_back(marker(p, 5.0f * pt, 0.0f, color, render::MarkerShape::Ring, 2.0f * pt));
    builder.out.markers.emplace_back(marker(p, 1.5f * pt, 0.0f, color, render::MarkerShape::Dot, 0.0f));
    add_label_near(builder, atlas, viewport, name,
                   {{simd_make_float2(p.x + 10.0f * pt, p.y), simd_make_float2(0.0f, 0.5f)},
                    {simd_make_float2(p.x - 10.0f * pt, p.y), simd_make_float2(1.0f, 0.5f)},
                    {simd_make_float2(p.x, p.y + 10.0f * pt), simd_make_float2(0.5f, 0.0f)}},
                   color);
}

/// @brief Pixel distance on screen between two surface points, or 0 if
///        either is hidden or behind the camera.
double screen_spacing(const Basis& b, const Viewport& viewport, const Terrain& terrain, const geo::LatLon& a,
                      const geo::LatLon& c)
{
    const simd_double3 pa = ground_point(terrain, a);
    const simd_double3 pc = ground_point(terrain, c);
    const ScreenPoint sa = to_screen(b, viewport, pa - b.position);
    const ScreenPoint sc = to_screen(b, viewport, pc - b.position);
    if (!sa.in_front || !sc.in_front)
        return 0.0;
    return static_cast<double>(simd_distance(sa.px, sc.px));
}

/// @brief Line color for a grid value: its coarsest level decides.
simd_float4 level_color(const double value, const double step)
{
    const double v = std::fabs(value);
    if (v < 1e-9)
        return kZeroColor;
    if (step >= 1.0 - 1e-9 || std::fabs(v - std::round(v)) < 1e-9)
        return kDegreeColor;
    if (step >= kMinute - 1e-12 || std::fabs(v / kMinute - std::round(v / kMinute)) < 1e-6)
        return kMinuteColor;
    return kSecondColor;
}

/// @brief The finest ladder step whose labels would sit at least the
///        minimum spacing apart around the focus along one axis.
double label_step(const Basis& b, const Viewport& viewport, const Terrain& terrain,
                  const std::vector<double>& ladder, const geo::LatLon& focus, const bool latitude)
{
    const double min_px = kMinLabelSpacingPoints * viewport.scale;
    double best = ladder.front();
    for (const double step : ladder) {
        geo::LatLon other = focus;
        if (latitude)
            other.lat_deg += focus.lat_deg + step > 90.0 ? -step : step;
        else
            other.lon_deg += step;
        if (screen_spacing(b, viewport, terrain, focus, other) < min_px)
            break;
        best = step;
    }
    return best;
}

/// @brief Labels the grid lines of one axis where they cross the line of the
///        other axis through the focus, nearest the focus first.
void add_axis_labels(Builder& builder, const Basis& b, const Viewport& viewport, const ui::GlyphAtlas& atlas,
                     const Terrain& terrain, const geo::LatLon& focus, const double step, const bool latitude)
{
    const float pt = viewport.scale;
    const double centre_value = latitude ? focus.lat_deg : focus.lon_deg;
    const int64_t k0 = std::llround(centre_value / step);
    const int64_t distinct = latitude ? std::llround(180.0 / step) + 1 : std::llround(360.0 / step);
    const int64_t per_side = std::min<int64_t>(kMaxLabelsPerSide, distinct / 2);
    for (int64_t j = 0; j <= per_side; ++j) {
        for (const int64_t sign : {int64_t{1}, int64_t{-1}}) {
            if (j == 0 && sign < 0)
                continue;
            const int64_t k = k0 + sign * j;
            double value = static_cast<double>(k) * step;
            if (latitude && std::fabs(value) > 90.0 + 1e-9)
                continue;
            if (!latitude)
                value = std::remainder(value, 360.0); // (-180, 180]
            if (!latitude && value <= -180.0 + 1e-9)
                value += 360.0;
            const geo::LatLon at = latitude ? geo::LatLon{value, focus.lon_deg} : geo::LatLon{focus.lat_deg, value};
            const simd_double3 ground = ground_point(terrain, at);
            if (!surface_visible(b.position, geo::to_unit_vector(at) * kEarthRadiusKm))
                continue;
            const ScreenPoint sp = to_screen(b, viewport, ground - b.position);
            const simd_float2 p = sp.px;
            if (!sp.in_front || !on_screen(viewport, p, 0.0f))
                continue;
            const simd_float4 color = level_color(value, step);
            const std::string text = geo::format_grid_value(value, latitude, step);
            const bool placed =
                latitude ? add_label(builder, atlas, viewport, text, simd_make_float2(p.x + 7.0f * pt, p.y),
                                     simd_make_float2(0.0f, 0.5f), color, false)
                         : add_label(builder, atlas, viewport, text, simd_make_float2(p.x, p.y - 6.0f * pt),
                                     simd_make_float2(0.5f, 1.0f), color, false);
            if (placed)
                builder.out.markers.emplace_back(
                    marker(p, 2.5f * pt, 0.0f, color, render::MarkerShape::Dot, 0.0f));
        }
    }
}

} // namespace

ScreenPoint project_point(const render::FrameParams& frame, const Viewport& viewport, const simd_double3 world)
{
    const Basis b = basis(frame, viewport);
    return to_screen(b, viewport, world - b.position);
}

double pixels_per_km(const render::FrameParams& frame, const Viewport& viewport, const double distance_km)
{
    const double tan_y = std::tan(static_cast<double>(frame.fov_y_radians) * 0.5);
    return static_cast<double>(viewport.height) * 0.5 / (tan_y * std::max(distance_km, 1e-6));
}

std::vector<double> grid_ladder(const render::GridMode mode)
{
    std::vector<double> ladder;
    ladder.reserve(12);
    if (mode != render::GridMode::Degrees && mode != render::GridMode::DegreesMinutesSeconds)
        return ladder;
    for (const double d : {30.0, 10.0, 5.0, 1.0})
        ladder.emplace_back(d);
    if (mode == render::GridMode::DegreesMinutesSeconds) {
        for (const double m : {30.0, 10.0, 5.0, 1.0})
            ladder.emplace_back(m * kMinute);
        for (const double s : {30.0, 10.0, 5.0, 1.0})
            ladder.emplace_back(s * kSecond);
    }
    return ladder;
}

render::Annotations build_annotations(const render::FrameParams& frame, const Viewport& viewport,
                                      const AnnotationSettings& settings, const ui::GlyphAtlas& atlas)
{
    Builder builder;
    builder.out.markers.reserve(64);
    builder.out.glyphs.reserve(1024);
    builder.taken.reserve(64);
    builder.taken.insert(builder.taken.end(), settings.reserved.begin(), settings.reserved.end());
    if (viewport.width == 0 || viewport.height == 0 || atlas.image.width == 0)
        return builder.out;
    const Basis b = basis(frame, viewport);

    // Sky first: it wins any overlap with grid labels.
    if (settings.sky_markers) {
        const simd_double3 sun = simd_make_double3(frame.sun_dir.x, frame.sun_dir.y, frame.sun_dir.z);
        const simd_double3 moon = simd_make_double3(frame.moon_pos.x, frame.moon_pos.y, frame.moon_pos.z);
        const simd_double3 to_moon = moon - b.position;
        add_body(builder, b, viewport, atlas, sun, 1.5e8, kSunAngularRadius, "Sun", kSunColor);
        add_body(builder, b, viewport, atlas, to_moon, simd_length(to_moon),
                 kMoonRadiusKm / simd_length(to_moon), "Moon", kMoonColor);
        add_overhead(builder, b, viewport, atlas, settings.terrain, sun, "Sun overhead", kSunColor);
        add_overhead(builder, b, viewport, atlas, settings.terrain, moon, "Moon overhead", kMoonColor);
        for (const WorldLabel& label : settings.world_labels) {
            if (!surface_visible(b.position, simd_normalize(label.position) * kEarthRadiusKm))
                continue;
            const ScreenPoint sp = to_screen(b, viewport, label.position - b.position);
            if (!sp.in_front || !on_screen(viewport, sp.px, 0.0f))
                continue;
            const float pt = viewport.scale;
            builder.out.markers.emplace_back(marker(sp.px, 2.5f * pt, 0.0f, label.color, render::MarkerShape::Dot, 0.0f));
            add_label_near(builder, atlas, viewport, label.text,
                           {{simd_make_float2(sp.px.x, sp.px.y - 8.0f * pt), simd_make_float2(0.5f, 1.0f)},
                            {simd_make_float2(sp.px.x + 8.0f * pt, sp.px.y), simd_make_float2(0.0f, 0.5f)}},
                           label.color);
        }
    }

    CountryNames names = place_country_labels(frame, viewport, settings.countries, builder.taken);
    builder.out.labels = std::move(names.glyphs);
    builder.out.markers.insert(builder.out.markers.end(), names.leaders.begin(), names.leaders.end());

    const std::vector<double> ladder = grid_ladder(frame.grid);
    if (settings.grid_labels && !ladder.empty()) {
        const double lat_step = label_step(b, viewport, settings.terrain, ladder, settings.focus, true);
        const double lon_step = label_step(b, viewport, settings.terrain, ladder, settings.focus, false);
        add_axis_labels(builder, b, viewport, atlas, settings.terrain, settings.focus, lat_step, true);
        add_axis_labels(builder, b, viewport, atlas, settings.terrain, settings.focus, lon_step, false);
    }
    return builder.out;
}

} // namespace app

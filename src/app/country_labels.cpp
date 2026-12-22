#include "app/country_labels.h"

#include "app/surface_camera.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace app {

namespace {

constexpr float kMinPoints = 6.0f;       ///< font size
constexpr float kMaxPoints = 22.0f;
constexpr float kFillWidth = 0.8f;       ///< of the room at the label
constexpr float kFillHeight = 0.5f;
constexpr float kReticlePoints = 24.0f;  ///< half size of the area kept clear at the crosshair
constexpr float kMaxNudgePoints = 120.0f; ///< farthest a crowded-out name moves
constexpr double kSliver = 0.05;         ///< a visible part below this share of a country is not "in view"...
constexpr double kSliverPoints = 30.0;   ///< ...unless it is at least this big across

/// @brief Half space dot(p, normal) >= offset, relative to the camera (km).
struct Plane {
    simd_double3 normal;
    double offset;
};

/// @brief The view: what is visible and how it projects.
struct View {
    simd_double3 position;
    simd_double3 right;
    simd_double3 up;
    simd_double3 forward;
    double focal_px;
    simd_double2 centre_px;
    std::array<Plane, 5> planes; ///< screen edges, then the horizon
    size_t detail;               ///< which outlines to use
};

/// @brief The visible part of one landmass, projected.
struct Shape {
    std::vector<std::vector<simd_float2>> rings;
    double area;       ///< pixels^2
    simd_float2 centroid;
    float largest_share; ///< of the area, by its largest ring
    ScreenRect box;
};

/// @brief Where a name goes.
struct Spot {
    simd_float2 at;     ///< its centre
    float em;           ///< font size, pixels
    simd_float2 anchor; ///< the country's own centre
    bool outside;       ///< moved off its country: draw a leader
};

/// @brief A horizontal or vertical stretch of the shape's interior.
struct Interval {
    float from;
    float to;
};

View make_view(const render::FrameParams& frame, const Viewport& viewport)
{
    const simd_double3 forward = simd_normalize(frame.camera_forward);
    const simd_double3 right = simd_normalize(simd_cross(forward, frame.camera_up));
    const simd_double3 up = simd_cross(right, forward);
    const double tan_y = std::tan(static_cast<double>(frame.fov_y_radians) * 0.5);
    const double tan_x = tan_y * static_cast<double>(viewport.width) / static_cast<double>(viewport.height);
    const double cam_r = simd_length(frame.camera_pos);
    const double altitude = cam_r - kEarthRadiusKm;
    return View{
        .position = frame.camera_pos,
        .right = right,
        .up = up,
        .forward = forward,
        .focal_px = static_cast<double>(viewport.height) * 0.5 / tan_y,
        .centre_px = simd_make_double2(viewport.width * 0.5, viewport.height * 0.5),
        .planes = {{{simd_normalize(forward * tan_x + right), 0.0},
                    {simd_normalize(forward * tan_x - right), 0.0},
                    {simd_normalize(forward * tan_y + up), 0.0},
                    {simd_normalize(forward * tan_y - up), 0.0},
                    {frame.camera_pos / cam_r, kEarthRadiusKm * kEarthRadiusKm / cam_r - cam_r}}},
        .detail = altitude > 2000.0 ? size_t{0} : altitude > 150.0 ? size_t{1} : size_t{2},
    };
}

/// @brief Clips a ring by the view and projects what is left.
std::vector<simd_float2> visible_part(const View& view, const LandRing& ring, const double exaggeration,
                                      std::vector<simd_double3>& points, std::vector<simd_double3>& scratch)
{
    const simd_double3 centre = ring.centre * kEarthRadiusKm - view.position;
    const double reach = ring.radius_km + 9.0 * exaggeration;
    for (const Plane& plane : view.planes)
        if (simd_dot(centre, plane.normal) < plane.offset - reach)
            return {};
    const std::vector<simd_double4>& outline = ring.outlines[view.detail];
    points.clear();
    for (const simd_double4& v : outline)
        points.emplace_back(v.xyz * (kEarthRadiusKm + v.w * exaggeration) - view.position);
    for (const Plane& plane : view.planes) { // Sutherland-Hodgman
        scratch.clear();
        for (size_t i = 0; i < points.size(); ++i) {
            const simd_double3& a = points[i];
            const simd_double3& b = points[i + 1 < points.size() ? i + 1 : 0];
            const double da = simd_dot(a, plane.normal) - plane.offset;
            const double db = simd_dot(b, plane.normal) - plane.offset;
            if (da >= 0.0)
                scratch.emplace_back(a);
            if ((da >= 0.0) != (db >= 0.0))
                scratch.emplace_back(a + (b - a) * (da / (da - db)));
        }
        points.swap(scratch);
        if (points.size() < 3)
            return {};
    }
    std::vector<simd_float2> projected;
    projected.reserve(points.size());
    for (const simd_double3& p : points) {
        const double scale = view.focal_px / std::max(simd_dot(p, view.forward), 1e-9);
        projected.emplace_back(simd_make_float2(static_cast<float>(view.centre_px.x + simd_dot(p, view.right) * scale),
                                                static_cast<float>(view.centre_px.y - simd_dot(p, view.up) * scale)));
    }
    return projected;
}

/// @brief Gathers a landmass' visible rings with their common centroid.
Shape visible_shape(const View& view, const std::vector<LandRing>& rings, const double exaggeration,
                    std::vector<simd_double3>& points, std::vector<simd_double3>& scratch)
{
    Shape shape{.rings = {}, .area = 0.0, .centroid = {}, .largest_share = 0.0f, .box = {1e9f, 1e9f, -1e9f, -1e9f}};
    shape.rings.reserve(4);
    simd_double2 moment = simd_make_double2(0.0, 0.0);
    double largest = 0.0;
    for (const LandRing& ring : rings) {
        std::vector<simd_float2> part = visible_part(view, ring, exaggeration, points, scratch);
        if (part.size() < 3)
            continue;
        // Holes wind the other way, so they subtract by themselves.
        const simd_double2 origin = simd_make_double2(part[0].x, part[0].y);
        double area = 0.0;
        simd_double2 sum = simd_make_double2(0.0, 0.0);
        for (size_t i = 0; i < part.size(); ++i) {
            const simd_double2 a = simd_make_double2(part[i].x, part[i].y) - origin;
            const simd_float2 next = part[i + 1 < part.size() ? i + 1 : 0];
            const simd_double2 b = simd_make_double2(next.x, next.y) - origin;
            const double cross = a.x * b.y - a.y * b.x;
            area += cross * 0.5;
            sum += (a + b) * (cross / 6.0);
            shape.box = ScreenRect{std::min(shape.box.x0, part[i].x), std::min(shape.box.y0, part[i].y),
                                   std::max(shape.box.x1, part[i].x), std::max(shape.box.y1, part[i].y)};
        }
        shape.area += area;
        moment += sum + origin * area;
        largest = std::max(largest, std::fabs(area));
        shape.rings.emplace_back(std::move(part));
    }
    if (std::fabs(shape.area) > 1e-6) {
        const simd_double2 c = moment / shape.area;
        shape.centroid = simd_make_float2(static_cast<float>(c.x), static_cast<float>(c.y));
        shape.largest_share = static_cast<float>(largest / std::fabs(shape.area));
    } else {
        shape.centroid = simd_make_float2((shape.box.x0 + shape.box.x1) * 0.5f, (shape.box.y0 + shape.box.y1) * 0.5f);
        shape.largest_share = 0.0f;
    }
    shape.area = std::fabs(shape.area);
    return shape;
}

/// @brief The shape's interior along the line where coordinate `axis`
///        (0 = x, 1 = y) equals `at`.
std::vector<Interval> cross_section(const Shape& shape, const int32_t axis, const float at)
{
    std::vector<float> hits;
    hits.reserve(16);
    for (const std::vector<simd_float2>& ring : shape.rings) {
        for (size_t i = 0; i < ring.size(); ++i) {
            const simd_float2 a = ring[i];
            const simd_float2 b = ring[i + 1 < ring.size() ? i + 1 : 0];
            if ((a[axis] > at) != (b[axis] > at))
                hits.emplace_back(a[1 - axis] + (b[1 - axis] - a[1 - axis]) * (at - a[axis]) / (b[axis] - a[axis]));
        }
    }
    std::sort(hits.begin(), hits.end());
    std::vector<Interval> out;
    out.reserve(hits.size() / 2);
    for (size_t i = 0; i + 1 < hits.size(); i += 2)
        out.emplace_back(Interval{hits[i], hits[i + 1]});
    return out;
}

/// @brief Room centred on `at` within the interval containing it, if any.
std::optional<float> room_around(const std::vector<Interval>& intervals, const float at)
{
    for (const Interval& i : intervals)
        if (at >= i.from && at <= i.to)
            return 2.0f * std::min(at - i.from, i.to - at);
    return std::nullopt;
}

/// @brief Middles of the shape's wide cross-sections, nearest the centroid first.
std::vector<simd_float2> interior_points(const Shape& shape)
{
    constexpr int32_t kRows = 13;
    std::vector<std::pair<simd_float2, float>> found;
    found.reserve(32);
    float widest = 0.0f;
    for (int32_t row = 0; row < kRows; ++row) {
        const float y = shape.box.y0 + (shape.box.y1 - shape.box.y0) * (static_cast<float>(row) + 0.5f) / kRows;
        for (const Interval& i : cross_section(shape, 1, y)) {
            found.emplace_back(simd_make_float2((i.from + i.to) * 0.5f, y), i.to - i.from);
            widest = std::max(widest, i.to - i.from);
        }
    }
    std::vector<simd_float2> points;
    points.reserve(found.size());
    for (const std::pair<simd_float2, float>& f : found)
        if (f.second >= 0.4f * widest)
            points.emplace_back(f.first);
    std::sort(points.begin(), points.end(), [&](const simd_float2 a, const simd_float2 b) {
        return simd_distance_squared(a, shape.centroid) < simd_distance_squared(b, shape.centroid);
    });
    return points;
}

/// @brief The label's box at a position and font size.
ScreenRect label_rect(const CountryLabel& label, const simd_float2 at, const float em, const float pt)
{
    const simd_float2 half = label.text.size * (0.5f * em) + 1.5f * pt;
    return ScreenRect{at.x - half.x, at.y - half.y, at.x + half.x, at.y + half.y};
}

/// @brief On screen and clear of everything in `taken`.
bool is_free(const ScreenRect& r, const Viewport& viewport, const std::vector<ScreenRect>& taken)
{
    if (r.x0 < 0.0f || r.y0 < 0.0f || r.x1 > static_cast<float>(viewport.width) ||
        r.y1 > static_cast<float>(viewport.height))
        return false;
    return std::none_of(taken.begin(), taken.end(), [&](const ScreenRect& t) {
        return r.x0 < t.x1 && t.x0 < r.x1 && r.y0 < t.y1 && t.y0 < r.y1;
    });
}

/// @brief Moves a label's centre so that its box is on screen.
simd_float2 keep_on_screen(const CountryLabel& label, const simd_float2 at, const float em, const Viewport& viewport)
{
    const float pt = viewport.scale;
    const simd_float2 half = label.text.size * (0.5f * em) + 2.0f * pt;
    const simd_float2 size = simd_make_float2(static_cast<float>(viewport.width), static_cast<float>(viewport.height));
    return simd_max(simd_min(at, size - half), half);
}

/// @brief Finds a place for a name, or nullopt if there is no room.
std::optional<Spot> find_spot(const CountryLabel& label, const Shape& shape,
                                                       const Viewport& viewport, const std::vector<ScreenRect>& taken)
{
    const float pt = viewport.scale;
    std::vector<simd_float2> inside; // only computed when the centroid will not do
    simd_float2 centre = shape.centroid;
    std::optional<float> width = room_around(cross_section(shape, 1, centre.y), centre.x);
    std::optional<float> height = room_around(cross_section(shape, 0, centre.x), centre.y);
    if (!width && shape.largest_share > 0.5f) {
        // A bent country (Croatia, Vietnam): the nearest place well inside.
        inside = interior_points(shape);
        if (!inside.empty()) {
            centre = inside.front();
            width = room_around(cross_section(shape, 1, centre.y), centre.x);
            height = room_around(cross_section(shape, 0, centre.x), centre.y);
        }
    }
    // Archipelagos: the name goes across the islands.
    const float w = width.value_or((shape.box.x1 - shape.box.x0) * 0.7f);
    const float h = height.value_or((shape.box.y1 - shape.box.y0) * 0.7f);
    const float fit = std::min(kFillWidth * w / std::max(label.text.size.x, 0.1f),
                               kFillHeight * h / std::max(label.text.size.y, 0.1f));
    const float smallest = kMinPoints * pt;
    const float em = std::clamp(fit, smallest, kMaxPoints * pt);

    const auto try_at = [&](const simd_float2 at, const float size, const bool outside) -> std::optional<Spot> {
        const simd_float2 p = keep_on_screen(label, at, size, viewport);
        if (is_free(label_rect(label, p, size, pt), viewport, taken))
            return Spot{.at = p, .em = size, .anchor = centre, .outside = outside};
        return std::nullopt;
    };
    // On its centre, smaller if need be.
    for (float size = em;; size = std::max(size * 0.85f, smallest)) {
        if (const std::optional<Spot> spot = try_at(centre, size, false))
            return spot;
        if (size <= smallest)
            break;
    }
    if (label.minor)
        return std::nullopt;
    // Just above or below (clear of the crosshair), if that is still inside.
    for (const float size : {em, std::max(em * 0.7f, smallest)}) {
        const float farthest = 2.0f * kReticlePoints * pt + size * label.text.size.y;
        for (float step = 3.0f * pt; step <= farthest; step += 3.0f * pt) {
            for (const float side : {-1.0f, 1.0f}) {
                const simd_float2 at = simd_make_float2(centre.x, centre.y + side * step);
                const std::optional<Spot> spot = try_at(at, size, false);
                if (spot && room_around(cross_section(shape, 1, at.y), at.x))
                    return spot;
            }
        }
    }
    // Elsewhere inside (e.g. out from under the panel).
    if (inside.empty())
        inside = interior_points(shape);
    for (const float size : {em, smallest})
        for (const simd_float2 at : inside)
            if (const std::optional<Spot> spot = try_at(at, size, false))
                return spot;
    // Small and crowded: the nearest free spot around it.
    for (float distance = 5.0f * pt; distance <= kMaxNudgePoints * pt; distance += 4.0f * pt) {
        for (int32_t k = 0; k < 16; ++k) {
            const float angle = static_cast<float>(k) * static_cast<float>(geo::kPi) / 8.0f;
            const simd_float2 at = centre + simd_make_float2(std::cos(angle) * 1.6f, std::sin(angle)) * distance;
            if (const std::optional<Spot> spot = try_at(at, smallest, true))
                return spot;
        }
    }
    return std::nullopt;
}

/// @brief Draws a dot on the country and a line from it to the edge of its name.
void add_leader(std::vector<render::MarkerQuad>& out, const Spot& spot, const CountryLabel& label, const float pt)
{
    const simd_float4 color = simd_make_float4(label.line_color, 1.0f);
    out.emplace_back(render::MarkerQuad{
        .geometry = simd_make_float4(spot.anchor.x, spot.anchor.y, 1.5f * pt, 0.0f),
        .color = color,
        .style = simd_make_float4(static_cast<float>(render::MarkerShape::Dot), 0.0f, 0.0f, 0.0f),
    });
    const ScreenRect box = label_rect(label, spot.at, spot.em, pt);
    const simd_float2 end = simd_clamp(spot.anchor, simd_make_float2(box.x0, box.y0), simd_make_float2(box.x1, box.y1));
    const simd_float2 along = end - spot.anchor;
    const float length = simd_length(along);
    if (length < 3.0f * pt)
        return;
    const simd_float2 middle = (end + spot.anchor) * 0.5f;
    out.emplace_back(render::MarkerQuad{
        .geometry = simd_make_float4(middle.x, middle.y, length * 0.5f, std::atan2(along.y, along.x)),
        .color = color,
        .style = simd_make_float4(static_cast<float>(render::MarkerShape::Line), 0.75f * pt, 0.0f, 0.0f),
    });
}

} // namespace

CountryNames place_country_labels(const render::FrameParams& frame, const Viewport& viewport,
                                  const std::span<const CountryLabel> countries, std::vector<ScreenRect>& taken)
{
    CountryNames names;
    if (countries.empty() || viewport.width == 0 || viewport.height == 0)
        return names;
    names.glyphs.reserve(2048);
    names.leaders.reserve(64);
    const View view = make_view(frame, viewport);
    const double exaggeration = static_cast<double>(frame.terrain_exaggeration);
    const double sliver_px = kSliverPoints * kSliverPoints * viewport.scale * viewport.scale;
    const float clear = kReticlePoints * viewport.scale;
    const simd_float2 middle = simd_make_float2(viewport.width * 0.5f, viewport.height * 0.5f);
    taken.emplace_back(ScreenRect{middle.x - clear, middle.y - clear, middle.x + clear, middle.y + clear});

    std::vector<simd_double3> points;
    std::vector<simd_double3> scratch;
    points.reserve(4096);
    scratch.reserve(4096);
    for (const CountryLabel& label : countries) {
        // The landmass that shows most of itself carries the name.
        std::optional<Shape> best;
        double full_px = 0.0;
        for (const Landmass& land : label.lands) {
            Shape shape = visible_shape(view, land.rings, exaggeration, points, scratch);
            if (shape.rings.empty() || (best && shape.area <= best->area))
                continue;
            const double distance = std::max(simd_distance(view.position, land.rings.front().centre * kEarthRadiusKm), 1.0);
            full_px = land.area_km2 * (view.focal_px / distance) * (view.focal_px / distance);
            best = std::move(shape);
        }
        if (!best || (best->area < kSliver * full_px && best->area < sliver_px))
            continue;
        const std::optional<Spot> spot = find_spot(label, *best, viewport, taken);
        if (!spot)
            continue;
        taken.emplace_back(label_rect(label, spot->at, spot->em, viewport.scale));
        if (spot->outside)
            add_leader(names.leaders, *spot, label, viewport.scale);
        const std::vector<render::GlyphQuad> text =
            ui::place_label(label.text, spot->at, spot->em, simd_make_float4(label.color, 1.0f));
        names.glyphs.insert(names.glyphs.end(), text.begin(), text.end());
    }
    return names;
}

} // namespace app

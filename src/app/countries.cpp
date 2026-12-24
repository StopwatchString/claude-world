#include "app/countries.h"

#include "app/surface_camera.h"
#include "assets/assets.h"
#include "geo/country_shapes.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <span>

namespace app {

namespace {

constexpr size_t kWrapLength = 13; ///< longer names go on two lines
constexpr double kLandGapDegrees = 4.0;   ///< land farther apart than this is labelled separately
constexpr double kMinRingShare = 0.002;   ///< of the largest ring's area
constexpr double kMinorAreaKm2 = 3500.0;
/// @brief Detail of the outlines used to place labels (degrees).
constexpr std::array<double, 3> kOutlineTolerances = {0.1, 0.01, 0.001};

/// @brief A color as OKLab (perceptual) and as linear sRGB.
struct Swatch {
    simd_float3 lab;
    simd_float3 linear;
};

/// @brief Bounding box of one ring in degrees.
struct Box {
    double lat0;
    double lat1;
    double lon0;
    double lon1;
};

simd_float3 oklab_to_linear(const simd_float3 lab)
{
    const float l = std::pow(lab.x + 0.3963377774f * lab.y + 0.2158037573f * lab.z, 3.0f);
    const float m = std::pow(lab.x - 0.1055613458f * lab.y - 0.0638541728f * lab.z, 3.0f);
    const float s = std::pow(lab.x - 0.0894841775f * lab.y - 1.2914855480f * lab.z, 3.0f);
    return simd_make_float3(4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s,
                            -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s,
                            -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s);
}

/// @brief Approximate sRGB encoding.
simd_float3 to_srgb(const simd_float3 linear)
{
    return simd_make_float3(std::pow(linear.x, 1.0f / 2.2f), std::pow(linear.y, 1.0f / 2.2f),
                            std::pow(linear.z, 1.0f / 2.2f));
}

/// @brief `count` different clear but not garish colors: golden-angle hues at
///        three lightnesses.
std::vector<Swatch> make_palette(const size_t count)
{
    std::vector<Swatch> palette;
    palette.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const float hue = static_cast<float>(i) * 2.39996323f;
        const float lightness = 0.70f + 0.07f * static_cast<float>(i % 3);
        float chroma = 0.155f;
        Swatch swatch{};
        for (; chroma > 0.02f; chroma -= 0.005f) {
            swatch.lab = simd_make_float3(lightness, chroma * std::cos(hue), chroma * std::sin(hue));
            swatch.linear = oklab_to_linear(swatch.lab);
            if (simd_reduce_min(swatch.linear) >= 0.0f && simd_reduce_max(swatch.linear) <= 1.0f)
                break;
        }
        swatch.linear = simd_clamp(swatch.linear, 0.0f, 1.0f);
        palette.emplace_back(swatch);
    }
    return palette;
}

/// @brief Direction of the middle of the ring with the most points.
simd_double3 main_centre(const geo::CountryShape& shape)
{
    simd_double3 sum = simd_make_double3(0.0, 0.0, 1e-9);
    size_t most = 0;
    for (const std::vector<geo::LatLon>& ring : shape.rings) {
        if (ring.size() <= most)
            continue;
        most = ring.size();
        sum = simd_make_double3(0.0, 0.0, 1e-9);
        for (const geo::LatLon& p : ring)
            sum += geo::to_unit_vector(p);
    }
    return simd_normalize(sum);
}

/// @brief Gives each country a palette color of its own, as different as
///        possible from those already given to countries nearby.
/// @param order Countries in the order they get to choose.
std::vector<Swatch> assign_colors(const std::span<const geo::CountryShape> shapes,
                                  const std::vector<std::pair<uint32_t, uint32_t>>& neighbours,
                                  const std::vector<size_t>& order)
{
    const size_t count = shapes.size();
    const std::vector<Swatch> palette = make_palette(count);
    std::vector<bool> touching(count * count, false);
    for (const std::pair<uint32_t, uint32_t>& pair : neighbours)
        touching[pair.first * count + pair.second] = touching[pair.second * count + pair.first] = true;
    std::vector<simd_double3> centres;
    centres.reserve(count);
    for (const geo::CountryShape& shape : shapes)
        centres.emplace_back(main_centre(shape));

    std::vector<Swatch> colors(count);
    std::vector<bool> taken(count, false);
    for (size_t done = 0; done < count; ++done) {
        const size_t country = order[done];
        size_t best = 0;
        float best_score = -1.0f;
        for (size_t c = 0; c < count; ++c) {
            if (taken[c])
                continue;
            float score = std::numeric_limits<float>::max();
            for (size_t k = 0; k < done; ++k) {
                const size_t other = order[k];
                // Likeness matters less with distance (1 unit = 5 degrees).
                const double apart = simd_distance(centres[country], centres[other]) * 180.0 / geo::kPi / 5.0;
                const float slack = touching[country * count + other] ? 1.0f : 2.5f + static_cast<float>(apart);
                score = std::min(score, simd_distance(palette[c].lab, colors[other].lab) * slack);
            }
            if (score > best_score) {
                best_score = score;
                best = c;
            }
        }
        taken[best] = true;
        colors[country] = palette[best];
    }
    return colors;
}

/// @brief Area enclosed by a ring (km^2).
double ring_area_km2(const std::vector<geo::LatLon>& ring)
{
    double sum = 0.0;
    for (size_t i = 0; i + 1 < ring.size(); ++i)
        sum += geo::to_radians(ring[i + 1].lon_deg - ring[i].lon_deg) *
               (std::sin(geo::to_radians(ring[i].lat_deg)) + std::sin(geo::to_radians(ring[i + 1].lat_deg)));
    return std::fabs(sum) * 0.5 * kEarthRadiusKm * kEarthRadiusKm;
}

/// @brief True if the boxes come within kLandGapDegrees of each other.
bool are_close(const Box& a, const Box& b)
{
    const double lat = std::max(a.lat0, b.lat0) - std::min(a.lat1, b.lat1);
    double lon = std::max(a.lon0, b.lon0) - std::min(a.lon1, b.lon1);
    lon = std::min(lon, 360.0 - (std::max(a.lon1, b.lon1) - std::min(a.lon0, b.lon0))); // across the antimeridian
    const double cos_lat = std::cos(geo::to_radians((a.lat0 + a.lat1 + b.lat0 + b.lat1) * 0.25));
    return lat < kLandGapDegrees && lon * cos_lat < kLandGapDegrees;
}

/// @brief Builds a ring's outlines at each level of detail.
LandRing make_ring(const std::vector<geo::LatLon>& ring, const geo::ElevationMap* elevation)
{
    LandRing out{};
    for (size_t level = 0; level < out.outlines.size(); ++level) {
        const std::vector<geo::LatLon> points = geo::simplify_ring(ring, kOutlineTolerances[level]);
        out.outlines[level].reserve(points.size());
        for (size_t i = 0; i + 1 < points.size(); ++i) // closed implicitly
            out.outlines[level].emplace_back(simd_make_double4(
                geo::to_unit_vector(points[i]),
                elevation != nullptr ? elevation->height_m(points[i]) * 0.001 : 0.0));
    }
    simd_double3 sum = simd_make_double3(0.0, 0.0, 0.0);
    for (const simd_double4& v : out.outlines[0])
        sum += v.xyz;
    out.centre = simd_length(sum) > 1e-9 ? simd_normalize(sum) : simd_make_double3(0.0, 0.0, 1.0);
    for (const simd_double4& v : out.outlines.back())
        out.radius_km = std::max(out.radius_km, simd_distance(v.xyz, out.centre) * kEarthRadiusKm);
    out.radius_km *= 1.02;
    return out;
}

/// @brief Groups a country's rings into landmasses, largest first.
std::vector<Landmass> make_lands(const geo::CountryShape& shape, const geo::ElevationMap* elevation)
{
    const size_t count = shape.rings.size();
    std::vector<Box> boxes;
    std::vector<double> areas;
    boxes.reserve(count);
    areas.reserve(count);
    for (const std::vector<geo::LatLon>& ring : shape.rings) {
        Box box{90.0, -90.0, 180.0, -180.0};
        for (const geo::LatLon& p : ring)
            box = Box{std::min(box.lat0, p.lat_deg), std::max(box.lat1, p.lat_deg), std::min(box.lon0, p.lon_deg),
                      std::max(box.lon1, p.lon_deg)};
        boxes.emplace_back(box);
        areas.emplace_back(ring_area_km2(ring));
    }
    std::vector<size_t> order(count);
    std::iota(order.begin(), order.end(), size_t{0});
    std::sort(order.begin(), order.end(), [&](const size_t a, const size_t b) { return areas[a] > areas[b]; });
    std::vector<Landmass> lands;
    lands.reserve(4);
    std::vector<bool> grouped(count, false);
    for (const size_t seed : order) {
        if (grouped[seed])
            continue;
        std::vector<size_t> members = {seed};
        grouped[seed] = true;
        for (size_t i = 0; i < members.size(); ++i)
            for (const size_t other : order)
                if (!grouped[other] && are_close(boxes[members[i]], boxes[other])) {
                    grouped[other] = true;
                    members.emplace_back(other);
                }
        Landmass land{.rings = {}, .area_km2 = 0.0};
        land.rings.reserve(members.size());
        for (const size_t i : members) {
            land.area_km2 += areas[i];
            if (areas[i] >= kMinRingShare * areas[seed]) // islets would not move the centre
                land.rings.emplace_back(make_ring(shape.rings[i], elevation));
        }
        lands.emplace_back(std::move(land));
    }
    return lands;
}

/// @brief Area of a country's largest landmass (km^2).
double land_area(const std::vector<Landmass>& lands)
{
    return lands.empty() ? 0.0 : lands.front().area_km2;
}

/// @brief Breaks a long name at the space nearest its middle.
std::string wrap_name(const std::string& name)
{
    if (name.size() <= kWrapLength)
        return name;
    size_t best = std::string::npos;
    size_t best_off = name.size();
    for (size_t i = name.find(' '); i != std::string::npos; i = name.find(' ', i + 1)) {
        const size_t off = i > name.size() / 2 ? i - name.size() / 2 : name.size() / 2 - i;
        if (off < best_off) {
            best_off = off;
            best = i;
        }
    }
    std::string wrapped = name;
    if (best != std::string::npos)
        wrapped[best] = '\n';
    return wrapped;
}

} // namespace

std::optional<Countries> load_countries(const geo::ElevationMap* elevation)
{
    const std::optional<assets::Blob> shp = assets::load("ne_10m_admin_0_countries.shp");
    const std::optional<assets::Blob> dbf = assets::load("ne_10m_admin_0_countries.dbf");
    if (!shp || !dbf)
        return std::nullopt;
    const std::optional<std::vector<geo::CountryShape>> shapes = geo::parse_country_shapes(shp->bytes(), dbf->bytes());
    if (!shapes)
        return std::nullopt;
    const size_t count = shapes->size();
    std::vector<std::vector<Landmass>> lands;
    std::vector<std::string> names;
    lands.reserve(count);
    names.reserve(count);
    for (const geo::CountryShape& shape : *shapes) {
        lands.emplace_back(make_lands(shape, elevation));
        names.emplace_back(wrap_name(shape.name));
    }
    std::vector<size_t> order(count);
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(),
                     [&](const size_t a, const size_t b) { return land_area(lands[a]) > land_area(lands[b]); });

    Countries out{};
    out.borders = geo::build_border_map(*shapes);
    const std::vector<Swatch> swatches = assign_colors(*shapes, out.borders.neighbours, order);
    ui::LabelAtlas atlas = ui::build_label_atlas(names);
    out.label_atlas = std::move(atlas.image);
    out.colors.reserve(count);
    for (const Swatch& swatch : swatches)
        out.colors.emplace_back(swatch.linear);
    std::vector<bool> small(count, false);
    for (size_t i = 0; i < count; ++i)
        small[i] = land_area(lands[i]) < kMinorAreaKm2;
    out.labels.reserve(count);
    for (const size_t i : order) {
        const simd_float3 tint = simd_mix(swatches[i].linear, simd_make_float3(1.0f, 1.0f, 1.0f), 0.82f);
        out.labels.emplace_back(CountryLabel{
            .lands = std::move(lands[i]),
            .minor = !(*shapes)[i].sovereign && small[i],
            .color = to_srgb(tint),
            .line_color = to_srgb(swatches[i].linear),
            .text = std::move(atlas.texts[i]),
        });
    }
    return out;
}

} // namespace app

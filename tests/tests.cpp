// Minimal self-contained unit tests for the non-GPU code (no framework
// dependency): geo conversions, astro time, and the sphere mesh.

#include "assets/assets.h"
#include "astro/frames.h"
#include "astro/spk.h"
#include "astro/sun_moon.h"
#include "astro/time.h"
#include "geo/borders.h"
#include "geo/country_shapes.h"
#include "geo/geo.h"
#include "app/fish.h"
#include "app/horse.h"
#include "app/surface_camera.h"
#include "geo/dms.h"
#include "geo/elevation.h"
#include "app/render_scale.h"
#include "input/input.h"
#include "render/world_map.h"

#include <simd/simd.h>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <iostream>
#include <optional>
#include <set>
#include <string_view>
#include <vector>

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

void test_dms()
{
    expect_g("dms north", geo::format_dms(40.446195, true) == "40°26′46.3″N");
    expect_g("dms west", geo::format_dms(-79.948862, false) == "79°56′55.9″W");
    expect_g("dms carry", geo::format_dms(10.99999999, true) == "11°00′00.0″N");
    expect_g("grid deg", geo::format_grid_value(40.0, true, 5.0) == "40°N");
    expect_g("grid zero", geo::format_grid_value(0.0, false, 10.0) == "0°");
    expect_g("grid 180", geo::format_grid_value(180.0, false, 30.0) == "180°");
    expect_g("grid min", geo::format_grid_value(-112.5, false, 10.0 / 60.0) == "112°30′W");
    expect_g("grid sec", geo::format_grid_value(36.0 + 6.0 / 60.0 + 30.0 / 3600.0, true, 10.0 / 3600.0) ==
                             "36°06′30″N");
    expect_g("grid tenth", geo::format_grid_value(-(1.0 / 3600.0) * 0.5, true, 0.1 / 3600.0) == "0°00′00.5″S");
    expect_g("step degrees", geo::format_step(5.0) == "5°");
    expect_g("step minutes", geo::format_step(10.0 / 60.0) == "10′");
    expect_g("step seconds", geo::format_step(0.5 / 3600.0) == "0.5″");
    expect_near_g("nice 3 deg", geo::nice_step(3.0), 2.0, 1e-12);
    expect_near_g("nice 0.2 deg", geo::nice_step(0.2), 10.0 / 60.0, 1e-12);
    expect_near_g("nice tiny", geo::nice_step(1e-9), 0.1 / 3600.0, 1e-15);
}

void test_camera()
{
    // North-up, straight down: the camera is straight above the focus, looks
    // at it, and screen up is north.
    const app::SurfaceCamera top{.focus = {.lat_deg = 40.0, .lon_deg = -100.0}, .heading_deg = 0.0, .tilt_deg = 0.0,
                                 .range_km = 500.0, .focus_ground_km = 0.0};
    const app::CameraPose p = app::pose(top);
    const simd_double3 focus = geo::to_unit_vector(top.focus) * app::kEarthRadiusKm;
    expect_near_g("top altitude", p.altitude_km, 500.0, 1e-6);
    expect_near_g("looks at focus", simd_dot(simd_normalize(focus - p.position), p.forward), 1.0, 1e-12);
    expect_g("north is up", simd_dot(p.up, simd_make_double3(0.0, 0.0, 1.0)) > 0.7);

    // Collision: a near-horizontal tilt at close range would put the camera
    // under the ground; constrain() lowers the tilt to stay above it.
    const app::Terrain sea{.map = nullptr, .exaggeration = 1.0, .craters = {}};
    const app::SurfaceCamera low = app::constrain(app::SurfaceCamera{
        .focus = {.lat_deg = 10.0, .lon_deg = 20.0}, .heading_deg = 30.0, .tilt_deg = 89.0, .range_km = 0.1,
        .focus_ground_km = 0.0}, sea);
    expect_g("tilt reduced", low.tilt_deg < 89.0);
    expect_g("camera above ground", app::camera_clearance_km(low, sea) >= app::kMinCameraAltitudeKm - 1e-9);
    // Far away the same tilt is fine.
    const app::SurfaceCamera far = app::constrain(app::SurfaceCamera{
        .focus = {.lat_deg = 10.0, .lon_deg = 20.0}, .heading_deg = 30.0, .tilt_deg = 60.0, .range_km = 20000.0,
        .focus_ground_km = 0.0}, sea);
    expect_near_g("tilt kept when clear", far.tilt_deg, 60.0, 1e-9);

    // Grid stepping with heading 0 walks exactly along lat/long.
    const app::SurfaceCamera stepped = app::step_grid(top, 3, -2, 0.5);
    expect_near_g("step lon", stepped.focus.lon_deg, -98.5, 1e-9);
    expect_near_g("step lat", stepped.focus.lat_deg, 39.0, 1e-9);

    // Panning 111.195 km north moves ~1 degree of latitude.
    const app::SurfaceCamera panned = app::pan_km(top, 0.0, 111.19492664);
    expect_near_g("pan north", panned.focus.lat_deg, 41.0, 1e-6);
    // Panning sideways stays on the parallel with north up.
    const app::SurfaceCamera sideways = app::pan_km(top, 100.0, 0.0);
    expect_near_g("pan east keeps latitude", sideways.focus.lat_deg, 40.0, 1e-9);
    expect_near_g("pan east keeps heading", sideways.heading_deg, 0.0, 1e-9);

    // Holding a direction across a pole glides straight over it: from one
    // frame to the next the view never turns by more than the ground moved.
    for (const double pole : {1.0, -1.0}) {
        app::SurfaceCamera polar = top;
        polar.focus = {.lat_deg = pole * 85.0, .lon_deg = 30.0};
        double worst = 1.0;
        for (int32_t i = 0; i < 200; ++i) {
            const app::SurfaceCamera next = app::constrain(app::pan_km(polar, 0.5, pole * 10.0), sea);
            worst = std::min(worst, simd_dot(app::pose(polar).up, app::pose(next).up));
            polar = next;
        }
        expect_g("no spin at the pole", worst > std::cos(geo::to_radians(0.2)));
        expect_g("crossed the pole", pole * polar.focus.lat_deg < 80.0 && std::fabs(polar.focus.lon_deg - 30.0) > 90.0);
        // With north locked the turn is limited instead.
        polar.focus.lat_deg = pole * 90.0;
        polar = app::constrain(polar, sea);
        polar.heading_deg = 0.0;
        const app::SurfaceCamera locked = app::pan_km(polar, 500.0, 0.0, 1.5);
        expect_near_g("locked turn limit", geo::wrap_longitude(locked.focus.lon_deg - polar.focus.lon_deg), 1.5, 1e-6);
        expect_near_g("locked heading", locked.heading_deg, 0.0, 1e-9);
    }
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
    const std::optional<assets::Blob> file = assets::load("de440s.bsp");
    const std::optional<astro::SpkFile> spk = file ? astro::SpkFile::parse(file->bytes()) : std::nullopt;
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

/// @brief The real ground heights, if they have been downloaded.
std::optional<geo::ElevationMap> load_etopo1()
{
    std::optional<std::vector<int16_t>> heights = assets::load_heights();
    return heights ? geo::ElevationMap::from_samples(21600, 10801, std::move(*heights)) : std::nullopt;
}

void test_terrain()
{
    // 8 x 5 lattice: lon -180, -135, ... 135; lat 90, 45, 0, -45, -90.
    std::vector<int16_t> samples(8 * 5, 3000);
    samples[2 * 8 + 4] = -500; // lat 0, lon 0: below sea level -> clamped to 0
    const std::optional<geo::ElevationMap> map = geo::ElevationMap::from_samples(8, 5, std::vector<int16_t>(samples));
    expect_g("map built", map.has_value());
    if (!map)
        return;
    expect_near_g("clamped", map->height_m({.lat_deg = 0.0, .lon_deg = 0.0}), 0.0, 1e-9);
    expect_near_g("bilinear", map->height_m({.lat_deg = 0.0, .lon_deg = 22.5}), 1500.0, 1e-6);
    expect_near_g("wraps 180", map->height_m({.lat_deg = 0.0, .lon_deg = 179.0}), 3000.0, 1e-6);
    expect_g("bad size", !geo::ElevationMap::from_samples(8, 4, std::vector<int16_t>(samples)).has_value());

    // On a 3 km plateau the focus sits on the ground and the camera stays
    // above it, even looking along the ground from 100 m.
    const app::Terrain plateau{.map = &*map, .exaggeration = 1.0, .craters = {}};
    const app::SurfaceCamera cam = app::constrain(
        app::SurfaceCamera{.focus = {.lat_deg = 60.0, .lon_deg = -150.0}, .heading_deg = 10.0, .tilt_deg = 89.0,
                           .range_km = 0.1, .focus_ground_km = 0.0},
        plateau);
    expect_near_g("focus on ground", cam.focus_ground_km, 3.0, 1e-9);
    expect_g("above plateau", app::camera_clearance_km(cam, plateau) >= app::kMinCameraAltitudeKm - 1e-9);
    const app::Terrain doubled{.map = &*map, .exaggeration = 2.0, .craters = {}};
    expect_near_g("exaggeration", app::ground_km(doubled, {.lat_deg = 60.0, .lon_deg = -150.0}), 6.0, 1e-9);

    const std::optional<geo::ElevationMap> etopo = load_etopo1();
    if (!etopo) {
        std::cout << "SKIP ETOPO1 tests: assets/etopo1_ice_g_i2.bin missing (scripts/fetch-assets.sh)\n";
        return;
    }
    expect_g("everest", etopo->height_m({.lat_deg = 27.988, .lon_deg = 86.925}) > 7000.0);
    const double denver = etopo->height_m({.lat_deg = 39.7392, .lon_deg = -104.9903});
    expect_g("denver", denver > 1500.0 && denver < 1750.0);
    expect_near_g("pacific", etopo->height_m({.lat_deg = 0.0, .lon_deg = -140.0}), 0.0, 1e-9);
    expect_g("max", etopo->max_height_m() > 8000);
}

void test_craters()
{
    // A crater on a 3 km plateau: bowl bottom = 3 km - depth, rim raised,
    // and a downward ray from above lands in the bowl.
    std::vector<int16_t> samples(8 * 5, 3000);
    const std::optional<geo::ElevationMap> map = geo::ElevationMap::from_samples(8, 5, std::vector<int16_t>(samples));
    if (!map)
        return;
    const geo::LatLon at{.lat_deg = 45.0, .lon_deg = -135.0};
    const app::Crater crater{.dir = geo::to_unit_vector(at), .radius_km = 0.5, .depth_km = 0.15, .scorch_km = 1.0,
                             .created_s = 0.0, .grow_s = 0.0};
    app::EditTimeline timeline{.edits = {}, .applied = 0};
    app::push_edit(timeline, crater);
    const app::Terrain t{.map = &*map, .exaggeration = 1.0, .craters = app::applied_edits(timeline)};
    expect_near_g("crater floor", app::ground_km(t, at), 3.0 - 0.15 + 0.18 * 0.15 * std::exp(-1.0 / (0.35 * 0.35)),
                  1e-6);
    const simd_double3 up = geo::to_unit_vector(at);
    const simd_double3 east = simd_normalize(simd_cross(simd_make_double3(0, 0, 1), up));
    const simd_double3 rim_dir = simd_normalize(up * app::kEarthRadiusKm + east * 0.5);
    expect_g("rim raised", app::ground_km(t, geo::from_vector(rim_dir)) > 3.0 + 0.02);

    const std::optional<simd_double3> hit = app::raycast_ground(t, up * (app::kEarthRadiusKm + 10.0), -up);
    expect_g("ray hits", hit.has_value());
    if (hit)
        expect_near_g("ray in bowl", simd_length(*hit) - app::kEarthRadiusKm, app::ground_km(t, at), 1e-6);
    expect_g("ray misses", !app::raycast_ground(t, up * (app::kEarthRadiusKm + 10.0), up).has_value());

    // Undo/redo, and a new edit after undo drops the redo branch.
    app::push_edit(timeline, crater);
    expect_g("two edits", timeline.applied == 2);
    expect_g("undo", app::step_timeline(timeline, -1) == -1 && timeline.applied == 1);
    expect_g("undo clamps", app::step_timeline(timeline, -5) == -1 && timeline.applied == 0);
    expect_g("redo", app::step_timeline(timeline, 1) == 1 && timeline.applied == 1);
    app::push_edit(timeline, crater);
    expect_g("branch dropped", timeline.edits.size() == 2 && app::step_timeline(timeline, 1) == 0);
}

void test_horse()
{
    // Untouched: standing on the pole. A charge right under it: airborne,
    // then on its back. Undo: standing again.
    app::EditTimeline timeline{.edits = {}, .applied = 0};
    app::Terrain sea{.map = nullptr, .exaggeration = 1.0, .craters = {}};
    const app::HorseState calm = app::horse_state(sea, 10.0, 1.0);
    expect_g("horse alive", calm.alive && std::abs(simd_length(calm.position) - app::kEarthRadiusKm) < 1e-9);
    app::push_edit(timeline, app::Crater{.dir = simd_make_double3(0.0, 0.0, 1.0), .radius_km = 0.015,
                                         .depth_km = 0.003, .scorch_km = 0.05, .created_s = 0.0, .grow_s = 0.0});
    sea.craters = app::applied_edits(timeline);
    const app::HorseState flying = app::horse_state(sea, 1.0, 1.0);
    expect_g("horse flung", !flying.alive && simd_length(flying.position) - app::kEarthRadiusKm > 0.005);
    const app::HorseState landed = app::horse_state(sea, 60.0, 1.0);
    expect_near_g("horse on its back", simd_length(landed.spin), 3.14159265358979, 1e-6);
    static_cast<void>(app::step_timeline(timeline, -1));
    sea.craters = app::applied_edits(timeline);
    expect_g("undo saves the horse", app::horse_state(sea, 60.0, 1.0).alive);
}

/// @brief Checks that each fish moves the way it faces, along the surface.
bool heads_lead(const std::vector<app::FishLoop>& loops)
{
    const std::vector<app::Fish> before = app::school_of_fish(loops, 100.0);
    const std::vector<app::Fish> after = app::school_of_fish(loops, 100.1);
    for (size_t i = 0; i < before.size(); ++i) {
        const simd_double3 step = simd_normalize(after[i].dir - before[i].dir);
        if (simd_dot(step, before[i].forward) < 0.99 || std::abs(simd_dot(before[i].dir, before[i].forward)) > 1e-9)
            return false;
    }
    return !before.empty();
}

void test_fish()
{
    const std::vector<app::FishLoop> few = app::stock_oceans(nullptr);
    expect_g("fish swim forward", heads_lead(few));

    const app::Fish fish = app::school_of_fish(few, 0.0).front();
    const simd_double3 above = fish.dir * (app::kEarthRadiusKm + 3000.0);
    expect_g("fish in view", app::fish_in_view(fish, above, -fish.dir, 0.5));
    expect_g("fish behind the camera", !app::fish_in_view(fish, above, fish.dir, 0.5));
    expect_g("fish behind the Earth", !app::fish_in_view(fish, -above, fish.dir, 0.5));

    const std::optional<geo::ElevationMap> map = load_etopo1();
    if (!map) {
        std::cout << "stocked oceans: skipped (no elevation data)\n";
        return;
    }
    const std::vector<app::FishLoop> loops = app::stock_oceans(&*map);
    expect_g("stocked fish swim forward", heads_lead(loops));
    // From nose to tail they keep to the sea (the odd small island aside).
    size_t points = 0;
    size_t ashore = 0;
    for (int32_t t = 0; t < 300; ++t)
        for (const app::Fish& f : app::school_of_fish(loops, static_cast<double>(t)))
            for (const double along : {-0.5, 0.0, 0.5}) {
                const simd_double3 at = f.dir + f.forward * (along * f.length_km / app::kEarthRadiusKm);
                ++points;
                if (map->height_m(geo::from_vector(at)) > 0.0)
                    ++ashore;
            }
    std::cout << std::format("oceans: {} fish, {} of {} points ashore\n", loops.size(), ashore, points);
    expect_g("plenty of fish", loops.size() > 200 && loops.size() <= 1024);
    expect_g("fish at sea", ashore * 200 < points);
}

/// @brief A square ring, clockwise (the country is on the right).
std::vector<geo::LatLon> square(const double lat, const double lon, const double size)
{
    return {{lat, lon}, {lat + size, lon}, {lat + size, lon + size}, {lat, lon + size}, {lat, lon}};
}

/// @brief Distinct segments of one level.
std::set<std::array<uint32_t, 5>> level_segments(const geo::BorderMap& map, const size_t level)
{
    const geo::BorderLevel& grid = map.levels[level];
    std::set<std::array<uint32_t, 5>> out;
    for (uint32_t i = map.cell_starts[grid.first_cell]; i < map.cell_starts[grid.first_cell + grid.columns * grid.rows]; ++i) {
        const geo::BorderSegment& s = map.segments[map.cell_segments[i]];
        out.insert({static_cast<uint32_t>(s.lon0), static_cast<uint32_t>(s.lat0), static_cast<uint32_t>(s.lon1),
                    static_cast<uint32_t>(s.lat1), s.countries});
    }
    return out;
}

void test_borders()
{
    expect_g("angle units wrap", geo::to_angle_units(180.0) == geo::to_angle_units(-180.0));

    // Two squares side by side: 7 lines, the shared one stored once with both.
    std::vector<geo::CountryShape> pair;
    pair.reserve(2);
    pair.emplace_back(geo::CountryShape{"West", true, {square(10.0, 10.0, 10.0)}});
    pair.emplace_back(geo::CountryShape{"East", true, {square(10.0, 20.0, 10.0)}});
    const geo::BorderMap map = geo::build_border_map(pair);
    expect_g("neighbours", map.neighbours.size() == 1);
    for (size_t level = 0; level < map.levels.size(); ++level) {
        const std::set<std::array<uint32_t, 5>> segments = level_segments(map, level);
        int32_t shared = 0;
        for (const std::array<uint32_t, 5>& s : segments)
            shared += (s[4] >> 16) != 0 && (s[4] & 0xffff) != 0 ? 1 : 0;
        expect_g(std::format("7 lines at level {}", level), segments.size() == 7);
        expect_g(std::format("1 shared line at level {}", level), shared == 1);
    }

    const std::optional<assets::Blob> shp = assets::load("ne_10m_admin_0_countries.shp");
    const std::optional<assets::Blob> dbf = assets::load("ne_10m_admin_0_countries.dbf");
    const std::optional<std::vector<geo::CountryShape>> world =
        shp && dbf ? geo::parse_country_shapes(shp->bytes(), dbf->bytes()) : std::nullopt;
    if (!world) {
        std::cout << "skipping country tests (no assets)\n";
        return;
    }
    expect_g("country count", world->size() > 200);
    const geo::BorderMap borders = geo::build_border_map(*world);
    for (size_t level = 0; level < borders.levels.size(); ++level) {
        // Every country stays on the map, and no line is stored in both
        // directions (which would draw two countries over each other).
        const std::set<std::array<uint32_t, 5>> segments = level_segments(borders, level);
        std::set<uint32_t> seen;
        size_t doubled = 0;
        for (const std::array<uint32_t, 5>& s : segments) {
            seen.insert(s[4] >> 16);
            seen.insert(s[4] & 0xffff);
            const std::set<std::array<uint32_t, 5>>::const_iterator back =
                segments.lower_bound({s[2], s[3], s[0], s[1], 0});
            if (back != segments.end() && (*back)[0] == s[2] && (*back)[1] == s[3] && (*back)[2] == s[0] &&
                (*back)[3] == s[1])
                ++doubled;
        }
        seen.erase(0);
        std::cout << std::format("borders level {}: {} segments, {} countries, {} doubled\n", level, segments.size(),
                                 seen.size(), doubled);
        expect_g(std::format("all countries at level {}", level), seen.size() == world->size());
        expect_g(std::format("no doubled lines at level {}", level), doubled == 0);
    }
}

/// @brief The gamepad's two sets of actions, and time repeating while held.
void test_gamepad()
{
    using input::Control;
    input::Repeat back{};
    input::Repeat forward{};
    const auto act = [&](const uint32_t held, const uint32_t previous) {
        input::PadView pad{};
        pad.connected = true;
        pad.held = held;
        return input::gamepad_actions(pad, previous, back, forward, 0.1f);
    };
    const uint32_t lb = input::control_bit(Control::LeftBumper);
    const auto bit = [](const Control c) { return input::control_bit(c); };
    expect_g("B undoes", act(bit(Control::East), 0).edit_steps == -1);
    expect_g("LB+B redoes", act(lb | bit(Control::East), lb).edit_steps == 1);
    expect_g("a held button acts once", act(bit(Control::East), bit(Control::East)).edit_steps == 0);
    expect_g("A fires with and without LB",
             act(bit(Control::South), 0).fire_charge && act(lb | bit(Control::South), lb).fire_charge);
    expect_g("LB aims", act(lb, 0).aim_held && !act(0, 0).aim_held);
    expect_g("D-pad up", act(bit(Control::DpadUp), 0).toggle_borders && !act(bit(Control::DpadUp), 0).live_time);
    expect_g("LB+D-pad up", act(lb | bit(Control::DpadUp), lb).live_time);
    expect_g("LB+D-pad right", act(lb | bit(Control::DpadRight), lb).time_scale_change == 1);
    int32_t steps = 0;
    for (int32_t i = 0; i < 10; ++i)
        steps += act(bit(Control::DpadRight), bit(Control::DpadRight)).time_steps;
    expect_g("time repeats while held", steps > 5 && steps < 20);
}

/// @brief A pretend controller, through SDL's own mapping.
void test_virtual_gamepad()
{
    if (!SDL_Init(SDL_INIT_GAMEPAD)) {
        std::cout << "SKIP virtual gamepad: " << SDL_GetError() << '\n';
        return;
    }
    {
        SDL_VirtualJoystickDesc desc{};
        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
        desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
        expect_g("virtual gamepad", id != 0);
        input::Gamepad gamepad;
        const auto step = [&gamepad]() {
            SDL_UpdateJoysticks();
            std::vector<SDL_Event> events;
            events.reserve(16);
            for (SDL_Event e{}; SDL_PollEvent(&e);)
                if (e.type != SDL_EVENT_GAMEPAD_ADDED || SDL_IsJoystickVirtual(e.gdevice.which))
                    events.emplace_back(e);
            return gamepad.update(events, 0.016f);
        };
        static_cast<void>(step());
        expect_g("opened", gamepad.view().connected);
        SDL_Joystick* joystick = SDL_OpenJoystick(id);
        SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, -32768);
        SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
        SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_RIGHTY, -32768); // up
        SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, true);
        const input::FrameInput in = step();
        expect_g("RT zooms in", in.zoom > 0.9f);
        expect_g("stick up is +y", in.stick.y > 0.9f);
        expect_g("RB nukes", in.fire_nuke);
        expect_g("only once", !step().fire_nuke);
        SDL_CloseJoystick(joystick);
        SDL_DetachVirtualJoystick(id);
        static_cast<void>(step());
        expect_g("unplugged", !gamepad.view().connected);
    }
    SDL_Quit();
}

/// @brief Decodes a BC7 mode 6 block's first texel and checks colors survive.
void test_bc7()
{
    std::array<uint8_t, 64> texels{};
    for (size_t i = 0; i < 16; ++i) {
        texels[i * 4] = 200;
        texels[i * 4 + 1] = 100;
        texels[i * 4 + 2] = 50;
        texels[i * 4 + 3] = 255;
    }
    std::array<uint8_t, 16> block{};
    render::encode_bc7_block(texels.data(), block.data());
    expect_g("mode 6", (block[0] & 0x7F) == 0x40);
    uint64_t low = 0;
    std::memcpy(&low, block.data(), sizeof(low));
    const auto channel = [low](const uint32_t c) { return static_cast<double>(((low >> (7 + 14 * c)) & 127) * 2); };
    expect_near_g("red", channel(0), 200.0, 2.0);
    expect_near_g("green", channel(1), 100.0, 2.0);
    expect_near_g("blue", channel(2), 50.0, 2.0);
}

void test_render_scale()
{
    app::RenderScale scale{};
    for (int32_t i = 0; i < 200; ++i)
        app::update_render_scale(scale, 0.05);
    expect_g("slow graphics lower the resolution", scale.level == app::kRenderScales.size() - 1);
    for (int32_t i = 0; i < 200000 && scale.level > 0; ++i)
        app::update_render_scale(scale, 0.008);
    expect_g("fast graphics restore it", scale.level == 0);
    for (int32_t i = 0; i < 1000; ++i)
        app::update_render_scale(scale, 1.0 / 60.0);
    expect_g("60 fps is left alone", scale.level == 0);
}

int main()
{
    test_geo();
    test_gamepad();
    test_virtual_gamepad();
    test_bc7();
    test_render_scale();
    test_astro();
    test_dms();
    test_camera();
    test_terrain();
    test_craters();
    test_horse();
    test_fish();
    test_borders();
    test_ephemeris();
    if (g_failures == 0)
        std::cout << "all tests passed\n";
    return g_failures == 0 ? 0 : 1;
}

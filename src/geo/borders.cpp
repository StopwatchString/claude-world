#include "geo/borders.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

namespace geo {

namespace {

constexpr double kUnitsPerDegree = 4294967296.0 / 360.0;

/// @brief Reach and grid size of each level of detail.
struct LevelSpec {
    double margin_deg;
    double cell_deg;
};
constexpr std::array<LevelSpec, 5> kLevels = {{{0.01, 0.25}, {0.04, 0.5}, {0.16, 1.0}, {0.64, 1.0}, {2.56, 2.0}}};
/// Simplification tolerance = previous level's margin / this. Margins span
/// the ~18 pixels a border's tint reaches (at 2x), so this is ~0.4 pixels.
constexpr double kToleranceDivisor = 45.0;
/// Closed outlines (islands) smaller than this many tolerances are dropped, except a country's main outline.
constexpr double kMinLoopTolerances = 8.0;

/// @brief A vertex in angle units.
struct Vertex {
    int32_t lon;
    int32_t lat;
    bool operator==(const Vertex& other) const = default;
};

/// @brief Vertex and edge hashing.
struct Hash {
    size_t operator()(const Vertex& v) const
    {
        const uint64_t key = (uint64_t{static_cast<uint32_t>(v.lon)} << 32) | static_cast<uint32_t>(v.lat);
        return static_cast<size_t>((key ^ (key >> 29)) * 0x9E3779B97F4A7C15ull);
    }
    size_t operator()(const std::pair<uint32_t, uint32_t>& e) const
    {
        const uint64_t key = (uint64_t{e.first} << 32) | e.second;
        return static_cast<size_t>((key ^ (key >> 29)) * 0x9E3779B97F4A7C15ull);
    }
};

/// @brief An undirected edge between two vertices with the countries beside it.
struct Edge {
    uint32_t from;
    uint32_t to;
    uint32_t right; ///< country index + 1, 0 = none
    uint32_t left;
    bool used;
};

/// @brief A run of edges with the same two countries, between junctions.
struct Chain {
    std::vector<Vertex> points;
    uint32_t right;
    uint32_t left;
    bool keep; ///< survives at every level (a country's main outline)
};

/// @brief a - b with wrap-around.
int32_t wrapped_difference(const int32_t a, const int32_t b)
{
    return static_cast<int32_t>(static_cast<uint32_t>(a) - static_cast<uint32_t>(b));
}

/// @brief Edges on the map's frame (antimeridian, south pole) are cuts in
///        the data, not borders.
bool on_map_frame(const LatLon& a, const LatLon& b)
{
    constexpr double kEps = 1e-6;
    const bool meridian = std::fabs(a.lon_deg) > 180.0 - kEps && std::fabs(b.lon_deg) > 180.0 - kEps;
    const bool pole = a.lat_deg < -90.0 + kEps && b.lat_deg < -90.0 + kEps;
    return meridian || pole;
}

/// @brief Merges the countries' rings into unique edges.
/// @param vertices Receives the unique vertices the edges index.
std::vector<Edge> collect_edges(const std::span<const CountryShape> countries, std::vector<Vertex>& vertices)
{
    size_t count = 0;
    for (const CountryShape& country : countries)
        for (const std::vector<LatLon>& ring : country.rings)
            count += ring.size();
    std::unordered_map<Vertex, uint32_t, Hash> ids;
    std::unordered_map<std::pair<uint32_t, uint32_t>, uint32_t, Hash> by_ends;
    std::vector<Edge> edges;
    ids.reserve(count);
    by_ends.reserve(count);
    edges.reserve(count);
    vertices.reserve(count);
    for (uint32_t c = 0; c < countries.size(); ++c) {
        for (const std::vector<LatLon>& ring : countries[c].rings) {
            for (size_t i = 0; i + 1 < ring.size(); ++i) {
                if (on_map_frame(ring[i], ring[i + 1]))
                    continue;
                std::array<uint32_t, 2> ends{};
                for (size_t k = 0; k < 2; ++k) {
                    const Vertex v{to_angle_units(ring[i + k].lon_deg), to_angle_units(ring[i + k].lat_deg)};
                    const uint32_t next = static_cast<uint32_t>(vertices.size());
                    ends[k] = ids.try_emplace(v, next).first->second;
                    if (ends[k] == next)
                        vertices.emplace_back(v);
                }
                if (ends[0] == ends[1])
                    continue;
                const std::pair<uint32_t, uint32_t> key = std::minmax(ends[0], ends[1]);
                const uint32_t next = static_cast<uint32_t>(edges.size());
                const uint32_t index = by_ends.try_emplace(key, next).first->second;
                if (index == next)
                    edges.emplace_back(Edge{ends[0], ends[1], c + 1, 0, false});
                else if (edges[index].from == ends[1])
                    edges[index].left = c + 1; // the neighbour runs the other way
            }
        }
    }
    std::erase_if(edges, [](const Edge& e) { return e.left == e.right; });
    return edges;
}

/// @brief Joins edges into chains that end where three or more lines meet or
///        the pair of countries changes.
std::vector<Chain> build_chains(std::vector<Edge>& edges, const std::vector<Vertex>& vertices)
{
    // Edges around each vertex, as offsets into one array.
    std::vector<uint32_t> starts(vertices.size() + 1, 0);
    for (const Edge& e : edges) {
        ++starts[e.from + 1];
        ++starts[e.to + 1];
    }
    for (size_t i = 1; i < starts.size(); ++i)
        starts[i] += starts[i - 1];
    std::vector<uint32_t> around(edges.size() * 2);
    std::vector<uint32_t> fill(starts.begin(), starts.end() - 1);
    for (uint32_t i = 0; i < edges.size(); ++i) {
        around[fill[edges[i].from]++] = i;
        around[fill[edges[i].to]++] = i;
    }
    // Countries on the (right, left) when leaving `vertex` along `e`.
    const auto sides_from = [](const Edge& e, const uint32_t vertex) {
        return e.from == vertex ? std::pair(e.right, e.left) : std::pair(e.left, e.right);
    };
    const auto is_junction = [&](const uint32_t v) {
        if (starts[v + 1] - starts[v] != 2)
            return true;
        const std::pair<uint32_t, uint32_t> a = sides_from(edges[around[starts[v]]], v);
        const std::pair<uint32_t, uint32_t> b = sides_from(edges[around[starts[v] + 1]], v);
        return a.first != b.second || a.second != b.first;
    };

    std::vector<Chain> chains;
    chains.reserve(8192);
    const auto walk = [&](const uint32_t first_edge, const uint32_t start) {
        const std::pair<uint32_t, uint32_t> sides = sides_from(edges[first_edge], start);
        Chain chain{.points = {}, .right = sides.first, .left = sides.second, .keep = false};
        chain.points.reserve(4);
        chain.points.emplace_back(vertices[start]);
        uint32_t edge = first_edge;
        uint32_t at = start;
        while (!edges[edge].used) {
            edges[edge].used = true;
            at = edges[edge].from == at ? edges[edge].to : edges[edge].from;
            chain.points.emplace_back(vertices[at]);
            if (is_junction(at))
                break;
            edge = around[starts[at]] == edge ? around[starts[at] + 1] : around[starts[at]];
        }
        chains.emplace_back(std::move(chain));
    };
    for (uint32_t v = 0; v < vertices.size(); ++v)
        if (is_junction(v))
            for (uint32_t i = starts[v]; i < starts[v + 1]; ++i)
                if (!edges[around[i]].used)
                    walk(around[i], v);
    for (uint32_t i = 0; i < edges.size(); ++i) // what is left are closed loops
        if (!edges[i].used)
            walk(i, edges[i].from);
    return chains;
}

/// @brief Offset from `origin` to `v` in degrees, longitude shrunk to its
///        length at `cos_lat`.
std::pair<double, double> flat_offset(const Vertex& v, const Vertex& origin, const double cos_lat)
{
    return {wrapped_difference(v.lon, origin.lon) / kUnitsPerDegree * cos_lat,
            wrapped_difference(v.lat, origin.lat) / kUnitsPerDegree};
}

/// @brief Distance (degrees) from `p` to the segment a-b.
double segment_distance(const Vertex& p, const Vertex& a, const Vertex& b)
{
    const double cos_lat = std::cos(to_radians(p.lat / kUnitsPerDegree));
    const std::pair<double, double> ab = flat_offset(b, a, cos_lat);
    const std::pair<double, double> ap = flat_offset(p, a, cos_lat);
    const double length2 = ab.first * ab.first + ab.second * ab.second;
    const double t =
        length2 > 0.0 ? std::clamp((ab.first * ap.first + ab.second * ap.second) / length2, 0.0, 1.0) : 0.0;
    return std::hypot(ap.first - ab.first * t, ap.second - ab.second * t);
}

/// @brief Index in (first, last) farthest from the segment first-last, and
///        its distance (degrees).
std::pair<size_t, double> farthest(const std::vector<Vertex>& points, const size_t first, const size_t last)
{
    std::pair<size_t, double> best{first, 0.0};
    for (size_t i = first + 1; i < last; ++i)
        if (const double d = segment_distance(points[i], points[first], points[last]); d > best.second)
            best = {i, d};
    return best;
}

/// @brief Douglas-Peucker simplification. End points stay; closed loops keep
///        at least a triangle, or become empty when too small to see.
std::vector<Vertex> simplify(const Chain& chain, const double tolerance)
{
    const std::vector<Vertex>& points = chain.points;
    if (tolerance <= 0.0 || points.size() < 3)
        return points;
    std::vector<bool> kept(points.size(), false);
    kept.front() = kept.back() = true;
    std::vector<std::pair<size_t, size_t>> todo;
    todo.reserve(64);
    if (points.front() == points.back()) {
        const std::pair<size_t, double> far = farthest(points, 0, points.size() - 1);
        if (far.second < kMinLoopTolerances * tolerance && !chain.keep)
            return {};
        // Split at the farthest point, plus the one farthest off that axis.
        const std::pair<size_t, double> a = farthest(points, 0, far.first);
        const std::pair<size_t, double> b = farthest(points, far.first, points.size() - 1);
        const size_t third = a.second > b.second ? a.first : b.first;
        kept[far.first] = kept[third] = true;
        std::array<size_t, 4> stops = {0, std::min(far.first, third), std::max(far.first, third), points.size() - 1};
        for (size_t i = 0; i + 1 < stops.size(); ++i)
            todo.emplace_back(stops[i], stops[i + 1]);
    } else {
        todo.emplace_back(0, points.size() - 1);
    }
    while (!todo.empty()) {
        const std::pair<size_t, size_t> range = todo.back();
        todo.pop_back();
        if (range.second <= range.first + 1)
            continue;
        const std::pair<size_t, double> far = farthest(points, range.first, range.second);
        if (far.second <= tolerance)
            continue;
        kept[far.first] = true;
        todo.emplace_back(range.first, far.first);
        todo.emplace_back(far.first, range.second);
    }
    std::vector<Vertex> out;
    out.reserve(static_cast<size_t>(std::count(kept.begin(), kept.end(), true)));
    for (size_t i = 0; i < points.size(); ++i)
        if (kept[i])
            out.emplace_back(points[i]);
    return out;
}

/// @brief Marks each country's longest closed outline, so that small island
///        nations stay on the map at every level.
void keep_main_outlines(std::vector<Chain>& chains, const size_t country_count)
{
    std::vector<size_t> best(country_count + 1, chains.size());
    std::vector<bool> has_open(country_count + 1, false);
    for (size_t i = 0; i < chains.size(); ++i) {
        const Chain& chain = chains[i];
        for (const uint32_t c : {chain.right, chain.left}) {
            if (chain.points.front() != chain.points.back())
                has_open[c] = true;
            else if (best[c] == chains.size() || chain.points.size() > chains[best[c]].points.size())
                best[c] = i;
        }
    }
    for (size_t c = 1; c <= country_count; ++c)
        if (!has_open[c] && best[c] != chains.size())
            chains[best[c]].keep = true;
}

/// @brief Calls `visit(cell)` for every cell of the grid within the level's
///        margin of the segment.
template <typename Visit>
void for_each_cell(const LevelSpec& spec, const uint32_t columns, const uint32_t rows, const BorderSegment& s,
                   const Visit& visit)
{
    const double lon0 = s.lon0 / kUnitsPerDegree;
    const double lon1 = lon0 + wrapped_difference(s.lon1, s.lon0) / kUnitsPerDegree;
    const double lat0 = s.lat0 / kUnitsPerDegree;
    const double lat1 = s.lat1 / kUnitsPerDegree;
    const double half_cell = spec.cell_deg * 0.5;
    const int64_t row0 = static_cast<int64_t>(std::floor((std::min(lat0, lat1) - spec.margin_deg + 90.0) / spec.cell_deg));
    const int64_t row1 = static_cast<int64_t>(std::floor((std::max(lat0, lat1) + spec.margin_deg + 90.0) / spec.cell_deg));
    for (int64_t row = std::max<int64_t>(row0, 0); row <= std::min<int64_t>(row1, rows - 1); ++row) {
        const double cy = (static_cast<double>(row) + 0.5) * spec.cell_deg - 90.0;
        const double cos_lat = std::cos(to_radians(std::min(std::fabs(cy) + half_cell, 89.5)));
        const double reach_x = half_cell + std::min(spec.margin_deg / cos_lat, 180.0 - half_cell);
        const double reach_y = half_cell + spec.margin_deg;
        const int64_t col0 = static_cast<int64_t>(std::floor((std::min(lon0, lon1) - reach_x + half_cell + 180.0) / spec.cell_deg));
        const int64_t col1 = static_cast<int64_t>(std::floor((std::max(lon0, lon1) + reach_x - half_cell + 180.0) / spec.cell_deg));
        const int64_t span = std::min<int64_t>(col1 - col0, columns - 1);
        for (int64_t col = col0; col <= col0 + span; ++col) {
            // Separating axis: the segment's normal against the grown cell.
            const double cx = (static_cast<double>(col) + 0.5) * spec.cell_deg - 180.0;
            const double dx = lon1 - lon0;
            const double dy = lat1 - lat0;
            if (std::fabs(dx * (cy - lat0) - dy * (cx - lon0)) > std::fabs(dx) * reach_y + std::fabs(dy) * reach_x)
                continue;
            const int64_t wrapped = ((col % columns) + columns) % columns;
            visit(static_cast<uint32_t>(row * columns + wrapped));
        }
    }
}

} // namespace

int32_t to_angle_units(const double degrees)
{
    return static_cast<int32_t>(static_cast<uint32_t>(static_cast<uint64_t>(std::llround(degrees * kUnitsPerDegree))));
}

std::vector<LatLon> simplify_ring(const std::span<const LatLon> ring, const double tolerance_deg)
{
    Chain chain{.points = {}, .right = 0, .left = 0, .keep = true};
    chain.points.reserve(ring.size());
    for (const LatLon& p : ring)
        chain.points.emplace_back(Vertex{to_angle_units(p.lon_deg), to_angle_units(p.lat_deg)});
    const std::vector<Vertex> kept = simplify(chain, tolerance_deg);
    std::vector<LatLon> out;
    out.reserve(kept.size());
    for (const Vertex& v : kept)
        out.emplace_back(LatLon{.lat_deg = v.lat / kUnitsPerDegree, .lon_deg = v.lon / kUnitsPerDegree});
    return out;
}

BorderMap build_border_map(const std::span<const CountryShape> countries)
{
    BorderMap map;
    std::vector<Vertex> vertices;
    std::vector<Edge> edges = collect_edges(countries, vertices);
    std::vector<Chain> chains = build_chains(edges, vertices);
    keep_main_outlines(chains, countries.size());

    map.neighbours.reserve(1024);
    for (const Chain& chain : chains)
        if (chain.left != 0 && chain.right != 0)
            map.neighbours.emplace_back(std::minmax(chain.left - 1, chain.right - 1));
    std::sort(map.neighbours.begin(), map.neighbours.end());
    map.neighbours.erase(std::unique(map.neighbours.begin(), map.neighbours.end()), map.neighbours.end());

    map.levels.reserve(kLevels.size());
    map.cell_starts.reserve(2'000'000);
    map.segments.reserve(4 * edges.size());
    map.cell_segments.reserve(16 * edges.size());
    map.cell_starts.emplace_back(0);
    double tolerance = 0.0; // the finest level is the data itself
    for (const LevelSpec& spec : kLevels) {
        const uint32_t columns = static_cast<uint32_t>(std::lround(360.0 / spec.cell_deg));
        const uint32_t rows = static_cast<uint32_t>(std::lround(180.0 / spec.cell_deg));
        const uint32_t first_cell = static_cast<uint32_t>(map.cell_starts.size() - 1);
        const size_t first_segment = map.segments.size();
        for (const Chain& chain : chains) {
            const std::vector<Vertex> points = simplify(chain, tolerance);
            for (size_t i = 0; i + 1 < points.size(); ++i)
                map.segments.emplace_back(BorderSegment{points[i].lon, points[i].lat, points[i + 1].lon,
                                                        points[i + 1].lat, chain.right | (chain.left << 16)});
        }
        // Counting sort into cells.
        const std::span<const BorderSegment> pieces = std::span(map.segments).subspan(first_segment);
        std::vector<uint32_t> next(static_cast<size_t>(columns) * rows, 0);
        for (const BorderSegment& s : pieces)
            for_each_cell(spec, columns, rows, s, [&](const uint32_t cell) { ++next[cell]; });
        uint32_t total = static_cast<uint32_t>(map.cell_segments.size());
        for (uint32_t& n : next) {
            const uint32_t count = n;
            n = total;
            total += count;
            map.cell_starts.emplace_back(total);
        }
        map.cell_segments.resize(total);
        for (size_t i = 0; i < pieces.size(); ++i)
            for_each_cell(spec, columns, rows, pieces[i], [&](const uint32_t cell) {
                map.cell_segments[next[cell]++] = static_cast<uint32_t>(first_segment + i);
            });
        map.levels.emplace_back(BorderLevel{static_cast<float>(spec.margin_deg), static_cast<float>(spec.cell_deg),
                                            columns, rows, first_cell});
        tolerance = spec.margin_deg / kToleranceDivisor;
    }
    return map;
}

} // namespace geo

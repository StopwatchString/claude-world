#include "geo/country_shapes.h"

#include <cstdint>
#include <cstring>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string_view>

namespace geo {

namespace {

constexpr size_t kShpHeaderBytes = 100;
constexpr uint32_t kShpPolygon = 5;
constexpr size_t kPolygonHeaderBytes = 44; ///< type, bounding box, part and point counts
constexpr size_t kDbfFieldBytes = 32;

/// @brief A column of the attribute table.
struct DbfField {
    std::string name;
    size_t offset; ///< within a record
    size_t length;
};

/// @brief The attribute table: raw bytes plus where things are.
struct DbfTable {
    std::string bytes;
    size_t header_length;
    size_t record_length;
    size_t record_count;
    std::vector<DbfField> fields;
};

std::optional<std::string> read_file(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return std::nullopt;
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

/// @brief Reads a little-endian value; the caller checks the bounds.
template <typename T>
T read_le(const std::string& bytes, const size_t offset)
{
    T value{};
    std::memcpy(&value, bytes.data() + offset, sizeof(T)); // every Mac is little-endian
    return value;
}

std::optional<DbfTable> parse_dbf(std::string&& bytes)
{
    if (bytes.size() < kDbfFieldBytes)
        return std::nullopt;
    DbfTable table{.bytes = std::move(bytes), .header_length = 0, .record_length = 0, .record_count = 0, .fields = {}};
    table.record_count = read_le<uint32_t>(table.bytes, 4);
    table.header_length = read_le<uint16_t>(table.bytes, 8);
    table.record_length = read_le<uint16_t>(table.bytes, 10);
    if (table.header_length + table.record_count * table.record_length > table.bytes.size())
        return std::nullopt;
    table.fields.reserve(table.header_length / kDbfFieldBytes);
    size_t offset = 1; // each record starts with a deletion flag
    for (size_t at = kDbfFieldBytes; at + kDbfFieldBytes <= table.header_length && table.bytes[at] != '\r';
         at += kDbfFieldBytes) {
        const std::string_view raw = std::string_view(table.bytes).substr(at, 11);
        const size_t length = static_cast<uint8_t>(table.bytes[at + 16]);
        table.fields.emplace_back(DbfField{std::string(raw.substr(0, raw.find('\0'))), offset, length});
        offset += length;
    }
    if (offset > table.record_length)
        return std::nullopt;
    return table;
}

/// @brief One cell of the table without its padding (empty if there is no
///        such column).
std::string cell(const DbfTable& table, const size_t record, const std::string_view column)
{
    for (const DbfField& field : table.fields) {
        if (field.name != column)
            continue;
        std::string text = table.bytes.substr(
            table.header_length + record * table.record_length + field.offset, field.length);
        const std::string_view padding(" \0", 2);
        text.erase(text.find_last_not_of(padding) + 1);
        text.erase(0, text.find_first_not_of(padding));
        return text;
    }
    return {};
}

/// @brief Natural Earth's short name unless that is abbreviated ("S. Sudan").
std::string pick_name(const DbfTable& table, const size_t record)
{
    const std::string name = cell(table, record, "NAME");
    const std::string full = cell(table, record, "NAME_LONG");
    return name.find('.') != std::string::npos && !full.empty() ? full : name;
}

/// @brief Reads the rings of the polygon record body at [begin, begin + size).
std::optional<std::vector<std::vector<LatLon>>> parse_polygon(const std::string& shp, const size_t begin,
                                                              const size_t size)
{
    if (size < kPolygonHeaderBytes || read_le<uint32_t>(shp, begin) != kShpPolygon)
        return std::nullopt;
    const size_t parts = read_le<uint32_t>(shp, begin + 36);
    const size_t points = read_le<uint32_t>(shp, begin + 40);
    const size_t points_at = begin + kPolygonHeaderBytes + parts * 4;
    if (kPolygonHeaderBytes + parts * 4 + points * 16 > size)
        return std::nullopt;
    std::vector<std::vector<LatLon>> rings;
    rings.reserve(parts);
    for (size_t p = 0; p < parts; ++p) {
        const size_t first = read_le<uint32_t>(shp, begin + kPolygonHeaderBytes + p * 4);
        const size_t last = p + 1 < parts ? read_le<uint32_t>(shp, begin + kPolygonHeaderBytes + (p + 1) * 4) : points;
        if (first > last || last > points)
            return std::nullopt;
        std::vector<LatLon> ring;
        ring.reserve(last - first);
        for (size_t i = first; i < last; ++i)
            ring.emplace_back(LatLon{.lat_deg = read_le<double>(shp, points_at + i * 16 + 8),
                                     .lon_deg = read_le<double>(shp, points_at + i * 16)});
        rings.emplace_back(std::move(ring));
    }
    return rings;
}

} // namespace

std::optional<std::vector<CountryShape>> load_country_shapes(const std::string& base_path)
{
    const std::optional<std::string> shp = read_file(base_path + ".shp");
    std::optional<std::string> dbf = read_file(base_path + ".dbf");
    if (!shp || !dbf) {
        std::cerr << std::format("countries: cannot read {}.shp/.dbf (run scripts/fetch-assets.sh)\n", base_path);
        return std::nullopt;
    }
    const std::optional<DbfTable> table = parse_dbf(std::move(*dbf));
    if (!table) {
        std::cerr << std::format("countries: malformed {}.dbf\n", base_path);
        return std::nullopt;
    }
    std::vector<CountryShape> countries;
    countries.reserve(table->record_count);
    size_t at = kShpHeaderBytes;
    for (size_t record = 0; record < table->record_count; ++record) {
        // Record header: number and length in 16-bit words, both big-endian.
        const bool have_header = at + 8 <= shp->size();
        const size_t length = have_header ? size_t{__builtin_bswap32(read_le<uint32_t>(*shp, at + 4))} * 2 : 0;
        std::optional<std::vector<std::vector<LatLon>>> rings;
        if (have_header && at + 8 + length <= shp->size())
            rings = parse_polygon(*shp, at + 8, length);
        if (!rings) {
            std::cerr << std::format("countries: malformed {}.shp (record {})\n", base_path, record);
            return std::nullopt;
        }
        at += 8 + length;
        const std::string type = cell(*table, record, "TYPE");
        countries.emplace_back(CountryShape{
            .name = pick_name(*table, record),
            .sovereign = type == "Sovereign country" || type == "Sovereignty",
            .rings = std::move(*rings),
        });
    }
    return countries;
}

} // namespace geo

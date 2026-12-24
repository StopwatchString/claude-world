// Packs the files in assets/ into one compressed data file, which bundled
// executables carry inside themselves (see src/assets/pack_format.h).
//
//   pack_assets <assets dir> <output> [--no-hires]

#include "assets/pack_format.h"
#include "util/parallel.h"

#include <zstd.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr int32_t kLevel = 19;

struct Item {
    assets::PackEntry entry;
    std::vector<uint8_t> bytes;
};

std::optional<std::vector<uint8_t>> read_file(const std::string& path)
{
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in)
        return std::nullopt;
    std::vector<uint8_t> bytes(static_cast<size_t>(in.tellg()));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!in)
        return std::nullopt;
    return bytes;
}

std::vector<uint8_t> compress(const std::vector<uint8_t>& bytes)
{
    std::vector<uint8_t> out(ZSTD_compressBound(bytes.size()));
    out.resize(ZSTD_compress(out.data(), out.size(), bytes.data(), bytes.size(), kLevel));
    return out;
}

Item make_item(const std::string_view name, const assets::Codec codec, const size_t size, std::vector<uint8_t>&& bytes)
{
    Item item{.entry = {}, .bytes = std::move(bytes)};
    name.copy(item.entry.name, sizeof(item.entry.name) - 1);
    item.entry.stored_size = item.bytes.size();
    item.entry.size = size;
    item.entry.codec = codec;
    return item;
}

/// @brief Codes one band of rows; the inverse of decode_band() in assets.cpp.
std::vector<uint8_t> encode_band(const std::vector<int16_t>& rows)
{
    const size_t count = rows.size();
    std::vector<uint8_t> planes(count * 2);
    for (size_t i = 0; i < count; ++i) {
        const bool west = i % assets::kEtopoWidth != 0;
        const bool north = i >= assets::kEtopoWidth;
        const int32_t a = west ? rows[i - 1] : north ? rows[i - assets::kEtopoWidth] : 0;
        const int32_t b = north ? rows[i - assets::kEtopoWidth] : a;
        const int32_t c = west && north ? rows[i - assets::kEtopoWidth - 1] : b;
        const int32_t residual = rows[i] - assets::predict_height(a, b, c);
        const uint32_t z = (static_cast<uint32_t>(residual) << 1) ^ static_cast<uint32_t>(residual >> 31);
        planes[i] = static_cast<uint8_t>(z);
        planes[count + i] = static_cast<uint8_t>(z >> 8);
    }
    return compress(planes);
}

std::optional<Item> pack_heights(const std::string& path)
{
    constexpr size_t kFileWidth = assets::kEtopoWidth + 1; // repeats the -180 column at +180
    const std::optional<std::vector<uint8_t>> file = read_file(path);
    if (!file || file->size() != kFileWidth * assets::kEtopoHeight * sizeof(int16_t))
        return std::nullopt;
    constexpr uint32_t kBands = (assets::kEtopoHeight + assets::kHeightBandRows - 1) / assets::kHeightBandRows;
    std::vector<std::vector<uint8_t>> bands(kBands);
    util::parallel_for(kBands, [&](const uint32_t band) {
        const size_t first = static_cast<size_t>(band) * assets::kHeightBandRows;
        const size_t count = std::min<size_t>(assets::kHeightBandRows, assets::kEtopoHeight - first);
        std::vector<int16_t> rows(count * assets::kEtopoWidth);
        for (size_t j = 0; j < count; ++j)
            std::memcpy(rows.data() + j * assets::kEtopoWidth,
                        file->data() + (first + j) * kFileWidth * sizeof(int16_t),
                        assets::kEtopoWidth * sizeof(int16_t));
        for (int16_t& h : rows)
            h = std::max<int16_t>(h, 0);
        bands[band] = encode_band(rows);
    });
    std::vector<uint8_t> out(kBands * sizeof(uint32_t));
    for (uint32_t i = 0; i < kBands; ++i) {
        const uint32_t size = static_cast<uint32_t>(bands[i].size());
        std::memcpy(out.data() + i * sizeof(size), &size, sizeof(size));
        out.insert(out.end(), bands[i].begin(), bands[i].end());
    }
    return make_item("etopo1.heights", assets::Codec::Heights,
                     static_cast<size_t>(assets::kEtopoWidth) * assets::kEtopoHeight * sizeof(int16_t), std::move(out));
}

} // namespace

int main(const int argc, const char* const argv[])
{
    if (argc < 3) {
        std::cerr << "usage: pack_assets <assets dir> <output> [--no-hires]\n";
        return 2;
    }
    const std::string dir = std::string(argv[1]) + "/";
    const bool hires = !(argc > 3 && std::string_view(argv[3]) == "--no-hires");

    std::vector<std::string> raw = {"earth_night.jpg"};
    for (int32_t month = 1; month <= 12; ++month) {
        raw.emplace_back(std::format("earth_day_{:02d}.jpg", month));
        if (hires)
            raw.emplace_back(std::format("earth_day_{:02d}_hires.jpg", month));
    }
    std::vector<Item> items;
    items.reserve(raw.size() + 4);
    for (const std::string& name : raw) {
        std::optional<std::vector<uint8_t>> bytes = read_file(dir + name);
        if (!bytes) {
            std::cerr << std::format("pack_assets: cannot read {}{} (run scripts/fetch-assets.sh{})\n", dir, name,
                                     hires ? " --hires" : "");
            return 1;
        }
        const size_t size = bytes->size();
        items.emplace_back(make_item(name, assets::Codec::Raw, size, std::move(*bytes)));
    }
    for (const char* name : {"de440s.bsp", "ne_10m_admin_0_countries.shp", "ne_10m_admin_0_countries.dbf"}) {
        const std::optional<std::vector<uint8_t>> bytes = read_file(dir + name);
        if (!bytes) {
            std::cerr << std::format("pack_assets: cannot read {}{} (run scripts/fetch-assets.sh)\n", dir, name);
            return 1;
        }
        items.emplace_back(make_item(name, assets::Codec::Zstd, bytes->size(), compress(*bytes)));
    }
    std::optional<Item> heights = pack_heights(dir + "etopo1_ice_g_i2.bin");
    if (!heights) {
        std::cerr << std::format("pack_assets: {}etopo1_ice_g_i2.bin is missing or damaged\n", dir);
        return 1;
    }
    items.emplace_back(std::move(*heights));

    assets::PackHeader header{.magic = {}, .count = static_cast<uint32_t>(items.size()), .reserved = 0};
    std::memcpy(header.magic, assets::kPackMagic, sizeof(header.magic));
    uint64_t at = sizeof(header) + items.size() * sizeof(assets::PackEntry);
    for (Item& item : items) {
        at = (at + 63) / 64 * 64;
        item.entry.offset = at;
        at += item.bytes.size();
    }
    std::ofstream out(argv[2], std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(&header), sizeof(header));
    for (const Item& item : items)
        out.write(reinterpret_cast<const char*>(&item.entry), sizeof(item.entry));
    for (const Item& item : items) {
        const std::string padding(static_cast<size_t>(item.entry.offset) - static_cast<size_t>(out.tellp()), '\0');
        out << padding;
        out.write(reinterpret_cast<const char*>(item.bytes.data()), static_cast<std::streamsize>(item.bytes.size()));
        std::cout << std::format("{:32} {:6.1f} MB -> {:6.1f} MB\n", item.entry.name,
                                 static_cast<double>(item.entry.size) / 1e6,
                                 static_cast<double>(item.entry.stored_size) / 1e6);
    }
    out.close();
    if (!out) {
        std::cerr << std::format("pack_assets: cannot write {}\n", argv[2]);
        return 1;
    }
    std::cout << std::format("{}: {:.0f} MB\n", argv[2], static_cast<double>(at) / 1e6);
    return 0;
}

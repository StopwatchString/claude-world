#include "assets/assets.h"

#include "assets/pack_format.h"
#include "util/parallel.h"

#include <zstd.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <utility>

// Defined by embed.S.in. The pack is empty in development builds.
extern "C" {
extern const uint8_t cw_pack_begin[];
extern const uint8_t cw_pack_end[];
extern const uint8_t cw_font_mono_begin[];
extern const uint8_t cw_font_mono_end[];
extern const uint8_t cw_font_mono_bold_begin[];
extern const uint8_t cw_font_mono_bold_end[];
extern const uint8_t cw_font_label_begin[];
extern const uint8_t cw_font_label_end[];
extern const uint8_t cw_notices_begin[];
extern const uint8_t cw_notices_end[];
}

namespace assets {

namespace {

constexpr std::string_view kHeightsEntry = "etopo1.heights";
constexpr std::string_view kHeightsFile = "etopo1_ice_g_i2.bin";

/// @brief Closes a FILE* on scope exit.
struct FileCloser {
    void operator()(std::FILE* f) const { std::fclose(f); }
};

/// @brief The data linked into this executable. Touches the cw_pack symbols.
std::span<const uint8_t> pack_g()
{
    return {cw_pack_begin, static_cast<size_t>(cw_pack_end - cw_pack_begin)};
}

std::optional<PackEntry> find_entry(const std::string_view name)
{
    const std::span<const uint8_t> pack = pack_g();
    PackHeader header{};
    if (pack.size() < sizeof(header))
        return std::nullopt;
    std::memcpy(&header, pack.data(), sizeof(header));
    if (std::memcmp(header.magic, kPackMagic, sizeof(kPackMagic)) != 0 ||
        pack.size() < sizeof(header) + size_t{header.count} * sizeof(PackEntry))
        return std::nullopt;
    for (uint32_t i = 0; i < header.count; ++i) {
        PackEntry entry{};
        std::memcpy(&entry, pack.data() + sizeof(header) + i * sizeof(entry), sizeof(entry));
        entry.name[sizeof(entry.name) - 1] = '\0';
        if (name == entry.name && entry.offset <= pack.size() && entry.stored_size <= pack.size() - entry.offset)
            return entry;
    }
    return std::nullopt;
}

std::string file_path(const std::string_view name)
{
    return "assets/" + std::string(name);
}

/// @brief Rebuilds one band of rows from its compressed residuals.
bool decode_band(const std::span<const uint8_t> packed, const std::span<int16_t> rows)
{
    const size_t count = rows.size();
    std::vector<uint8_t> planes(count * 2);
    const size_t got = ZSTD_decompress(planes.data(), planes.size(), packed.data(), packed.size());
    if (ZSTD_isError(got) != 0 || got != planes.size())
        return false;
    for (size_t i = 0; i < count; ++i) {
        const uint32_t z = planes[i] | (static_cast<uint32_t>(planes[count + i]) << 8);
        const int32_t residual = static_cast<int32_t>(z >> 1) ^ -static_cast<int32_t>(z & 1);
        const bool west = i % kEtopoWidth != 0;
        const bool north = i >= kEtopoWidth;
        const int32_t a = west ? rows[i - 1] : north ? rows[i - kEtopoWidth] : 0;
        const int32_t b = north ? rows[i - kEtopoWidth] : a;
        const int32_t c = west && north ? rows[i - kEtopoWidth - 1] : b;
        rows[i] = static_cast<int16_t>(predict_height(a, b, c) + residual);
    }
    return true;
}

std::optional<std::vector<int16_t>> decode_heights(const PackEntry& entry)
{
    constexpr uint32_t kBands = (kEtopoHeight + kHeightBandRows - 1) / kHeightBandRows;
    const std::span<const uint8_t> stored =
        pack_g().subspan(static_cast<size_t>(entry.offset), static_cast<size_t>(entry.stored_size));
    if (stored.size() < kBands * sizeof(uint32_t))
        return std::nullopt;
    std::vector<uint32_t> sizes(kBands);
    std::memcpy(sizes.data(), stored.data(), kBands * sizeof(uint32_t));
    std::vector<size_t> starts(kBands);
    size_t at = kBands * sizeof(uint32_t);
    for (uint32_t i = 0; i < kBands; ++i) {
        starts[i] = at;
        at += sizes[i];
    }
    if (at != stored.size())
        return std::nullopt;
    std::vector<int16_t> samples(static_cast<size_t>(kEtopoWidth) * kEtopoHeight);
    std::atomic<bool> ok{true};
    util::parallel_for(kBands, [&](const uint32_t i) {
        const size_t first = static_cast<size_t>(i) * kHeightBandRows;
        const size_t rows = std::min<size_t>(kHeightBandRows, kEtopoHeight - first);
        if (!decode_band(stored.subspan(starts[i], sizes[i]),
                         std::span<int16_t>(samples).subspan(first * kEtopoWidth, rows * kEtopoWidth)))
            ok = false;
    });
    if (!ok)
        return std::nullopt;
    return samples;
}

} // namespace

Blob::Blob(std::vector<uint8_t>&& owned) : m_owned(std::move(owned)) {}

Blob::Blob(const std::span<const uint8_t> embedded) : m_embedded(embedded) {}

std::span<const uint8_t> Blob::bytes() const
{
    return m_owned.empty() ? m_embedded : std::span<const uint8_t>(m_owned);
}

bool bundled()
{
    return !pack_g().empty();
}

bool exists(const std::string_view name)
{
    std::error_code error;
    return bundled() ? find_entry(name).has_value() : std::filesystem::exists(file_path(name), error);
}

std::optional<Blob> load(const std::string_view name)
{
    if (bundled()) {
        const std::optional<PackEntry> entry = find_entry(name);
        if (!entry)
            return std::nullopt;
        const std::span<const uint8_t> stored =
            pack_g().subspan(static_cast<size_t>(entry->offset), static_cast<size_t>(entry->stored_size));
        if (entry->codec == Codec::Raw)
            return Blob(stored);
        if (entry->codec != Codec::Zstd)
            return std::nullopt;
        std::vector<uint8_t> bytes(static_cast<size_t>(entry->size));
        const size_t got = ZSTD_decompress(bytes.data(), bytes.size(), stored.data(), stored.size());
        if (ZSTD_isError(got) != 0 || got != bytes.size())
            return std::nullopt;
        return Blob(std::move(bytes));
    }
    const std::string path = file_path(name);
    std::error_code error;
    const uintmax_t size = std::filesystem::file_size(path, error);
    if (error)
        return std::nullopt;
    const std::unique_ptr<std::FILE, FileCloser> file(std::fopen(path.c_str(), "rb"));
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    if (!file || std::fread(bytes.data(), 1, bytes.size(), file.get()) != bytes.size())
        return std::nullopt;
    return Blob(std::move(bytes));
}

std::optional<std::vector<int16_t>> load_heights()
{
    if (bundled()) {
        const std::optional<PackEntry> entry = find_entry(kHeightsEntry);
        return entry && entry->codec == Codec::Heights ? decode_heights(*entry) : std::nullopt;
    }
    const std::unique_ptr<std::FILE, FileCloser> file(std::fopen(file_path(kHeightsFile).c_str(), "rb"));
    if (!file)
        return std::nullopt;
    std::vector<int16_t> row(kEtopoWidth + 1); // the file repeats the -180 column at +180
    std::vector<int16_t> samples(static_cast<size_t>(kEtopoWidth) * kEtopoHeight);
    for (uint32_t j = 0; j < kEtopoHeight; ++j) {
        if (std::fread(row.data(), sizeof(int16_t), row.size(), file.get()) != row.size())
            return std::nullopt;
        std::transform(row.begin(), row.end() - 1, samples.begin() + static_cast<ptrdiff_t>(j) * kEtopoWidth,
                       [](const int16_t h) { return std::max<int16_t>(h, 0); });
    }
    if (std::fgetc(file.get()) != EOF)
        return std::nullopt;
    return samples;
}

std::span<const uint8_t> font(const Font which)
{
    switch (which) {
    case Font::Mono: return {cw_font_mono_begin, static_cast<size_t>(cw_font_mono_end - cw_font_mono_begin)};
    case Font::MonoBold:
        return {cw_font_mono_bold_begin, static_cast<size_t>(cw_font_mono_bold_end - cw_font_mono_bold_begin)};
    case Font::Label: return {cw_font_label_begin, static_cast<size_t>(cw_font_label_end - cw_font_label_begin)};
    case Font::Unset:
    case Font::Size: break;
    }
    return {};
}

std::string_view notices()
{
    return {reinterpret_cast<const char*>(cw_notices_begin), static_cast<size_t>(cw_notices_end - cw_notices_begin)};
}

} // namespace assets

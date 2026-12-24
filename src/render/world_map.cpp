#include "render/world_map.h"

#include "util/parallel.h"

#include "stb_image.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstring>
#include <format>
#include <iostream>
#include <limits>
#include <memory>

namespace render {

namespace {

constexpr uint32_t kMaxTextureSize = 16384;
/// Slices are padded with at least this many of their neighbours' columns on
/// each side, enough for 8x anisotropic sampling several mip levels down.
constexpr uint32_t kMinGutter = 256;
/// Padded widths are a multiple of this, so the mip levels in use halve
/// exactly and neighbouring slices stay aligned.
constexpr uint32_t kWidthAlignment = 256;
constexpr uint32_t kRowsPerTask = 64; ///< a multiple of 4 (block rows)

/// @brief How a map is cut into overlapping west-to-east slices.
struct SliceLayout {
    uint32_t count;
    uint32_t core;   ///< columns a slice owns
    uint32_t gutter; ///< columns repeated from each neighbour
    uint32_t width;  ///< core + 2 * gutter
};

/// @brief A run of columns to copy from the map into a slice.
struct ColumnSpan {
    uint32_t source;
    uint32_t target;
    uint32_t count;
};

/// @brief One slice at full resolution.
template <typename T>
struct Slice {
    uint32_t width;
    uint32_t height;
    std::vector<T> texels;
};

/// @brief Frees stb_image's memory.
struct StbiFree {
    void operator()(uint8_t* p) const { stbi_image_free(p); }
};

using Rgba = std::array<uint8_t, 4>;

/// @brief The fewest slices that fit the GPU's texture size.
SliceLayout slice_layout(const uint32_t map_width)
{
    for (uint32_t count = 1;; ++count) {
        const uint32_t core = map_width / count;
        const uint32_t width = (core + 2 * kMinGutter + kWidthAlignment - 1) / kWidthAlignment * kWidthAlignment;
        if (map_width % count == 0 && (width - core) % 2 == 0 && width <= kMaxTextureSize)
            return SliceLayout{.count = count, .core = core, .gutter = (width - core) / 2, .width = width};
    }
}

/// @brief The columns of slice `index`, wrapping around the 180 meridian.
std::vector<ColumnSpan> slice_columns(const SliceLayout& layout, const uint32_t index)
{
    const uint32_t map_width = layout.core * layout.count;
    std::vector<ColumnSpan> spans;
    spans.reserve(4);
    uint32_t source = (index * layout.core + map_width - layout.gutter % map_width) % map_width;
    for (uint32_t done = 0; done < layout.width;) {
        const uint32_t count = std::min(layout.width - done, map_width - source);
        spans.emplace_back(ColumnSpan{.source = source, .target = done, .count = count});
        done += count;
        source = 0;
    }
    return spans;
}

/// @brief Calls work(first_row, end_row) for bands of rows on all cores.
template <typename F>
void for_rows(const uint32_t rows, const F& work)
{
    util::parallel_for((rows + kRowsPerTask - 1) / kRowsPerTask, [&](const uint32_t i) {
        work(i * kRowsPerTask, std::min(rows, (i + 1) * kRowsPerTask));
    });
}

template <typename T>
Slice<T> cut_slice(const T* map, const SliceLayout& layout, const uint32_t height, const uint32_t index)
{
    const std::vector<ColumnSpan> spans = slice_columns(layout, index);
    const size_t map_width = static_cast<size_t>(layout.core) * layout.count;
    Slice<T> out{.width = layout.width, .height = height, .texels = {}};
    out.texels.resize(static_cast<size_t>(layout.width) * height);
    for_rows(height, [&](const uint32_t first, const uint32_t end) {
        for (uint32_t y = first; y < end; ++y)
            for (const ColumnSpan& span : spans)
                std::copy_n(map + y * map_width + span.source, span.count,
                            out.texels.begin() + static_cast<ptrdiff_t>(size_t{y} * layout.width + span.target));
    });
    return out;
}

/// @brief sRGB to linear (16 bit) and back.
struct SrgbTables {
    std::array<uint16_t, 256> to_linear;
    std::array<uint8_t, 4096> to_srgb; ///< by the top 12 bits
};

const SrgbTables& srgb_tables()
{
    static const SrgbTables tables = []() {
        SrgbTables t{};
        for (size_t i = 0; i < t.to_linear.size(); ++i) {
            const double c = static_cast<double>(i) / 255.0;
            const double linear = c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
            t.to_linear[i] = static_cast<uint16_t>(std::lround(linear * 65535.0));
        }
        for (size_t i = 0; i < t.to_srgb.size(); ++i) {
            const double linear = (static_cast<double>(i) + 0.5) / 4096.0;
            const double c = linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
            t.to_srgb[i] = static_cast<uint8_t>(std::lround(std::min(c, 1.0) * 255.0));
        }
        return t;
    }();
    return tables;
}

Rgba average(const Rgba& a, const Rgba& b, const Rgba& c, const Rgba& d)
{
    const SrgbTables& t = srgb_tables();
    Rgba out{0, 0, 0, 255};
    for (size_t i = 0; i < 3; ++i) {
        const uint32_t sum = uint32_t{t.to_linear[a[i]]} + t.to_linear[b[i]] + t.to_linear[c[i]] + t.to_linear[d[i]];
        out[i] = t.to_srgb[sum >> 6];
    }
    return out;
}

int16_t average(const int16_t a, const int16_t b, const int16_t c, const int16_t d)
{
    return static_cast<int16_t>((int32_t{a} + b + c + d + 2) >> 2);
}

/// @brief The next mip level: averages of 2x2 texels.
template <typename T>
Slice<T> halve(const Slice<T>& in)
{
    Slice<T> out{.width = std::max(in.width / 2, 1u), .height = std::max(in.height / 2, 1u), .texels = {}};
    out.texels.resize(static_cast<size_t>(out.width) * out.height);
    for_rows(out.height, [&](const uint32_t first, const uint32_t end) {
        for (uint32_t y = first; y < end; ++y) {
            const T* top = in.texels.data() + static_cast<size_t>(std::min(2 * y, in.height - 1)) * in.width;
            const T* bottom = in.texels.data() + static_cast<size_t>(std::min(2 * y + 1, in.height - 1)) * in.width;
            for (uint32_t x = 0; x < out.width; ++x) {
                const uint32_t x0 = std::min(2 * x, in.width - 1);
                const uint32_t x1 = std::min(2 * x + 1, in.width - 1);
                out.texels[static_cast<size_t>(y) * out.width + x] = average(top[x0], top[x1], bottom[x0], bottom[x1]);
            }
        }
    });
    return out;
}

std::vector<uint8_t> encode_bc7(const Slice<Rgba>& image)
{
    const uint32_t across = (image.width + 3) / 4;
    const uint32_t down = (image.height + 3) / 4;
    std::vector<uint8_t> out(static_cast<size_t>(across) * down * 16);
    for_rows(down, [&](const uint32_t first, const uint32_t end) {
        std::array<Rgba, 16> block{};
        for (uint32_t by = first; by < end; ++by)
            for (uint32_t bx = 0; bx < across; ++bx) {
                for (uint32_t i = 0; i < 16; ++i) {
                    const uint32_t x = std::min(bx * 4 + i % 4, image.width - 1);
                    const uint32_t y = std::min(by * 4 + i / 4, image.height - 1);
                    block[i] = image.texels[static_cast<size_t>(y) * image.width + x];
                }
                encode_bc7_block(block[0].data(), out.data() + (static_cast<size_t>(by) * across + bx) * 16);
            }
    });
    return out;
}

std::vector<uint8_t> to_bytes(const Slice<Rgba>& image, const MapFormat format)
{
    if (format == MapFormat::Bc7Srgb)
        return encode_bc7(image);
    std::vector<uint8_t> out(image.texels.size() * sizeof(Rgba));
    std::memcpy(out.data(), image.texels.data(), out.size());
    return out;
}

std::vector<uint8_t> to_bytes(const Slice<int16_t>& image, const MapFormat format)
{
    if (format == MapFormat::R16Snorm) {
        std::vector<uint8_t> out(image.texels.size() * sizeof(int16_t));
        std::memcpy(out.data(), image.texels.data(), out.size());
        return out;
    }
    std::vector<float> values(image.texels.size());
    std::transform(image.texels.begin(), image.texels.end(), values.begin(),
                   [](const int16_t h) { return static_cast<float>(h) / 32767.0f; });
    std::vector<uint8_t> out(values.size() * sizeof(float));
    std::memcpy(out.data(), values.data(), out.size());
    return out;
}

template <typename T>
WorldMap build_map(const T* texels, const uint32_t width, const uint32_t height, const MapFormat format)
{
    const SliceLayout layout = slice_layout(width);
    const uint32_t levels = static_cast<uint32_t>(std::bit_width(std::max(layout.width, height)));
    WorldMap map{.format = format, .width = layout.width, .height = height, .layers = layout.count, .levels = levels, .images = {}};
    map.images.reserve(static_cast<size_t>(layout.count) * levels);
    for (uint32_t layer = 0; layer < layout.count; ++layer) {
        Slice<T> image = cut_slice(texels, layout, height, layer);
        for (uint32_t level = 0; level < levels; ++level) {
            if (level > 0)
                image = halve(image);
            map.images.emplace_back(MapImage{.layer = layer,
                                             .level = level,
                                             .width = image.width,
                                             .height = image.height,
                                             .bytes = to_bytes(image, format)});
        }
    }
    return map;
}

/// @brief Appends bit fields, least significant bit first.
struct BitWriter {
    uint64_t words[2];
    uint32_t at;
};

void put(BitWriter& w, const uint64_t value, const uint32_t bits)
{
    const uint32_t word = w.at / 64;
    const uint32_t shift = w.at % 64;
    w.words[word] |= value << shift;
    if (shift + bits > 64)
        w.words[word + 1] |= value >> (64 - shift);
    w.at += bits;
}

/// @brief A block's two end colors: 7 bits per channel plus a shared low bit.
struct Endpoint {
    std::array<int32_t, 3> high;
    int32_t low;
    std::array<float, 3> value; ///< decoded, 0..255
};

Endpoint quantize(const std::array<float, 3>& color)
{
    Endpoint best{};
    float best_error = std::numeric_limits<float>::max();
    for (int32_t low = 0; low < 2; ++low) {
        Endpoint e{.high = {}, .low = low, .value = {}};
        float error = 0.0f;
        for (size_t c = 0; c < 3; ++c) {
            const float q = (color[c] - static_cast<float>(low)) * 0.5f + 0.5f;
            e.high[c] = std::clamp(static_cast<int32_t>(q), 0, 127);
            e.value[c] = static_cast<float>(e.high[c] * 2 + low);
            error += (e.value[c] - color[c]) * (e.value[c] - color[c]);
        }
        if (error < best_error) {
            best_error = error;
            best = e;
        }
    }
    return best;
}

/// @brief Picks each texel's step (0..15) along the line between two colors.
/// @return The summed squared error.
float pick_steps(const float (&texels)[16][3], const Endpoint& a, const Endpoint& b, std::array<uint8_t, 16>& steps)
{
    constexpr std::array<float, 16> kWeights = {0.0f,       4 / 64.0f,  9 / 64.0f,  13 / 64.0f, 17 / 64.0f, 21 / 64.0f,
                                                26 / 64.0f, 30 / 64.0f, 34 / 64.0f, 38 / 64.0f, 43 / 64.0f, 47 / 64.0f,
                                                51 / 64.0f, 55 / 64.0f, 60 / 64.0f, 1.0f};
    const float d[3] = {b.value[0] - a.value[0], b.value[1] - a.value[1], b.value[2] - a.value[2]};
    const float len2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
    const float scale = len2 > 0.0f ? 15.0f / len2 : 0.0f;
    float total = 0.0f;
    for (size_t i = 0; i < 16; ++i) {
        const float* p = texels[i];
        const float t = ((p[0] - a.value[0]) * d[0] + (p[1] - a.value[1]) * d[1] + (p[2] - a.value[2]) * d[2]) * scale;
        const uint8_t step = static_cast<uint8_t>(std::clamp(t + 0.5f, 0.0f, 15.0f));
        steps[i] = step;
        for (size_t c = 0; c < 3; ++c) {
            const float e = a.value[c] + d[c] * kWeights[step] - p[c];
            total += e * e;
        }
    }
    return total;
}

} // namespace

void encode_bc7_block(const uint8_t* rgba, uint8_t* out)
{
    assert(rgba != nullptr && out != nullptr);
    float texels[16][3];
    float mean[3] = {0.0f, 0.0f, 0.0f};
    for (size_t i = 0; i < 16; ++i)
        for (size_t c = 0; c < 3; ++c) {
            texels[i][c] = static_cast<float>(rgba[i * 4 + c]);
            mean[c] += texels[i][c] / 16.0f;
        }
    // The colors' principal axis, by power iteration on their covariance.
    float cov[6] = {};
    for (const float(&p)[3] : texels) {
        const float r = p[0] - mean[0];
        const float g = p[1] - mean[1];
        const float b = p[2] - mean[2];
        cov[0] += r * r;
        cov[1] += r * g;
        cov[2] += r * b;
        cov[3] += g * g;
        cov[4] += g * b;
        cov[5] += b * b;
    }
    float axis[3] = {cov[0] + cov[1] + cov[2], cov[1] + cov[3] + cov[4], cov[2] + cov[4] + cov[5]};
    if (std::fabs(axis[0]) + std::fabs(axis[1]) + std::fabs(axis[2]) < 1e-3f)
        axis[0] = 1.0f; // channels that cancel out: any start will do
    for (int32_t i = 0; i < 4; ++i) {
        const float x = cov[0] * axis[0] + cov[1] * axis[1] + cov[2] * axis[2];
        const float y = cov[1] * axis[0] + cov[3] * axis[1] + cov[4] * axis[2];
        const float z = cov[2] * axis[0] + cov[4] * axis[1] + cov[5] * axis[2];
        const float n = std::sqrt(x * x + y * y + z * z);
        if (n < 1e-6f)
            break;
        axis[0] = x / n;
        axis[1] = y / n;
        axis[2] = z / n;
    }
    float lo = 0.0f;
    float hi = 0.0f;
    for (const float(&p)[3] : texels) {
        const float t = (p[0] - mean[0]) * axis[0] + (p[1] - mean[1]) * axis[1] + (p[2] - mean[2]) * axis[2];
        lo = std::min(lo, t);
        hi = std::max(hi, t);
    }
    std::array<float, 3> c0{};
    std::array<float, 3> c1{};
    for (size_t c = 0; c < 3; ++c) {
        c0[c] = std::clamp(mean[c] + axis[c] * lo, 0.0f, 255.0f);
        c1[c] = std::clamp(mean[c] + axis[c] * hi, 0.0f, 255.0f);
    }
    Endpoint a = quantize(c0);
    Endpoint b = quantize(c1);
    std::array<uint8_t, 16> steps{};
    const float error = pick_steps(texels, a, b, steps);

    // Refit the end colors to the chosen steps (least squares), once.
    float aa = 0.0f;
    float ab = 0.0f;
    float bb = 0.0f;
    float ap[3] = {};
    float bp[3] = {};
    for (size_t i = 0; i < 16; ++i) {
        const float t = static_cast<float>(steps[i]) / 15.0f;
        const float s = 1.0f - t;
        aa += s * s;
        ab += s * t;
        bb += t * t;
        for (size_t c = 0; c < 3; ++c) {
            ap[c] += s * texels[i][c];
            bp[c] += t * texels[i][c];
        }
    }
    const float det = aa * bb - ab * ab;
    if (error > 0.0f && det > 1e-3f) {
        for (size_t c = 0; c < 3; ++c) {
            c0[c] = std::clamp((ap[c] * bb - bp[c] * ab) / det, 0.0f, 255.0f);
            c1[c] = std::clamp((bp[c] * aa - ap[c] * ab) / det, 0.0f, 255.0f);
        }
        const Endpoint a2 = quantize(c0);
        const Endpoint b2 = quantize(c1);
        std::array<uint8_t, 16> steps2{};
        if (pick_steps(texels, a2, b2, steps2) < error) {
            a = a2;
            b = b2;
            steps = steps2;
        }
    }

    // The first step's top bit is implied 0.
    if (steps[0] >= 8) {
        std::swap(a, b);
        for (uint8_t& step : steps)
            step = static_cast<uint8_t>(15 - step);
    }
    BitWriter w{.words = {0, 0}, .at = 0};
    put(w, uint64_t{1} << 6, 7); // mode 6
    for (size_t c = 0; c < 3; ++c) {
        put(w, static_cast<uint64_t>(a.high[c]), 7);
        put(w, static_cast<uint64_t>(b.high[c]), 7);
    }
    put(w, 127, 7); // alpha: opaque, give or take the shared low bit
    put(w, 127, 7);
    put(w, static_cast<uint64_t>(a.low), 1);
    put(w, static_cast<uint64_t>(b.low), 1);
    put(w, steps[0], 3);
    for (size_t i = 1; i < 16; ++i)
        put(w, steps[i], 4);
    std::memcpy(out, w.words, 16);
}

std::optional<WorldMap> make_color_map(const std::string_view name, const std::span<const uint8_t> jpeg,
                                       const bool compress)
{
    int width = 0;
    int height = 0;
    int channels = 0;
    const std::unique_ptr<uint8_t, StbiFree> pixels(
        stbi_load_from_memory(jpeg.data(), static_cast<int>(jpeg.size()), &width, &height, &channels, 4));
    if (!pixels) {
        std::cerr << std::format("map: cannot decode {}: {}\n", name, stbi_failure_reason());
        return std::nullopt;
    }
    if (width != 2 * height) {
        std::cerr << std::format("map: {} is {}x{}, expected a 2:1 world map\n", name, width, height);
        return std::nullopt;
    }
    return build_map(reinterpret_cast<const Rgba*>(pixels.get()), static_cast<uint32_t>(width),
                     static_cast<uint32_t>(height), compress ? MapFormat::Bc7Srgb : MapFormat::Rgba8Srgb);
}

WorldMap make_height_map(const uint32_t width, const uint32_t height, const std::span<const int16_t> samples,
                         const MapFormat format)
{
    assert(samples.size() == static_cast<size_t>(width) * height);
    return build_map(samples.data(), width, height, format);
}

} // namespace render

#include "astro/spk.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <format>
#include <iostream>
#include <string_view>

namespace astro {

namespace {

constexpr size_t kRecordBytes = 1024;
constexpr size_t kWordsPerRecord = kRecordBytes / sizeof(double);
constexpr int32_t kSpkType2 = 2;

/// @brief Reads a little-endian int32 at byte `offset` of `bytes`.
int32_t read_i32(const std::vector<double>& words, const size_t offset)
{
    int32_t value = 0;
    std::memcpy(&value, reinterpret_cast<const uint8_t*>(words.data()) + offset, sizeof(value));
    return value;
}

/// @brief Reads the whole file into 8-byte words.
std::optional<std::vector<double>> read_words(const std::string& path)
{
    FILE* file = std::fopen(path.c_str(), "rb");
    if (file == nullptr)
        return std::nullopt;
    std::fseek(file, 0, SEEK_END);
    const long size = std::ftell(file);
    std::fseek(file, 0, SEEK_SET);
    if (size <= 0 || static_cast<size_t>(size) % kRecordBytes != 0) {
        std::fclose(file);
        return std::nullopt;
    }
    std::vector<double> words(static_cast<size_t>(size) / sizeof(double));
    const size_t read = std::fread(words.data(), 1, static_cast<size_t>(size), file);
    std::fclose(file);
    if (read != static_cast<size_t>(size))
        return std::nullopt;
    return words;
}

} // namespace

SpkFile::SpkFile() = default;
SpkFile::~SpkFile() = default;
SpkFile::SpkFile(SpkFile&& other) noexcept = default;

SpkFile& SpkFile::operator=(SpkFile&& other) noexcept
{
    if (this != &other) {
        m_words = std::move(other.m_words);
        m_segments = std::move(other.m_segments);
    }
    return *this;
}

std::optional<SpkFile> SpkFile::open(const std::string& path)
{
    std::optional<std::vector<double>> words = read_words(path);
    if (!words) {
        std::cerr << std::format("spk: cannot read {} (run scripts/fetch-assets.sh)\n", path);
        return std::nullopt;
    }

    // File record: LOCIDW[8] ND NI LOCIFN[60] FWARD BWARD FREE LOCFMT[8].
    const char* header = reinterpret_cast<const char*>(words->data());
    const std::string_view id(header, 8);
    const std::string_view format(header + 88, 8);
    const int32_t nd = read_i32(*words, 8);
    const int32_t ni = read_i32(*words, 12);
    if (id != "DAF/SPK " || format != "LTL-IEEE" || nd != 2 || ni != 6) {
        std::cerr << std::format("spk: {} is not a little-endian DAF/SPK file\n", path);
        return std::nullopt;
    }
    const size_t summary_words = static_cast<size_t>(nd + (ni + 1) / 2);

    SpkFile spk;
    spk.m_segments.reserve(16);
    int32_t record = read_i32(*words, 76); // FWARD: first summary record (1-based)
    while (record > 0) {
        const size_t base = static_cast<size_t>(record - 1) * kWordsPerRecord;
        if (base + kWordsPerRecord > words->size())
            break;
        const int32_t next = static_cast<int32_t>((*words)[base]);
        const int32_t count = static_cast<int32_t>((*words)[base + 2]);
        for (int32_t i = 0; i < count; ++i) {
            const size_t s = base + 3 + static_cast<size_t>(i) * summary_words;
            const size_t ints = (s + static_cast<size_t>(nd)) * sizeof(double);
            const int32_t type = read_i32(*words, ints + 12);
            if (type != kSpkType2)
                continue;
            const int32_t begin = read_i32(*words, ints + 16); // 1-based word address
            const int32_t end = read_i32(*words, ints + 20);
            const size_t tail = static_cast<size_t>(end) - 4; // INIT INTLEN RSIZE N
            if (static_cast<size_t>(end) > words->size() || begin <= 0)
                continue;
            spk.m_segments.emplace_back(Segment{
                .target = read_i32(*words, ints),
                .center = read_i32(*words, ints + 4),
                .start_et = (*words)[s],
                .end_et = (*words)[s + 1],
                .data_begin = static_cast<size_t>(begin) - 1,
                .init = (*words)[tail],
                .interval = (*words)[tail + 1],
                .record_size = static_cast<size_t>((*words)[tail + 2]),
                .record_count = static_cast<size_t>((*words)[tail + 3]),
            });
        }
        record = next;
    }
    spk.m_words = std::move(*words);
    return spk;
}

simd_double3 SpkFile::evaluate(const Segment& segment, const double et) const
{
    size_t index = static_cast<size_t>(std::floor((et - segment.init) / segment.interval));
    if (index >= segment.record_count)
        index = segment.record_count - 1; // et == end of the last interval
    const double* rec = m_words.data() + segment.data_begin + index * segment.record_size;
    const double mid = rec[0];
    const double radius = rec[1];
    const size_t n = (segment.record_size - 2) / 3; // coefficients per axis
    const double s = (et - mid) / radius;

    double out[3] = {0.0, 0.0, 0.0};
    for (size_t axis = 0; axis < 3; ++axis) {
        const double* c = rec + 2 + axis * n;
        // Clenshaw recurrence for sum c_k T_k(s).
        double b1 = 0.0;
        double b2 = 0.0;
        for (size_t k = n; k-- > 1;) {
            const double b0 = 2.0 * s * b1 - b2 + c[k];
            b2 = b1;
            b1 = b0;
        }
        out[axis] = s * b1 - b2 + c[0];
    }
    return simd_make_double3(out[0], out[1], out[2]);
}

std::optional<simd_double3> SpkFile::position(const int32_t target, const int32_t center, const double et) const
{
    for (const Segment& segment : m_segments) {
        if (segment.target == target && segment.center == center && et >= segment.start_et &&
            et <= segment.end_et)
            return evaluate(segment, et);
    }
    return std::nullopt;
}

std::optional<simd_double3> SpkFile::barycentric(int32_t target, const double et) const
{
    simd_double3 sum = simd_make_double3(0.0, 0.0, 0.0);
    // Each hop moves one level toward the barycenter; a handful is plenty.
    for (int32_t hops = 0; hops < 8 && target != naif::kSolarSystemBarycenter; ++hops) {
        const Segment* found = nullptr;
        for (const Segment& segment : m_segments) {
            if (segment.target == target && et >= segment.start_et && et <= segment.end_et) {
                found = &segment;
                break;
            }
        }
        if (found == nullptr)
            return std::nullopt;
        sum += evaluate(*found, et);
        target = found->center;
    }
    if (target != naif::kSolarSystemBarycenter)
        return std::nullopt;
    return sum;
}

} // namespace astro

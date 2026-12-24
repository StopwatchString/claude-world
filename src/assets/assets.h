#ifndef CLAUDE_WORLD_ASSETS_ASSETS_H
#define CLAUDE_WORLD_ASSETS_ASSETS_H

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// Data files by name ("de440s.bsp"). A bundled executable carries them all
// inside itself; a development build reads them from ./assets.

namespace assets {

/// @brief A file's bytes, either owned or inside the executable.
class Blob final {
public:
    Blob() = default;
    explicit Blob(std::vector<uint8_t>&& owned);
    explicit Blob(std::span<const uint8_t> embedded);
    ~Blob() = default;

    Blob(const Blob& other) = delete;
    Blob& operator=(const Blob& other) = delete;

    Blob(Blob&& other) noexcept = default;
    Blob& operator=(Blob&& other) noexcept = default;

    [[nodiscard]] std::span<const uint8_t> bytes() const;

private:
    std::vector<uint8_t> m_owned;
    std::span<const uint8_t> m_embedded;
};

/// @brief Fonts, built into every executable.
enum class Font : int8_t {
    Unset = 0,
    Mono,
    MonoBold,
    Label, ///< country names
    Size,
};

/// @brief True if this executable carries its own data.
[[nodiscard]] bool bundled();

[[nodiscard]] bool exists(std::string_view name);

/// @brief Loads a file.
/// @return nullopt if there is no such file or it is damaged.
[[nodiscard]] std::optional<Blob> load(std::string_view name);

/// @brief Loads the ETOPO1 ground heights: kEtopoHeight rows of kEtopoWidth
///        metres, below sea level clamped to 0.
/// @return nullopt if they are missing or damaged.
[[nodiscard]] std::optional<std::vector<int16_t>> load_heights();

[[nodiscard]] std::span<const uint8_t> font(Font which);

/// @brief Licenses of this program and everything in it.
[[nodiscard]] std::string_view notices();

} // namespace assets

#endif // CLAUDE_WORLD_ASSETS_ASSETS_H

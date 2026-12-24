#ifndef CLAUDE_WORLD_UI_UTF8_H
#define CLAUDE_WORLD_UI_UTF8_H

#include <cstdint>
#include <string_view>

namespace ui {

/// @brief Decodes the UTF-8 sequence at `text[i]` and advances `i`. Invalid
///        bytes decode to U+FFFD.
inline char32_t next_codepoint(const std::string_view text, size_t& i)
{
    const uint8_t b0 = static_cast<uint8_t>(text[i]);
    uint32_t length = 1;
    char32_t cp = b0;
    if (b0 >= 0xF0) {
        length = 4;
        cp = b0 & 0x07u;
    } else if (b0 >= 0xE0) {
        length = 3;
        cp = b0 & 0x0Fu;
    } else if (b0 >= 0xC0) {
        length = 2;
        cp = b0 & 0x1Fu;
    } else if (b0 >= 0x80) {
        ++i;
        return U'\uFFFD';
    }
    if (i + length > text.size()) {
        i = text.size();
        return U'\uFFFD';
    }
    for (uint32_t k = 1; k < length; ++k)
        cp = (cp << 6) | (static_cast<uint8_t>(text[i + k]) & 0x3Fu);
    i += length;
    return cp;
}

} // namespace ui

#endif // CLAUDE_WORLD_UI_UTF8_H

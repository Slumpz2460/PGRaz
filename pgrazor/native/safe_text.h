#pragma once
// Bounds-checked text helpers shared by the GBL / VNext / JNI paths.
// Fixed stack buffers are never written past their size; managed UTF-16 strings are
// converted through std::string with an explicit character cap and null checks.
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace pgr_text {

// Copies a NUL-terminated string into a fixed buffer and always NUL-terminates.
template <size_t N>
inline void copy(char (&dst)[N], const char *src) noexcept {
    if (N == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t i = 0;
    for (; i + 1 < N && src[i]; ++i) dst[i] = src[i];
    dst[i] = '\0';
}

// snprintf into a fixed buffer with guaranteed termination. Returns the number of
// characters stored (never N, never negative).
template <size_t N>
inline int format(char (&dst)[N], const char *fmt, ...) noexcept {
    if (N == 0) return 0;
    if (!fmt) {
        dst[0] = '\0';
        return 0;
    }
    va_list ap;
    va_start(ap, fmt);
    const int n = std::vsnprintf(dst, N, fmt, ap);
    va_end(ap);
    dst[N - 1] = '\0';
    if (n < 0) return 0;
    return static_cast<size_t>(n) < N ? n : static_cast<int>(N - 1);
}

// Length of a NUL-terminated string, capped at max_bytes (never reads past max_bytes).
inline size_t length_capped(const char *text, size_t max_bytes) noexcept {
    if (!text) return 0;
    size_t n = 0;
    while (n < max_bytes && text[n]) ++n;
    return n;
}

// True when `text` is a NUL-terminated string of at most `max_bytes` bytes.
inline bool fits(const char *text, size_t max_bytes) noexcept {
    return text && length_capped(text, max_bytes) < max_bytes;
}

// UTF-16 (IL2CPP / .NET string chars, not NUL terminated) to UTF-8. Rejects null,
// empty, oversized and unavailable buffers instead of reading past `len`.
inline std::string utf16_to_utf8(const uint16_t *chars, int len, int max_chars = 256) {
    if (!chars || len <= 0 || len > max_chars || max_chars <= 0) return {};
    std::string out;
    out.reserve(static_cast<size_t>(len) * 2);
    for (int i = 0; i < len; ++i) {
        uint32_t c = chars[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < len && chars[i + 1] >= 0xDC00 &&
            chars[i + 1] < 0xE000) {
            c = 0x10000u + ((c - 0xD800u) << 10) + (chars[++i] - 0xDC00u);
        } else if (c >= 0xD800 && c < 0xE000) {
            c = '?';
        }
        if (c == 0) c = '?';
        if (c < 0x80) {
            out += char(c);
        } else if (c < 0x800) {
            out += char(0xC0 | (c >> 6));
            out += char(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += char(0xE0 | (c >> 12));
            out += char(0x80 | ((c >> 6) & 0x3F));
            out += char(0x80 | (c & 0x3F));
        } else {
            out += char(0xF0 | (c >> 18));
            out += char(0x80 | ((c >> 12) & 0x3F));
            out += char(0x80 | ((c >> 6) & 0x3F));
            out += char(0x80 | (c & 0x3F));
        }
    }
    return out;
}

// Reads a managed (IL2CPP) string through validated exports. A missing pointer, a
// bad length (> max_chars) or a null chars pointer returns an empty string.
inline std::string managed_string(void *str, int (*length_fn)(void *),
                                  const uint16_t *(*chars_fn)(void *), int max_chars = 256) {
    if (!str || !length_fn || !chars_fn) return {};
    const int n = length_fn(str);
    if (n <= 0 || n > max_chars) return {};
    const uint16_t *chars = chars_fn(str);
    if (!chars) return {};
    return utf16_to_utf8(chars, n, max_chars);
}

// Appends `text` up to `max_bytes`; never splits a fixed buffer, never throws on data.
inline void append_capped(std::string &out, const char *text, size_t max_bytes) {
    if (!text || out.size() >= max_bytes) return;
    const size_t room = max_bytes - out.size();
    const size_t n = length_capped(text, room);
    out.append(text, n);
}

}  // namespace pgr_text

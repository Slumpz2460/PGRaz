#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace pgr_mass_spin {

enum Mode : uint32_t { OFF = 0, PREVIEW = 1, RUN = 2 };
struct Config {
    uint64_t token = 0;
    Mode mode = OFF;
    uint32_t radius_m = 500;
    uint32_t delay_ms = 1500;
    uint32_t max_spins = 0;
};

inline bool number(const char *s, size_t n, uint64_t max, uint64_t &out) {
    if (!s || n == 0 || n > 19) return false;
    uint64_t value = 0;
    for (size_t i = 0; i < n; ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        const uint64_t digit = static_cast<uint64_t>(s[i] - '0');
        if (digit > max || value > (max - digit) / 10) return false;
        value = value * 10 + digit;
    }
    out = value;
    return true;
}

// MS1|token|mode|radius_m|delay_ms|max_spins (0 means uncapped).
inline bool parse(const char *s, size_t n, Config &out) {
    out = Config{};
    if (!s || n < 16 || n > 96 || std::memcmp(s, "MS1|", 4) != 0) return false;
    uint64_t fields[5]{};
    size_t field = 0, start = 4;
    for (size_t i = 4; i <= n; ++i) {
        if (i < n && s[i] != '|') continue;
        if (field >= 5) return false;
        const uint64_t max = field == 0 ? static_cast<uint64_t>(INT64_MAX) :
            field == 1 ? static_cast<uint64_t>(RUN) : field == 2 ? 5000 : field == 3 ? 10000 : 500;
        if (!number(s + start, i - start, max, fields[field])) return false;
        ++field;
        start = i + 1;
    }
    if (field != 5 || start != n + 1 || fields[0] == 0 ||
        fields[2] < 25 || fields[3] < 250) return false;
    out.token = fields[0];
    out.mode = static_cast<Mode>(fields[1]);
    out.radius_m = static_cast<uint32_t>(fields[2]);
    out.delay_ms = static_cast<uint32_t>(fields[3]);
    out.max_spins = static_cast<uint32_t>(fields[4]);
    return true;
}

}  // namespace pgr_mass_spin

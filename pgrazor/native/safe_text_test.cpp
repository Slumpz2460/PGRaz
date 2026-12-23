// Focused tests for bounds-checked text helpers (fixed buffers, UTF-16 managed strings).
#include "safe_text.h"

#include <cstdio>
#include <cstring>
#include <string>

namespace {
int failures = 0;
void check(bool ok, const char *what) {
    if (!ok) {
        std::printf("FAIL %s\n", what);
        ++failures;
    }
}

int fake_len(void *s) { return static_cast<int>(reinterpret_cast<intptr_t>(s)); }
const uint16_t *chars_data = nullptr;
const uint16_t *fake_chars(void *) { return chars_data; }
}  // namespace

int main() {
    // copy: NUL-terminated, truncated, null-safe.
    char small[8];
    std::memset(small, 'X', sizeof(small));
    pgr_text::copy(small, "abcdefghijk");
    check(std::strcmp(small, "abcdefg") == 0, "copy truncates and terminates");
    pgr_text::copy(small, nullptr);
    check(small[0] == '\0', "copy null clears");
    pgr_text::copy(small, "ok");
    check(std::strcmp(small, "ok") == 0, "copy short string");

    // format: truncates, always terminates, handles null format.
    char line[12];
    std::memset(line, 'Y', sizeof(line));
    const int n = pgr_text::format(line, "op=%s value=%d", "VeryLongOperationName", 12345);
    check(n == int(sizeof(line) - 1), "format returns stored length");
    check(line[sizeof(line) - 1] == '\0', "format always terminates");
    check(std::strcmp(line, "op=VeryLong") == 0, "format truncates cleanly");
    pgr_text::format(line, nullptr);
    check(line[0] == '\0', "format null fmt clears");
    pgr_text::format(line, "%s", "short");
    check(std::strcmp(line, "short") == 0, "format short");

    // length_capped / fits never read past the limit.
    check(pgr_text::length_capped("abcdef", 4) == 4, "length_capped stops at limit");
    check(pgr_text::fits("abc", 4) && !pgr_text::fits("abcd", 4), "fits enforces limit");
    check(!pgr_text::fits(nullptr, 4), "fits null false");
    std::string out = "ab";
    pgr_text::append_capped(out, "cdefghij", 5);
    check(out == "abcde", "append_capped caps total bytes");
    pgr_text::append_capped(out, nullptr, 10);
    check(out == "abcde", "append_capped null ignored");

    // UTF-16 to UTF-8: ASCII, 2-byte, 3-byte, surrogate pair.
    const uint16_t ascii[] = {'G', 'B', 'L'};
    check(pgr_text::utf16_to_utf8(ascii, 3) == "GBL", "utf16 ascii");
    const uint16_t two[] = {0x00E9};
    check(pgr_text::utf16_to_utf8(two, 1) == "\xC3\xA9", "utf16 2-byte");
    const uint16_t three[] = {0x2603};
    check(pgr_text::utf16_to_utf8(three, 1) == "\xE2\x98\x83", "utf16 3-byte");
    const uint16_t pair[] = {0xD83D, 0xDE00};
    check(pgr_text::utf16_to_utf8(pair, 2) == "\xF0\x9F\x98\x80", "utf16 surrogate pair");
    // Bad surrogate and embedded NUL do not over-read.
    const uint16_t bad[] = {0xD800, 'A'};
    check(pgr_text::utf16_to_utf8(bad, 2) == "?A", "utf16 lone surrogate replaced");
    const uint16_t nul[] = {'A', 0, 'B'};
    check(pgr_text::utf16_to_utf8(nul, 3) == "A?B", "utf16 embedded NUL replaced");
    // Null chars and oversized lengths are rejected outright.
    check(pgr_text::utf16_to_utf8(nullptr, 3).empty(), "utf16 null chars");
    check(pgr_text::utf16_to_utf8(ascii, 0).empty(), "utf16 zero length");
    check(pgr_text::utf16_to_utf8(ascii, 3, 2).empty(), "utf16 over max chars");
    check(pgr_text::utf16_to_utf8(ascii, -1).empty(), "utf16 negative length");

    // managed_string: validates export pointers, length, and chars pointer.
    chars_data = ascii;
    check(pgr_text::managed_string(reinterpret_cast<void *>(3), fake_len, fake_chars) == "GBL",
          "managed string reads validated chars");
    check(pgr_text::managed_string(reinterpret_cast<void *>(500), fake_len, fake_chars).empty(),
          "managed string rejects oversize length");
    check(pgr_text::managed_string(reinterpret_cast<void *>(0), fake_len, fake_chars).empty(),
          "managed string rejects empty length");
    check(pgr_text::managed_string(nullptr, fake_len, fake_chars).empty(), "managed null string");
    check(pgr_text::managed_string(reinterpret_cast<void *>(3), nullptr, fake_chars).empty(),
          "managed null length fn");
    chars_data = nullptr;
    check(pgr_text::managed_string(reinterpret_cast<void *>(3), fake_len, fake_chars).empty(),
          "managed null chars");

    if (failures) {
        std::printf("safe_text_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("safe_text_test: OK\n");
    return 0;
}

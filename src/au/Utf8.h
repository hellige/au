#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace au {

namespace utf8 {

/** Decodes one UTF-8 sequence starting at s[i], advancing i past it.
 *
 * Strict, per RFC 3629: rejects overlong forms, surrogates (U+D800-U+DFFF),
 * code points beyond U+10FFFF, stray continuation bytes and truncated
 * sequences. On failure, i is left unchanged and false is returned. */
inline bool decode(std::string_view s, size_t &i, uint32_t &codepoint) {
  const auto at = [&](size_t j) { return static_cast<uint8_t>(s[j]); };
  const uint8_t b0 = at(i);
  size_t len;
  uint32_t cp;
  uint32_t min;
  if (b0 < 0x80) {
    codepoint = b0;
    i++;
    return true;
  } else if ((b0 & 0xe0) == 0xc0) {
    len = 2; cp = b0 & 0x1f; min = 0x80;
  } else if ((b0 & 0xf0) == 0xe0) {
    len = 3; cp = b0 & 0x0f; min = 0x800;
  } else if ((b0 & 0xf8) == 0xf0) {
    len = 4; cp = b0 & 0x07; min = 0x10000;
  } else {
    return false;  // a continuation byte, or 0xf8-0xff
  }
  if (i + len > s.size()) return false;
  for (size_t j = 1; j < len; j++) {
    const uint8_t b = at(i + j);
    if ((b & 0xc0) != 0x80) return false;
    cp = cp << 6 | (b & 0x3f);
  }
  if (cp < min || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
    return false;
  codepoint = cp;
  i += len;
  return true;
}

inline bool isValid(std::string_view s) {
  uint32_t cp;
  for (size_t i = 0; i < s.size();)
    if (!decode(s, i, cp)) return false;
  return true;
}

/// Called on every string decoded to json, so it checks 8 bytes at a time.
inline bool isAscii(std::string_view s) {
  const char *p = s.data();
  size_t n = s.size();
  uint64_t any = 0;
  for (; n >= 8; p += 8, n -= 8) {
    uint64_t w;
    std::memcpy(&w, p, sizeof(w));
    any |= w;
  }
  for (; n; p++, n--) any |= static_cast<uint8_t>(*p);
  return !(any & 0x8080808080808080ull);
}

}

}

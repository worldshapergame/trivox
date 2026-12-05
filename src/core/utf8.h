#pragma once
// UTF-8 text: reading one code point at a time and stepping over whole letters (a caret never lands inside one).
#include <cstdint>
#include <string>

// the code point at s[i]; i moves past it. A byte that does not start a valid sequence reads as U+FFFD (one byte).
inline uint32_t utf8Decode(const std::string& s, size_t& i) {
  unsigned char c = (unsigned char)s[i];
  if (c < 0x80) {
    i++;
    return c;
  }
  int n = c >= 0xF8 ? -1 : c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : -1;
  if (n < 0 || i + (size_t)n >= s.size()) {
    i++;
    return 0xFFFD;
  }
  uint32_t cp = c & (0x3Fu >> n);
  for (int k = 1; k <= n; k++) {
    unsigned char d = (unsigned char)s[i + (size_t)k];
    if ((d & 0xC0) != 0x80) {
      i++;
      return 0xFFFD;
    }
    cp = (cp << 6) | (d & 0x3Fu);
  }
  i += (size_t)n + 1;
  return cp;
}

// where the letter after the one starting at i starts
inline size_t utf8Next(const std::string& s, size_t i) {
  if (i >= s.size()) return s.size();
  utf8Decode(s, i);
  return i;
}

// where the letter before position i starts
inline size_t utf8Prev(const std::string& s, size_t i) {
  if (i == 0) return 0;
  if (i > s.size()) i = s.size();
  size_t j = i - 1;
  int back = 0;
  while (j > 0 && back < 3 && ((unsigned char)s[j] & 0xC0) == 0x80) {
    j--;
    back++;
  }
  // only a real sequence counts as one letter: a stray continuation byte is a letter of its own
  size_t k = j;
  utf8Decode(s, k);
  return k == i ? j : i - 1;
}

inline void utf8Append(std::string& s, uint32_t cp) {
  if (cp < 0x80) s += (char)cp;
  else if (cp < 0x800) {
    s += (char)(0xC0 | (cp >> 6));
    s += (char)(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    s += (char)(0xE0 | (cp >> 12));
    s += (char)(0x80 | ((cp >> 6) & 0x3F));
    s += (char)(0x80 | (cp & 0x3F));
  } else {
    s += (char)(0xF0 | (cp >> 18));
    s += (char)(0x80 | ((cp >> 12) & 0x3F));
    s += (char)(0x80 | ((cp >> 6) & 0x3F));
    s += (char)(0x80 | (cp & 0x3F));
  }
}

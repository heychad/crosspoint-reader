#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>

// Input and navigation share hundredths of one percent (0..10000).
// Keep the typed spelling so "39." and "39.0" remain editable.
class ReaderPercentEntry {
 public:
  explicit ReaderPercentEntry(int initial = 0) : initial(std::clamp(initial, 0, 10000)) {}

  int basisPoints() const { return length ? parse() : initial; }
  void set(int value) {
    initial = std::clamp(value, 0, 10000);
    length = 0;
    text[0] = '\0';
  }

  bool edit(int key) {
    if (key == -1) {
      if (!length) return false;
      text[--length] = '\0';
      return true;
    }
    const char* point = std::strchr(text, '.');
    if (key == -2) {
      if (!length || point || length == sizeof(text) - 1) return false;
      text[length++] = '.';
    } else {
      if (key < 0 || key > 9 || length == sizeof(text) - 1 || (point && std::strlen(point) == 3)) return false;
      if (length == 1 && text[0] == '0') length = 0;
      text[length++] = static_cast<char>('0' + key);
    }
    text[length] = '\0';
    if (parse() <= 10000) return true;
    text[--length] = '\0';
    return false;
  }

  void format(char* output, size_t size) const {
    if (length)
      std::snprintf(output, size, "%s%%", text);
    else if (initial % 100)
      std::snprintf(output, size, "%d.%02d%%", initial / 100, initial % 100);
    else
      std::snprintf(output, size, "%d%%", initial / 100);
  }

 private:
  int parse() const {
    int whole = 0;
    const char* digit = text;
    while (*digit && *digit != '.') whole = whole * 10 + (*digit++ - '0');
    int result = whole * 100;
    if (*digit != '.') return result;
    ++digit;
    if (*digit) {
      result += (*digit++ - '0') * 10;
      if (*digit) result += *digit - '0';
    }
    return result;
  }

  int initial;
  char text[7]{};
  uint8_t length = 0;
};

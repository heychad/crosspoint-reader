#include <I18n.h>

#include <array>
#include <cassert>
#include <cstring>

#include "CrossPointSettings.h"
#include "HalClock.h"
#include "personalization/DisplayDate.h"

int main() {
  char text[32] = {};
  halClock.value.tm_year = 126;
  halClock.value.tm_mon = 1;
  halClock.value.tm_mday = 7;
  const std::array formats{"Feb 07, 2026", "07 Feb 2026", "02/07/2026",  "07/02/2026", "2026/02/07",
                           "02/07",        "07/02",       "February 07", "07 February"};
  for (size_t format = 0; format < formats.size(); ++format) {
    SETTINGS.dateFormat = format;
    SETTINGS.dateSeparator = 2;
    assert(formatDisplayDate(text, sizeof(text)));
    assert(std::strcmp(text, formats[format]) == 0);
  }
  SETTINGS.dateFormat = 4;
  SETTINGS.dateSeparator = 0;
  assert(formatDisplayDate(text, sizeof(text)) && std::strcmp(text, "2026.02.07") == 0);
  SETTINGS.dateSeparator = 1;
  assert(formatDisplayDate(text, sizeof(text)) && std::strcmp(text, "2026-02-07") == 0);
  I18N.setLanguage(Language::FR);
  SETTINGS.dateFormat = 7;
  assert(formatDisplayDate(text, sizeof(text)) && std::strcmp(text, "février 07") == 0);
  SETTINGS.dateFormat = 1;
  assert(formatDisplayDate(text, sizeof(text)) && std::strcmp(text, "07 févr. 2026") == 0);
  assert(!formatDisplayDate(text, 4) && text[0] == 0);
  assert(!formatDisplayDate(nullptr, 0));
  halClock.value.tm_mday = 0;
  assert(!formatDisplayDate(text, sizeof(text)) && text[0] == 0);
  halClock.value.tm_mday = 7;
  halClock.available = false;
  assert(!formatDisplayDate(text, sizeof(text)) && text[0] == 0);
}

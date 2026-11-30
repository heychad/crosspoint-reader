#include "DisplayDate.h"

#include <DateFormatting.h>
#include <HalClock.h>

#include "CrossPointSettings.h"

bool formatDisplayDate(char* text, size_t size) {
  if (size == 0) return false;
  struct tm now{};
  constexpr char separators[] = {'.', '-', '/'};
  const char separator = SETTINGS.dateSeparator < sizeof(separators) ? separators[SETTINGS.dateSeparator] : '/';
  if (halClock.localTime(now) && now.tm_year >= 0 && now.tm_year <= 8099 &&
      formatDateParts(text, size, now.tm_year + 1900, now.tm_mon + 1, now.tm_mday, SETTINGS.dateFormat, separator))
    return true;
  text[0] = '\0';
  return false;
}

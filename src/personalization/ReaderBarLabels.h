#pragma once

#include <I18n.h>

#include "ReaderBars.h"

namespace readerbarlabels {
inline constexpr StrId SLOT_LABELS[] = {StrId::STR_BAR_LEFT_1, StrId::STR_BAR_LEFT_2,  StrId::STR_BAR_LEFT_3,
                                        StrId::STR_CENTER,     StrId::STR_BAR_RIGHT_1, StrId::STR_BAR_RIGHT_2,
                                        StrId::STR_BAR_RIGHT_3};
inline constexpr StrId ITEM_LABELS[] = {
    StrId::STR_HIDE,
    StrId::STR_CLOCK,
    StrId::STR_BATTERY,
    StrId::STR_CHAPTER_PAGE_COUNT,
    StrId::STR_BOOK_PROGRESS_PERCENTAGE,
    StrId::STR_BAR_BOOK_TITLE,
    StrId::STR_BAR_CHAPTER_TITLE,
    StrId::STR_BAR_DATE,
    StrId::STR_BAR_TIME_BOOK,
    StrId::STR_BAR_TIME_SECTION,
#if defined(CROSSPOINT_EXPERIMENTAL_CHAPTER_TIME)
    StrId::STR_BAR_TIME_CHAPTER,
#endif
    StrId::STR_BAR_CHAPTER_PERCENT,
    StrId::STR_STABLE_PAGE_NUMBERS,
};
static_assert(std::size(ITEM_LABELS) == static_cast<size_t>(ReaderBarItem::Count));
inline constexpr StrId XTC_LABELS[] = {StrId::STR_HIDE, StrId::STR_BOTTOM, StrId::STR_TOP, StrId::STR_BOTH};
inline constexpr StrId SIZE_LABELS[] = {StrId::STR_SMALL, StrId::STR_MEDIUM, StrId::STR_LARGE};
inline constexpr StrId PROGRESS_LABELS[] = {StrId::STR_BOOK, StrId::STR_CHAPTER, StrId::STR_HIDE};
inline constexpr StrId THICKNESS_LABELS[] = {StrId::STR_PROGRESS_BAR_THIN, StrId::STR_PROGRESS_BAR_MEDIUM,
                                             StrId::STR_PROGRESS_BAR_THICK};
inline constexpr StrId DECIMAL_LABELS[] = {StrId::STR_BAR_PERCENT_WHOLE, StrId::STR_BAR_PERCENT_ONE,
                                           StrId::STR_BAR_PERCENT_TWO};
inline constexpr StrId BATTERY_LABELS[] = {StrId::STR_BAR_BATTERY_GLOBAL, StrId::STR_BAR_BATTERY_ICON_PERCENT,
                                           StrId::STR_BAR_BATTERY_ICON_ONLY, StrId::STR_BAR_BATTERY_PERCENT_ONLY};
}  // namespace readerbarlabels

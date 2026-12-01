#pragma once
struct SdCardFontRegistry {
  static constexpr const char* FONTS_DIR_VISIBLE = "/fonts";
};
struct TestSdCardFontSystem {
  unsigned dirtyMarks = 0;
  void markRegistryDirty() { ++dirtyMarks; }
};
inline TestSdCardFontSystem sdFontSystem;

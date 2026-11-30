set(font_sdk ${REPO_ROOT}/freeink-sdk/libs/font/FreeInkFont)
file(GLOB freetype_modules CONFIGURE_DEPENDS ${font_sdk}/src/freetype/ft_*.c)
add_executable(VectorFontRecoveryTest
  VectorFontRecoveryTest.cpp
  ${REPO_ROOT}/lib/EpdFont/TtfEpdFont.cpp
  ${REPO_ROOT}/lib/EpdFont/EpdFontFamily.cpp
  ${REPO_ROOT}/lib/EpdFont/EpdFont.cpp
  ${REPO_ROOT}/lib/Utf8/Utf8.cpp
  ${font_sdk}/src/FtFont.cpp
  ${font_sdk}/src/FontAlloc.c
  ${font_sdk}/src/Gsub.cpp
  ${font_sdk}/src/Gpos.cpp
  ${freetype_modules}
)
target_include_directories(VectorFontRecoveryTest PRIVATE
  stubs ${REPO_ROOT}/lib/EpdFont ${REPO_ROOT}/lib/Utf8
  ${font_sdk}/include ${font_sdk}/third_party/freetype/include
  ../chapter_html_slim_parser/stubs
)
target_compile_definitions(VectorFontRecoveryTest PRIVATE BOARD_HAS_PSRAM=1 FREEINK_FONT_ENABLE_AUTOHINT=1 FREEINK_FONT_ENABLE_CFF=1
  FONT_FIXTURE="${REPO_ROOT}/lib/EpdFont/builtinFonts/source/NotoSans/NotoSans-Regular.ttf"
  OTF_FIXTURE="${REPO_ROOT}/lib/EpdFont/builtinFonts/source/OpenDyslexic/OpenDyslexic-Regular.otf")
target_link_libraries(VectorFontRecoveryTest PRIVATE GTest::gtest_main)
gtest_discover_tests(VectorFontRecoveryTest)

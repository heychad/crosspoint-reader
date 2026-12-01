add_executable(ReferencePageMapTest
  ReferencePageMapTest.cpp
  ${REPO_ROOT}/lib/Epub/Epub/ReferencePageMap.cpp
  ${REPO_ROOT}/freeink-sdk/libs/network/JsonSax/src/StreamingJsonParser.cpp
)
target_include_directories(ReferencePageMapTest PRIVATE
  stubs
  ${REPO_ROOT}/src/activities/reader
  ${REPO_ROOT}/test/chapter_html_slim_parser/stubs
  ${REPO_ROOT}/lib/Epub
  ${REPO_ROOT}/freeink-sdk/libs/network/JsonSax/include
)
target_link_libraries(ReferencePageMapTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(ReferencePageMapTest)

find_program(OPTIMIZER_TEST_BROWSER NAMES chromium chromium-browser google-chrome "Google Chrome"
  PATHS "/Applications/Google Chrome.app/Contents/MacOS")
if(OPTIMIZER_TEST_BROWSER)
  add_test(NAME EpubOptimizerReferencePages
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_optimizer_browser.py "${OPTIMIZER_TEST_BROWSER}"
            --reader $<TARGET_FILE:OptimizerImageTest> --positions $<TARGET_FILE:SplitChapterPositionsTest>)
endif()

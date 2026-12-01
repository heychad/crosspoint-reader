add_executable(SplitChapterPositionsTest
  SplitChapterPositionsTest.cpp
  ${REPO_ROOT}/lib/KOReaderSync/SplitChapterPositions.cpp
  ${REPO_ROOT}/lib/hal/HalMemory.cpp)
target_include_directories(SplitChapterPositionsTest PRIVATE stubs
  ${REPO_ROOT}/test/koreader_xpath_resolver/stubs ${REPO_ROOT}/test/zip_file/stubs
  ${REPO_ROOT}/lib/Serialization ${REPO_ROOT}/lib/KOReaderSync ${REPO_ROOT}/lib/hal
  ${REPO_ROOT}/lib/Txt ${REPO_ROOT}/lib/Epub ${personal_release_json_source}/src)
target_compile_options(SplitChapterPositionsTest PRIVATE -UNDEBUG)
add_test(NAME KOReaderSplitPositions COMMAND SplitChapterPositionsTest)

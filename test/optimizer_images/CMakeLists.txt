add_executable(OptimizerImageTest
  OptimizerImageTest.cpp
  ${REPO_ROOT}/lib/Epub/Epub/image/OptimizerImages.cpp
  ${REPO_ROOT}/lib/Epub/Epub/image/PxcV2.cpp
  ${REPO_ROOT}/lib/ZipFile/ZipFile.cpp
  ${REPO_ROOT}/lib/InflateReader/InflateReader.cpp
  ${REPO_ROOT}/lib/uzlib/src/tinflate.c
  ${REPO_ROOT}/lib/miniz/src/InflateStream.cpp
  ${REPO_ROOT}/lib/miniz/src/miniz_impl.c
  ${REPO_ROOT}/lib/Memory/BuildScratch.cpp
  ${REPO_ROOT}/lib/hal/HalMemory.cpp)
target_include_directories(OptimizerImageTest PRIVATE stubs ${personal_release_json_source}/src
  ${REPO_ROOT}/lib/ZipFile ${REPO_ROOT}/lib/InflateReader ${REPO_ROOT}/lib/uzlib/src
  ${REPO_ROOT}/lib/Memory ${REPO_ROOT}/lib/Txt ${REPO_ROOT}/test/book_reading_stats_atomic/stubs
  ${REPO_ROOT}/test/zip_file/stubs ${REPO_ROOT}/lib/hal ${REPO_ROOT}/lib/Serialization ${REPO_ROOT}/lib/miniz/src)
target_compile_options(OptimizerImageTest PRIVATE -UNDEBUG)
add_test(NAME OptimizerImageRecovery COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_recovery.py $<TARGET_FILE:OptimizerImageTest>)

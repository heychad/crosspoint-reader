cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(usb_serial LANGUAGES CXX)
  include(FetchContent)
  FetchContent_Declare(ArduinoJson GIT_REPOSITORY https://github.com/bblanchon/ArduinoJson.git GIT_TAG v7.4.2 GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(ArduinoJson)
  enable_testing()
endif()
FetchContent_GetProperties(ArduinoJson SOURCE_DIR json_source)
set(reader_root "${CMAKE_CURRENT_SOURCE_DIR}/../..")
find_package(ZLIB REQUIRED)
add_executable(UsbSerialBrowserTest BrowserTest.cpp
  ${reader_root}/src/network/UsbSerialCommands.cpp ${reader_root}/src/network/UsbSerialBrowser.cpp
  ${reader_root}/src/network/UsbProgressBooks.cpp ${reader_root}/src/network/UsbProgressExport.cpp ProgressExportTest.cpp
  ${reader_root}/lib/KOReaderSync/KOReaderDocumentId.cpp
  ${reader_root}/src/activities/reader/EpubSavedPosition.cpp ${reader_root}/src/activities/reader/ProgressFile.cpp
  ${reader_root}/src/network/UsbSerialUpload.cpp ${reader_root}/src/network/UsbReplacement.cpp)
target_link_libraries(UsbSerialBrowserTest PRIVATE ZLIB::ZLIB)
target_compile_features(UsbSerialBrowserTest PRIVATE cxx_std_20)
target_compile_definitions(UsbSerialBrowserTest PRIVATE FREEINK_DEVICE_X4PRO=1 CROSSPOINT_VERSION="test-x4pro")
target_compile_options(UsbSerialBrowserTest PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(UsbSerialBrowserTest PRIVATE stubs ${reader_root}/src/network ${reader_root}/src
  ${reader_root}/lib/Logging ${reader_root}/lib/Epub ${reader_root}/lib/FsHelpers ${reader_root}/lib/Memory ${reader_root}/lib/hal)
# Exercise the wire protocol with the production JSON and saved-position codecs.
set(progress_stubs "${CMAKE_CURRENT_BINARY_DIR}/progress-stubs")
file(MAKE_DIRECTORY "${progress_stubs}")
foreach(header Epub FsHelpers KOReaderCredentialStore ProgressMapper SplitChapterPositions Utf8 esp_mac)
  file(WRITE "${progress_stubs}/${header}.h" "#include <ProgressFixtures.h>\n")
endforeach()
target_include_directories(UsbSerialBrowserTest BEFORE PRIVATE "${progress_stubs}" "${json_source}/src" ${reader_root}/lib/KOReaderSync ${reader_root}/lib/Serialization)
add_test(NAME UsbSerialBrowser COMMAND UsbSerialBrowserTest)

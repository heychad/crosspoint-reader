cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(usb_serial LANGUAGES CXX)
  enable_testing()
endif()
set(reader_root "${CMAKE_CURRENT_SOURCE_DIR}/../..")
find_package(ZLIB REQUIRED)
add_executable(UsbSerialBrowserTest BrowserTest.cpp
  ${reader_root}/src/network/UsbSerialCommands.cpp ${reader_root}/src/network/UsbSerialBrowser.cpp
  ${reader_root}/src/network/UsbSerialUpload.cpp ${reader_root}/src/network/UsbReplacement.cpp)
target_link_libraries(UsbSerialBrowserTest PRIVATE ZLIB::ZLIB)
target_compile_features(UsbSerialBrowserTest PRIVATE cxx_std_20)
target_compile_definitions(UsbSerialBrowserTest PRIVATE FREEINK_DEVICE_X4PRO=1 CROSSPOINT_VERSION="test-x4pro")
target_compile_options(UsbSerialBrowserTest PRIVATE -UNDEBUG -Wall -Wextra -Werror)
target_include_directories(UsbSerialBrowserTest PRIVATE stubs ${reader_root}/src/network ${reader_root}/src
  ${reader_root}/lib/Logging ${reader_root}/lib/FsHelpers ${reader_root}/lib/Memory ${reader_root}/lib/hal)
add_test(NAME UsbSerialBrowser COMMAND UsbSerialBrowserTest)

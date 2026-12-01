cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(language_cache_tests LANGUAGES CXX)
  set(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
  enable_testing()
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_library(LanguageCacheHost STATIC ${REPO_ROOT}/lib/LanguageCache/LanguageCache.cpp)
target_compile_features(LanguageCacheHost PUBLIC cxx_std_20)
target_compile_options(LanguageCacheHost PRIVATE -Wall -Wextra -Werror -fno-exceptions)
target_include_directories(LanguageCacheHost PUBLIC ${REPO_ROOT}/lib/LanguageCache ${REPO_ROOT}/lib/Memory)
add_executable(LanguageCacheTest LanguageCacheTest.cpp)
target_link_libraries(LanguageCacheTest PRIVATE LanguageCacheHost)
add_test(NAME LanguageCacheTest COMMAND LanguageCacheTest)

set(schema_dir "${CMAKE_CURRENT_BINARY_DIR}/schema")
file(MAKE_DIRECTORY "${schema_dir}")
file(GLOB translations CONFIGURE_DEPENDS ${REPO_ROOT}/lib/I18n/translations/*.yaml)
file(GLOB_RECURSE usage CONFIGURE_DEPENDS ${REPO_ROOT}/src/*.cpp ${REPO_ROOT}/src/*.h
  ${REPO_ROOT}/src/*.c ${REPO_ROOT}/lib/*.cpp ${REPO_ROOT}/lib/*.h ${REPO_ROOT}/lib/*.c)
list(FILTER usage EXCLUDE REGEX "I18n(Keys|Strings|PackSchema)\\.(cpp|h)$")
add_custom_command(OUTPUT ${schema_dir}/I18nPackSchema.h ${schema_dir}/I18nKeys.h
  ${schema_dir}/I18nStrings.h ${schema_dir}/I18nStrings.cpp
  COMMAND ${Python3_EXECUTABLE} ${REPO_ROOT}/scripts/gen_i18n.py
    ${REPO_ROOT}/lib/I18n/translations ${schema_dir} --strip-unused --builtin-langs EN
    --src-dirs ${REPO_ROOT}/src ${REPO_ROOT}/lib
  DEPENDS ${translations} ${usage} ${REPO_ROOT}/scripts/gen_i18n.py VERBATIM)
add_executable(LanguagePackCheck LanguagePackCheck.cpp ${schema_dir}/I18nStrings.cpp)
target_include_directories(LanguagePackCheck PRIVATE ${schema_dir})
target_link_libraries(LanguagePackCheck PRIVATE LanguageCacheHost)
add_test(NAME LanguagePackExport COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/pack_export_test.py
  ${REPO_ROOT} $<TARGET_FILE:LanguagePackCheck>)

add_executable(UiLanguageRuntimeTest UiLanguageRuntimeTest.cpp ${schema_dir}/I18nStrings.cpp
  ${REPO_ROOT}/src/UiLanguagePacks.cpp ${REPO_ROOT}/lib/I18n/I18n.cpp
  ${REPO_ROOT}/lib/AssetCacheStorage/AssetCacheStorage.cpp ${REPO_ROOT}/lib/HalFlashPartition/HalFlashPartition.cpp)
target_compile_definitions(UiLanguageRuntimeTest PRIVATE SIMULATOR)
target_include_directories(UiLanguageRuntimeTest PRIVATE ${schema_dir} ${REPO_ROOT}/src ${REPO_ROOT}/lib/I18n
  ${REPO_ROOT}/lib/AssetCacheStorage ${REPO_ROOT}/lib/HalFlashPartition
  ${REPO_ROOT}/test/asset_cache_storage/stubs ${REPO_ROOT}/test/zip_file/stubs)
target_link_libraries(UiLanguageRuntimeTest PRIVATE LanguageCacheHost)
add_test(NAME UiLanguageRuntime COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/runtime_test.py
  $<TARGET_FILE:UiLanguageRuntimeTest>)
add_test(NAME UiLanguageChoice COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/settings_choice_test.py
  ${REPO_ROOT} $<TARGET_FILE:LanguageCacheHost> ${CMAKE_CXX_COMPILER})

add_executable(LanguageCatalogCheck LanguageCatalogCheck.cpp ${REPO_ROOT}/lib/AssetCatalog/AssetCatalog.cpp
  ${REPO_ROOT}/lib/AssetCompanionIndex/AssetCompanionIndex.cpp)
target_include_directories(LanguageCatalogCheck PRIVATE ${REPO_ROOT}/lib/AssetCatalog ${REPO_ROOT}/lib/AssetCompanionIndex)
add_test(NAME LanguageDownloadCatalog COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/catalog_test.py
  ${REPO_ROOT} $<TARGET_FILE:LanguageCatalogCheck> $<TARGET_FILE:LanguagePackCheck>)

add_executable(AssetTransportCheck AssetTransportCheck.cpp AssetPackStoreCheck.cpp
  ${REPO_ROOT}/src/network/AssetPackStore.cpp ${schema_dir}/I18nStrings.cpp
  ${REPO_ROOT}/src/network/AssetCatalogTransport.cpp ${REPO_ROOT}/lib/AssetCatalog/AssetCatalog.cpp
  ${REPO_ROOT}/lib/AssetCompanionIndex/AssetCompanionIndex.cpp)
target_compile_features(AssetTransportCheck PRIVATE cxx_std_20)
target_compile_options(AssetTransportCheck PRIVATE -UNDEBUG -Wno-deprecated-declarations)
target_include_directories(AssetTransportCheck PRIVATE ${schema_dir} ${REPO_ROOT}/test/personal_update/stubs
  ${REPO_ROOT}/test/asset_cache_storage/stubs
  ${REPO_ROOT}/lib/LanguageCache ${REPO_ROOT}/lib/Memory ${REPO_ROOT}/lib/AssetCatalog ${REPO_ROOT}/lib/AssetCompanionIndex ${REPO_ROOT}/src/network)
if(NOT APPLE)
  find_package(OpenSSL REQUIRED)
  target_link_libraries(AssetTransportCheck PRIVATE OpenSSL::Crypto)
endif()
add_test(NAME AssetCatalogTransport COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/transport_test.py
  ${REPO_ROOT} $<TARGET_FILE:AssetTransportCheck>)

add_test(NAME AssetPackStore COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/store_test.py
  ${REPO_ROOT} $<TARGET_FILE:AssetTransportCheck>)
add_test(NAME MenuPackPublication COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/publish_test.py)

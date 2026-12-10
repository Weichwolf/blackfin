# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.25)
project(blackfin VERSION 0.1.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
option(BLACKFIN_BUILD_TESTING "Build Blackfin decoder tests" ${PROJECT_IS_TOP_LEVEL})
option(BLACKFIN_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_library(blackfin_core STATIC src/decode.cpp)
add_library(blackfin::core ALIAS blackfin_core)
set_target_properties(blackfin_core PROPERTIES EXPORT_NAME core CXX_EXTENSIONS OFF)
target_compile_features(blackfin_core PUBLIC cxx_std_23)
target_include_directories(blackfin_core PUBLIC
  "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
  "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_compile_options(blackfin_core PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Werror)
if(BLACKFIN_SANITIZERS)
  target_compile_options(blackfin_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all)
  target_link_options(blackfin_core INTERFACE -fsanitize=address,undefined)
endif()

set(package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/blackfin")
configure_package_config_file(cmake/blackfinConfig.cmake.in
  "${CMAKE_CURRENT_BINARY_DIR}/blackfinConfig.cmake" INSTALL_DESTINATION "${package_dir}")
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/blackfinConfigVersion.cmake"
  COMPATIBILITY SameMajorVersion)
install(TARGETS blackfin_core EXPORT blackfinTargets ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
install(FILES include/blackfin/decode.hpp DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/blackfin")
install(FILES LICENSE THIRD_PARTY.txt DESTINATION "${CMAKE_INSTALL_DATADIR}/blackfin")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/blackfinConfig.cmake"
  "${CMAKE_CURRENT_BINARY_DIR}/blackfinConfigVersion.cmake" DESTINATION "${package_dir}")
install(EXPORT blackfinTargets NAMESPACE blackfin:: DESTINATION "${package_dir}")

if(BLACKFIN_BUILD_TESTING)
  enable_testing()
  add_executable(blackfin_decode_test test/isa/decode.cpp)
  set_target_properties(blackfin_decode_test PROPERTIES CXX_EXTENSIONS OFF)
  target_link_libraries(blackfin_decode_test PRIVATE blackfin::core)
  target_compile_options(blackfin_decode_test PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Werror)
  add_test(NAME isa.decode COMMAND blackfin_decode_test)
endif()

# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.25)
project(blackfin VERSION 0.1.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
find_package(LLVM 19.1 CONFIG REQUIRED)
if(NOT LLVM_VERSION_MAJOR EQUAL 19)
  message(FATAL_ERROR "Blackfin requires LLVM 19")
endif()
option(BLACKFIN_BUILD_TESTING "Build Blackfin instruction tests" ${PROJECT_IS_TOP_LEVEL})
option(BLACKFIN_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

file(GLOB_RECURSE blackfin_compiler_inputs CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp")
list(APPEND blackfin_compiler_inputs "${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt")
set(blackfin_source_hashes "")
foreach(input IN LISTS blackfin_compiler_inputs)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}")
  file(SHA256 "${input}" input_hash)
  string(APPEND blackfin_source_hashes "${input_hash}")
endforeach()
string(SHA256 BLACKFIN_SOURCE_ID "${blackfin_source_hashes}")
configure_file(src/jit/llvm/identity.hpp.in generated/identity.hpp @ONLY)

add_library(blackfin_core STATIC
  src/core.cpp
  src/core_timer.cpp
  src/decode.cpp
  src/memory.cpp
  src/runtime.cpp
  src/jit/llvm/artifact.cpp
  src/jit/llvm/prepare.cpp)
add_library(blackfin::core ALIAS blackfin_core)
set_target_properties(blackfin_core PROPERTIES EXPORT_NAME core CXX_EXTENSIONS OFF)
target_compile_features(blackfin_core PUBLIC cxx_std_23)
target_include_directories(blackfin_core PUBLIC
  "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
  "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_include_directories(blackfin_core PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_include_directories(blackfin_core SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS})
llvm_map_components_to_libnames(blackfin_llvm Core OrcJIT Passes native nativecodegen)
target_link_libraries(blackfin_core PRIVATE ${blackfin_llvm})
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
install(FILES include/blackfin/core.hpp include/blackfin/memory.hpp
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/blackfin")
install(FILES LICENSE THIRD_PARTY.txt DESTINATION "${CMAKE_INSTALL_DATADIR}/blackfin")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/blackfinConfig.cmake"
  "${CMAKE_CURRENT_BINARY_DIR}/blackfinConfigVersion.cmake" DESTINATION "${package_dir}")
install(EXPORT blackfinTargets NAMESPACE blackfin:: DESTINATION "${package_dir}")

if(BLACKFIN_BUILD_TESTING)
  find_package(Threads REQUIRED)
  enable_testing()
  foreach(suite IN ITEMS decode execution flow events memory alu core bundle dag cycles core_timer accumulator)
    add_executable(blackfin_${suite}_test test/isa/${suite}.cpp)
    set_target_properties(blackfin_${suite}_test PROPERTIES CXX_EXTENSIONS OFF)
    target_include_directories(blackfin_${suite}_test PRIVATE src)
    target_link_libraries(blackfin_${suite}_test PRIVATE blackfin::core)
    target_compile_options(blackfin_${suite}_test PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Werror)
    add_test(NAME isa.${suite} COMMAND blackfin_${suite}_test)
  endforeach()
  target_link_libraries(blackfin_core_test PRIVATE Threads::Threads)
  add_subdirectory(test/bench)
  set_tests_properties(isa.flow isa.events isa.memory isa.alu isa.core isa.bundle isa.dag isa.cycles isa.core_timer isa.accumulator
                       PROPERTIES TIMEOUT 10)
endif()

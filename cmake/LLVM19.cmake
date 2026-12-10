# SPDX-License-Identifier: GPL-3.0-only
find_program(SR18_CLANGXX NAMES clang++-19 clang++
  HINTS /opt/homebrew/opt/llvm@19/bin /usr/local/opt/llvm@19/bin REQUIRED)
execute_process(COMMAND "${SR18_CLANGXX}" --version
  OUTPUT_VARIABLE compiler_version COMMAND_ERROR_IS_FATAL ANY)
if(NOT compiler_version MATCHES "clang version 19\\.")
  message(FATAL_ERROR "The strict and release presets require Clang 19")
endif()
set(CMAKE_CXX_COMPILER "${SR18_CLANGXX}" CACHE FILEPATH "Clang 19 C++ compiler")

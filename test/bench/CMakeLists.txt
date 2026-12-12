# SPDX-License-Identifier: GPL-3.0-only
add_executable(blackfin-kernels kernels.cpp fixture.cpp measurement.cpp reference.cpp)
set_target_properties(blackfin-kernels PROPERTIES CXX_EXTENSIONS OFF INTERPROCEDURAL_OPTIMIZATION OFF)
target_link_libraries(blackfin-kernels PRIVATE blackfin::core)
target_include_directories(blackfin-kernels SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS})
target_compile_options(blackfin-kernels PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Werror)
if(BLACKFIN_SANITIZERS)
  target_compile_options(blackfin-kernels PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer
    -fno-sanitize-recover=all)
endif()
add_test(NAME bench.kernels COMMAND blackfin-kernels --check)
add_test(NAME bench.cycles COMMAND blackfin-kernels --check --ccen)
set_tests_properties(bench.kernels bench.cycles PROPERTIES TIMEOUT 60)

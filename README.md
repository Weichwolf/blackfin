# blackfin

Independent Blackfin core, initially targeting the Analog Devices ADSP-BF531.
The project follows the standalone core layout used by Blofeld and Lead A1.
The library decodes scalar instructions and selected parallel DSP bundles and prepares guest
instruction ranges as host-native code. [Architecture](doc/architecture.md) · [ISA coverage](doc/isa-coverage.md) ·
[Objective](OBJECTIVE.md) · [License](LICENSE)

Build and run the tests with Clang 19, the LLVM 19.1 development package, CMake 3.25 and Ninja.

```sh
cmake --preset strict
cmake --build --preset strict
ctest --preset strict
```

Run the [six BF531 benchmark kernels](test/bench/README.md) to compare warmed
native throughput, preparation time and complete checked output. The
[benchmark baseline](doc/benchmarks.md) records the measurements and host setup.

The library target is `blackfin::core` in a source checkout or after installation
with CMake. Its public headers are `blackfin/core.hpp` and `blackfin/memory.hpp`.
Native execution was tested on Linux x86-64. macOS ARM64 is a target platform.
See [reference sources](doc/references.md) for the manuals and the independent
assembler used to verify the instruction encodings.
Independent C++23 and LLVM 19 core for Analog Devices Blackfin

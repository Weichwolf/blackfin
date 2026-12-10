# blackfin

Independent Blackfin core, initially targeting the Analog Devices ADSP-BF531.
The project follows the standalone library layout of `sharc` and `dsp56300`.
The first library increment decodes scalar control instructions and immediate
register loads. [Architecture](doc/architecture.md) · [ISA coverage](doc/isa-coverage.md) ·
[Objective](OBJECTIVE.md) · [License](LICENSE)

Build and run the decoder tests with Clang 19, CMake 3.25 and Ninja.

```sh
cmake --preset strict
cmake --build --preset strict
ctest --preset strict
```

The library target is `blackfin::core` in a source checkout or after installation
with CMake. The native execution target is LLVM 19 preparation for Linux x86-64
and macOS ARM64. See [reference sources](doc/references.md) for the manuals and
the independent assembler used to verify the first instruction encodings.
Independent C++23 and LLVM 19 core for Analog Devices Blackfin

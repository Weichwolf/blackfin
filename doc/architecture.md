# Architecture

| Path | Responsibility |
| --- | --- |
| `include/blackfin/` | Public types and decoder API for the processor library. |
| `src/` | Instruction decoding, with architectural state and LLVM preparation added as their contracts are established. |
| `test/isa/` | Standalone instruction cases and independent encoding fixtures. |

Blackfin instructions use little-endian 16-bit halfwords. Supported decodes
report the operation, its operands and the number of bytes consumed. The decoder
distinguishes short input, reserved modes in supported families and unsupported
instructions. Instruction execution and memory access will have separate contracts.

The planned ownership follows the neighboring core libraries. The core owns
architectural registers, execution state and exception semantics. The consumer
supplies code, memory and I/O bindings. ELF, loader streams and instrument-specific
boot media remain out of the instruction decoder.

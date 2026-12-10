# Architecture

| Path | Responsibility |
| --- | --- |
| `include/blackfin/` | Public decoder, register state, bus and native block APIs. |
| `src/` | Instruction decoding and LLVM native code preparation. |
| `test/isa/` | Standalone instruction cases and independent encoding fixtures. |

Blackfin instructions use little-endian 16-bit halfwords. Supported decodes
report the operation, its operands and the number of bytes consumed. The decoder
distinguishes short input, reserved modes in supported families and unsupported
instructions.

`PreparedBlock::prepare` lowers one linear region to LLVM IR, emits a relocatable
host object, links it with ORC and resolves its entry point. `run` calls the
resolved entry directly. The consumer supplies the register state and an optional
bus callback. Stores check alignment before calling the bus. A rejected bus call
or unaligned store leaves the PC at the faulting instruction. The consumer must
supply a region free of active hardware loop endpoints. [LLVM ORCv2](https://releases.llvm.org/19.1.0/docs/ORCv2.html)

The planned ownership follows the neighboring core libraries. The core owns
architectural registers, execution state and exception semantics. The consumer
supplies code, memory and I/O bindings. ELF, loader streams and instrument-specific
boot media remain out of the instruction decoder.

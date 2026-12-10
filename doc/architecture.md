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

`PreparedBlock::prepare` lowers a contiguous instruction range to LLVM IR, emits
a relocatable host object, links it with ORC and resolves its entry point. `run`
starts at the range's first instruction. It keeps fallthrough, calls, returns and
loopback within the prepared code whenever the next PC matches a prepared
instruction. When execution leaves the range, `run` returns the next guest PC in
the state. The consumer supplies the register state and an optional bus callback.
Stores check alignment before calling the bus. A rejected bus call or alignment
fault leaves the PC at the faulting instruction. [LLVM ORCv2](https://releases.llvm.org/19.1.0/docs/ORCv2.html)

Both hardware loop register sets remain live across region boundaries. If they
share a bottom instruction, loop 1 has priority while it repeats. A call at a loop
bottom saves the effective continuation in `RETS`. [Blackfin hardware reference, loops and sequencing](https://www.analog.com/media/en/dsp-documentation/processor-manuals/ADSP-BF533_hwr_rev3.6.pdf#page=168)

The planned ownership follows the neighboring core libraries. The core owns
architectural registers, execution state and exception semantics. The consumer
supplies code, memory and I/O bindings. ELF, loader streams and instrument-specific
boot media remain out of the instruction decoder.

# Architecture

| Path | Responsibility |
| --- | --- |
| `include/blackfin/` | Public decoder, register state, bus and native block APIs. |
| `src/` | Instruction decoding, LLVM native code preparation and the core event controller. |
| `test/isa/` | Standalone instruction cases and independent encoding fixtures. |

Blackfin instructions use little-endian 16-bit halfwords. Supported decodes
report the operation, its operands and the number of bytes consumed. The decoder
distinguishes short input, reserved modes in supported families and unsupported
instructions.

Scalar data arithmetic, logical operations and shifts update the applicable
`ASTAT` flags, including the carry and overflow copies. The halfword ALU
preserves the destination's other half and applies optional signed saturation.
Conditional moves and bit tests use the same `ASTAT.CC` bit as conditional
branches. Pointer arithmetic and scalar multiply preserve `ASTAT`.

`PreparedBlock::prepare` lowers a contiguous instruction range to LLVM IR, emits
a relocatable host object, links it with ORC and resolves its entry point. `run`
starts at the range's first instruction. It keeps fallthrough, calls, returns and
loopback within the prepared code whenever the next PC matches a prepared
instruction. When execution leaves the range, `run` returns the next guest PC in
the state. The consumer supplies the register state and callbacks for memory
reads, writes and synchronization. Each load or store callback transfers one
guest value of the requested width. Loads and stores check alignment before
calling the bus. A rejected scalar read leaves its destination and post-update
pointer unchanged. A rejected bus call or alignment fault leaves the PC at the
faulting instruction. `SSYNC` uses the system synchronization callback. `IDLE`
returns `Stop::idle` with the continuation PC so the consumer can advance the
modeled devices to a wakeup before running that continuation. [LLVM ORCv2](https://releases.llvm.org/19.1.0/docs/ORCv2.html)

Both hardware loop register sets remain live across region boundaries. If they
share a bottom instruction, loop 1 has priority while it repeats. A call at a loop
bottom saves the effective continuation in `RETS`. [Blackfin hardware reference, loops and sequencing](https://www.analog.com/media/en/dsp-documentation/processor-manuals/ADSP-BF533_hwr_rev3.6.pdf#page=168)

`State` starts in the reset handler, with the reset event and the global
interrupt mask set. The core owns the event vector window and handles access to
`EVT_OVERRIDE`, `IMASK`, `IPEND` (read-only) and `ILAT` internally. It services
pending events 6–15 at the start of `run` and after instructions that can change
interrupt eligibility or invoke the bus. Consumers can latch an event in
`State::events.latched` before entering prepared code or from a synchronous bus
callback. `RTI` and interrupt entry switch the user and supervisor stack aliases
on mode changes. A successful `RETI` push unmasks interrupts after the store.
A protected instruction attempted without supervisor access returns
`Stop::illegal_supervisor_resource` at its own PC. [Blackfin hardware reference, operating modes and event handling](https://www.analog.com/media/en/dsp-documentation/processor-manuals/ADSP-BF533_hwr_rev3.6.pdf)

The planned ownership follows the neighboring core libraries. The core owns
architectural registers, execution state and exception semantics. The consumer
supplies code, memory and I/O bindings. ELF, loader streams and instrument-specific
boot media remain out of the instruction decoder.

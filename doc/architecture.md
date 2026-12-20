# Architecture

| Path | Responsibility |
| --- | --- |
| `include/blackfin/core.hpp` | Public execution, CPU state, snapshots and native images. |
| `include/blackfin/memory.hpp` | Public borrowed RAM windows and device callbacks. |
| `src/core.cpp`, `src/memory.cpp` | Image installation, execution ownership and memory access. |
| `src/decode.cpp`, `src/runtime.cpp` | Instruction decoding and the core event controller. |
| `src/jit/llvm/` | Internal LLVM lowering, native object emission and linking. |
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

The pointer and DAG `BREV` forms add 32-bit addresses with carry from
the most significant bit toward the least significant bit. The DAG form
bypasses circular addressing for that instruction. A parallel transfer
that reads the same index uses its value before the increment.
[Analog Devices parallel-issue examples](https://ez.analog.com/cfs-file/__key/telligent-evolution-components-attachments/00-418-01-00-00-14-47-47/1_5F00_BlackfinProgrammingSkills_5F00_L2.pdf#page=84)

Standalone index updates can subtract the contents of a modify register
or add or subtract two or four bytes. These forms use the usual circular
addressing calculation and preserve `ASTAT`. The index write can also
retire in the first 16-bit slot of a parallel instruction.
[Blackfin Processor Programming Reference, automatic circular addressing](https://www.analog.com/media/en/dsp-documentation/processor-manuals/Blackfin_pgr_rev2.2.pdf#page=57)

`Core::compile` takes a `CodeImage` with one or more variants. It lowers the
instruction spans to LLVM IR, emits relocatable host objects and links them with
ORC. `Core::install` selects a prepared variant. Read the compilation metadata
from `NativeImage::report()`. A core can use a shared native image with its own
CPU state and memory. The basic-block compile option supports incremental
instruction probing of machine images. The extended-block option follows
conditional fallthrough and scans toward forward conditional targets across
intervening transfers. The instruction count and optional stop address bound
the scan. Consumers must keep the prepared instruction bytes valid while the
core runs them.

Before object emission, the compiler runs LLVM early common subexpression
elimination with MemorySSA, instruction combining, dead store elimination
and control-flow simplification. Each compilation owns its analysis
managers. The runtime can observe intermediate register writes and change
mapped RAM through I/O callbacks. The optimizer must preserve these effects.
The [benchmark comparison](benchmarks.md#llvm-optimization-before-object-emission)
covers preparation cost and warmed execution.

Set `CompileOptions::retain_artifact` to capture the relocatable host objects
from compilation. `NativeImage::artifact()` borrows the encoded artifact from
the image. A consumer can copy those bytes to storage and pass them to
`Core::load` with the same code image and code-selection options. Loading checks
the compiler source digest, LLVM version, CPU features, target layout, guest bytes
and artifact digest. It rebuilds the decoded entry index and links the stored
objects without emitting LLVM IR or machine code again. Load artifacts emitted
by `Core::compile` from storage the consumer controls.

`Core::run` executes up to the requested instruction count and dispatches among
the installed spans. `Core::run_until` also accepts an absolute nominal cycle
deadline. It yields after the entire instruction that reaches or crosses that
cycle. A call whose deadline is already due retires zero instructions.
An uncovered destination returns as a transfer with its next guest PC.
Each prepared span indexes decoded instruction starts by halfword.
`NativeImage::accepts_entry` queries this index for a variant and address,
including instruction starts inside a span. It returns false for an empty
image, an unknown variant, a gap or a partial instruction. Use
`prepared_span_size` at the original span start to determine which bytes
the consumer must keep valid when entering at an interior PC.

An aligned
PC inside an extended block that misses this index is also uncovered, so a
consumer can prepare a block starting there. An unaligned PC inside a span
faults before interrupt service. The other modes also require aligned PCs
inside a span to match its instruction start index.
Native code checks the timer deadline at instruction retirement. Instructions
that can affect interrupt delivery also check `ILAT & IMASK` after their
effects, including interrupts raised by a synchronous I/O callback. The host
checks the timer deadline and unmasked requests on entry to prepared code
and before handing an uncovered destination back to the consumer.
Masked requests remain latched. A timer deadline still triggers service
when its interrupt is masked. An instruction that enables a pending request
checks the updated mask before the next instruction can retire.
For cycle-limited runs, the consumer can supply a `NativeLookup` that returns
an already prepared image and variant for an uncovered destination. The
lookup can check that the image's instruction bytes still match board memory.
The core requires a decoded instruction start at that address and continues
under the same instruction budget and cycle deadline. The dispatcher installs
a valid result and checks the yield flag before entering it in the same
iteration. The lookup retires no guest instructions and consumes no guest
cycles. A yield therefore leaves the selected image installed at its first
unexecuted instruction. Native entry still polls for interrupts. An interrupt
that redirects the PC before lookup restarts dispatch at the vector.
A declined or invalid lookup leaves the transfer for the caller to handle.
If the lookup keeps every returned image handle alive and unchanged until
`run_until` returns, it can set `images_stable_for_run`. The core then borrows
intermediate handles, retains the last selected image at return, and retains
the current image when taking a snapshot during a callback.
Progress counts retired instructions and nominal core cycles.
A native entry takes the state, remaining instruction count, yield flag,
cycle budget and a pointer to its bindings. The bindings carry the runtime
callback and both memory views. Their pointers stay fixed during a native
call. The bus and register values behind those pointers retain their normal
runtime behavior.
Guest PC and nominal cycle progress stay in native locals between
observation points. The core publishes both before runtime calls,
mapped-write callbacks and native exits. Reloading after runtime calls
preserves changes such as interrupt redirection.
A synchronous callback can request a yield after the current instruction.
The core checks the flag before native entry. Instructions that can invoke
the owner poll it after retirement and interrupt service. A guarded memory
access that needs an owner callback takes the scalar path first, so a
successful grouped run can finish without another flag load.
`IDLE` returns a waiting state
with its continuation PC. The board models wakeup before calling
`resume_from_stop`. Snapshots capture CPU state and the selected image, with RAM
under the memory owner's control. [LLVM ORCv2](https://releases.llvm.org/19.1.0/docs/ORCv2.html)

A known branch destination links directly to its decoded native entry. The
retirement step still checks the actual next PC after loop and interrupt effects,
and passes dynamic destinations to the prepared span dispatcher. Hardware loop
retirement checks both bottoms before updating either counter. Shared bottoms
honor loop 1 priority and let loop 0 count when loop 1 finishes.

The LLVM lowering can retire runs of two to eight register instructions
and scalar RAM transfers together, extending to twelve in blocks with
repeated standalone DSP products. A jump, call, RTS or conditional
branch immediately after eight eligible instructions can retire
as the ninth instruction. A forward conditional can also finish a run
at position 10 through 12 if every preceding operation is eligible.
Loop boundaries can still shorten the group. NOPs and immediate loads
into data, pointer and DAG registers
can share a guard with the surrounding operations. Register moves may
also access ASTAT, RETS and either accumulator's word or extension.
The scalar and grouped paths use the same masks and sign extension.
Moves involving loop registers, privileged registers or the cycle
counter still end the run. The native guard checks the instruction
and cycle budgets, the timer deadline and active hardware
loop bottoms. For each loop, the guard first compares the bottom
address with the range requiring scalar retirement. It reads the
counter only for a bottom in that range. An expired loop can retain
its bottom address, so a zero counter continues to the next check.
A run can retire an active loop bottom at its final
instruction if the decoder found that bottom in a loop setup, the run
contains a store or its final instruction is a MAC. Each grouped transfer
checks alignment and the bounds of the eligible RAM windows. A load
can also read a register view until its exclusive deadline, even when
there are no readable RAM windows. A grouped store checks whether the
mapped write needs an observer.
A transfer that needs scalar execution first retires the completed prefix.
The scalar instruction then sees the exact guest PC and cycle count for I/O,
a mapped-write notification or a fault.
The last instruction in a run may be a conditional branch. The guard
allows enough cycles for either outcome, and retirement uses the actual
branch timing and the actual next PC. A jump, call or RTS can also
finish the run. Resolve a register target after the prefix, adding
the transfer PC for PC-relative addressing. If the address is odd,
retire only the prefix and report the fault at the transfer PC. Check
alignment before updating RETS or decrementing a loop counter.
Entry inside the run and a guard that fails both use individual
instruction retirement.

Lowering starts a new run at hardware loop tops and at destinations of
backward conditional branches in the decoded span. A returning iteration
can enter that run directly. Runs end at decoded hardware loop bottoms.
For a straight-line hardware loop, including one with a conditional exit
at its bottom, the native entry can admit several complete turns with one
check of the live loop registers, interrupt state, instruction budget and
cycle deadlines. The allowance reserves any extra cycles for taking the
exit once. A taken exit decrements the loop counter and publishes the
branch destination at its exact cycle. Direct RAM accesses still check
their addresses. Direct cycle-counter moves use the number of cycles
already executed in the grant to compute the low word and the high-word
latch. This path requires the mapped host RAM windows to be disjoint
from the architectural state. An observed or unmapped access retires the completed
turns and preceding instructions before retrying at the exact guest PC.
When the allowance runs out, the ordinary guarded run can execute the
remaining instructions up to the next deadline.

At a decoded bottom, the first matching `LSETUP` predicts the loop
index. If the live bottom matches the PC and its count exceeds one,
loop 1 can repeat immediately. Loop 0 can do so only when `LB1` differs
from the PC. This path decrements just the selected counter and reads
its live top. All other cases use the full loop priority rules.
Both grouped retirement and scalar fallthrough check the actual next
PC against the top from `LSETUP`. Matching PCs take a direct edge.
Changing the loop registers or sharing the bottom can select another
destination, which still goes through normal PC dispatch.

The compiler tracks signed accumulator widths within guarded instruction
runs and within a single loop turn. A bound from a narrow producer can
eliminate a saturation comparison. Direct writes to an accumulator part
and memory stores discard the affected bounds. An interior entry starts
with the architectural 40-bit bounds.

When a hardware loop reads two linear word streams and feeds those
operands to one signed integer MAC, the compiler can reduce 16 complete
turns as a vector. Both spans must be aligned, directly readable and
free of overlapping access observers. The current accumulator must have
enough headroom for the largest possible intermediate sum. After the
reduction the core publishes the last loaded registers, updated pointers,
accumulator and overflow state with the exact instruction and cycle counts.
Other cases execute the ordinary checked loop, including its exact tail
at a deadline. [Blackfin programming reference, multiply accumulators](https://www.analog.com/media/en/dsp-documentation/processor-manuals/Blackfin_pgr_rev2.2.pdf#page=95)

With `CompileOptions::link_spans`, the compiler lowers the disjoint spans
of each variant into one native function. Direct branches between spans
can enter their target directly. Indirect branches use the function's
decoded-PC dispatcher, and targets outside the variant return to the
core's usual transfer path. All spans share the same remaining instruction
budget and cycle deadline. Each variant's linked function is stored as one
native object in its artifact. Consecutive spans with adjacent guest addresses
share instruction-group and hardware-loop analysis. Each span retains its own
decoded entry map and byte range. A consumer that permits writes to executable
guest RAM must request yield before the next instruction when any span in
the active variant is invalidated. The core can index the containing span
by guest halfword address when the secondary spans fit in at most two
64 KiB ranges. Larger or more dispersed layouts use sorted span lookup.
Both lookups use the same decoded instruction-start map.

The guest counter advances on instruction retirement while `SYSCFG.CCEN` is
set. A read of `CYCLES` latches the high word for the next `CYCLES2` read.
Native code keeps nominal progress current and derives the architectural
counter increment from the cycles since it last published the counter.
It publishes before guest counter access, a configuration change, an
observable callback or a native exit. RAM mappings and register views
that alias the architectural state use the scalar bus at the access cycle.
Guest writes to the counter leave `Progress::cycles` independent. Nominal
cycle counts include branch prediction and modeled instruction latency.
Cache and bus stalls, peripheral clock ratios and time spent waiting for an
event require additional timing models. [Blackfin hardware reference, system configuration](https://www.analog.com/media/en/dsp-documentation/processor-manuals/ADSP-BF533_hwr_rev3.6.pdf#page=158)

The core timer exposes supervisor word registers at `0xffe03000`–`0xffe0300c`.
It counts nominal core cycles divided by `TSCALE + 1` independently of
`CYCLES`, and delivers IVTMR through event vector 6 at an instruction boundary.
Snapshots preserve the running deadline and prescaler settings. Registers with
undefined reset values start at zero in the model. A programmed zero count
expires on the next prescaled tick.
[Blackfin hardware reference, core timer](https://www.analog.com/media/en/dsp-documentation/processor-manuals/ADSP-BF533_hwr_rev3.6.pdf#page=663)

`Memory` describes borrowed byte-addressed RAM. The core checks guest alignment
and window permissions before transferring little-endian values of the
requested width. The host backing span can start at any byte. The core
binds its bus callbacks to its memory descriptor at construction. After
`set_memory`, the callbacks access the newly mapped windows. The core dispatches
unmapped addresses to `Io`. Each callback transfers one guest value of the
requested width. A rejected scalar read leaves its destination and
post-update pointer unchanged. A failed access or alignment fault leaves the
PC at the faulting instruction. `CSYNC` and `SSYNC` invoke the synchronization
callback when present. The optional `Io::on_mapped_write` notification runs
after the bytes of a mapped RAM store are committed. A consumer can request
a yield there to revalidate a prepared instruction span that overlaps the
store.
`Io::mapped_write_range` can restrict that callback to stores that overlap a
half-open guest byte range. Both write paths read the current bounds on the
core thread. The range can follow the active prepared span and include the
last byte of the guest address space.

The owner can give a RAM window a live `Ram::access_range` for
`Io::before_mapped_access`. The callback runs before each valid read or write
that overlaps the range, with the core at the instruction's access cycle.
The owner can update backing bytes and range bounds from the callback.
Native instruction groups retire their prefix before retrying a watched
access individually.

The core can lower a load or store to a native memory instruction when its
complete width fits in one of the first three eligible RAM views. The views
select readable and writable regions separately. A single borrowed window or
`Memory::fixed_mapped` supplies stable mapping geometry. The runtime handles
device accesses, later windows and partial overlaps. For stable mappings a
transfer wholly outside the mapped address bounds goes straight to `Io`.
Each native view records an exclusive offset bound for each access width.
One unsigned comparison checks the offset from the start of the view. A
bound of zero rejects a width that cannot fit in that view.

`CompileOptions::use_ram_page_table` selects a RAM view by the high 16
bits of the guest address. Empty pages and pages shared by multiple
eligible views use the ordinary memory bus. Unique pages still check
alignment, access width and observers. Native artifacts include this
option in their fingerprint.

The direct views end below the core MMR range, where the timer and event registers have priority
over RAM. A native store commits the bytes before notifying the owner, who
can request a yield at retirement. Rebinding Memory updates the views used
by existing native code. Alignment, event polling and bus faults use the
same ISA rules across both paths.

The owner can supply `Io::register_reads` for external register reads with
no effects before a known cycle. Each byte, halfword or word entry lends
the value and its exclusive deadline for one address. The core uses the
callback at and after that cycle, including when a grouped instruction
reaches the deadline after retiring its prefix. RAM mappings and core MMRs
take precedence over the external entries.

A supported 8-byte parallel bundle uses the register values from its entry.
Memory callbacks run in slot order. The core commits the bundle's register
writes and advances the PC after both slots succeed, then checks for pending
interrupts. Progress counts one retired instruction per bundle.
A guarded bundle may contain a store as its last memory access.
The decoder rejects two stores. A store followed by a load stays
on the scalar path because a later load miss would replay the store.
For a final store, alignment, mapping and notification checks precede
the write. A failed check retires the earlier instructions and retries
the entire bundle with its original register values.

Both 40-bit accumulators expose their word and eight-bit extension components
in snapshots. Guest moves sign-extend the extension on reads. The unsigned
fractional MAC saturates the stored accumulator separately from its data
register result. Halfword extraction rounds according to `ASTAT.RND_MOD`.
[Blackfin programming reference, rounding and multipliers](https://www.analog.com/media/en/dsp-documentation/processor-manuals/Blackfin_pgr_rev2.2.pdf#page=98)

DAG loads and stores use the current I-register for the transfer. Fixed
post-increments and post-decrements use the transfer width, and M-register
post-modification uses its signed byte displacement. The matching B-register
and L-register define the wrap point and buffer length. L-register zero gives
linear addressing. [Blackfin hardware reference, data address generators](https://www.analog.com/media/en/dsp-documentation/processor-manuals/adsp-bf533_hwr_rev3.6.pdf#page=222)

Both hardware loop register sets remain live across region boundaries. If they
share a bottom instruction, loop 1 has priority while it repeats. A call at a loop
bottom saves the effective continuation in `RETS`. [Blackfin hardware reference, loops and sequencing](https://www.analog.com/media/en/dsp-documentation/processor-manuals/ADSP-BF533_hwr_rev3.6.pdf#page=168)

`State` starts in the reset handler, with the reset event and the global
interrupt mask set. The core owns the event vector window and handles access to
`EVT_OVERRIDE`, `IMASK`, `IPEND` (read-only) and `ILAT` internally. It services
pending events 6–15 when execution starts and after instructions that can change
interrupt eligibility or invoke the bus. An eligible interrupt can redirect
execution to its handler before the interrupted address has prepared code.
Consumers can latch an event in
`Core::latch_interrupt` before entering prepared code or from a synchronous I/O
callback. `RTI` and interrupt entry switch the user and supervisor stack aliases
on mode changes. A successful `RETI` push unmasks interrupts after the store.
A protected instruction attempted without supervisor access returns
`FaultReason::illegal_supervisor_resource` at its own PC. [Blackfin hardware reference, operating modes and event handling](https://www.analog.com/media/en/dsp-documentation/processor-manuals/ADSP-BF533_hwr_rev3.6.pdf)

The ownership follows the neighboring core libraries. The core owns
architectural registers, execution state and exception semantics. The consumer
supplies code, memory and I/O bindings. ELF, loader streams and instrument-specific
boot media remain out of the instruction decoder.

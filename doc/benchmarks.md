# BF531 benchmark baseline

Measured on 2026-12-11 on Linux x86-64 with an Intel Core i5-1135G7 and
Clang/LLVM 19.1.7 at revision `9ea1b7a`. The Release executable ran on logical
CPU 0. The timing and user-mode hardware counters cover three warm executions,
with the median reported. Preparation, memory initialization and output
verification take place outside the timed interval. The ratio to C++ divides
native execution time by the time of the separately compiled Clang O3 reference. The
[workload definitions](../test/bench/README.md) describe the output checks.

| Kernel | Guest instructions | Host instructions / guest | Host cycles / guest | Guest M instructions/s | Native / Clang O3 time | Preparation ms | Artifact reload ms | Native bytes |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| K1 FIR | 54,001,680 | 60.092 | 12.013 | 314.7 | 23.233× | 136.8 | 0.336 | 22,448 |
| K2 biquads | 54,263,818 | 32.758 | 8.442 | 447.5 | 13.980× | 189.7 | 0.287 | 32,472 |
| K3 FFT | 15,867,906 | 42.177 | 9.325 | 405.7 | 7.020× | 139.8 | 0.260 | 26,024 |
| K4 indirect control | 27,262,978 | 27.769 | 6.192 | 611.4 | 43.121× | 152.6 | 0.247 | 26,088 |
| K5 checked copy | 12,587,013 | 99.646 | 27.102 | 138.7 | 334.216× | 24.8 | 0.145 | 6,512 |
| K6 FIR with deadlines and interrupts | 54,054,516 | 61.272 | 12.411 | 304.8 | 24.337× | 109.9 | 0.372 | 22,448 |

K6 includes deadline calls and all 13,209 checked IVG10 deliveries. The
measurements describe standalone core workloads on this host. Firmware and
audio deadlines use consumer-specific tests.

## Hardware loop grants

Compare with `7b3f1c1` in two alternating Release pairs on logical CPU 3.
Each time is the mean of the two runs' three-execution medians. Host
instructions per guest instruction agree across both runs to the precision
shown. The benchmark uses the same inputs and guest code in both builds.

| Kernel | Before (ms) | With loop grants (ms) | Host instructions / guest before | Host instructions / guest with loop grants |
| --- | ---: | ---: | ---: | ---: |
| K1 FIR | 86.14 | 65.54 | 33.354 | 24.024 |
| K2 biquads | 35.46 | 36.13 | 12.285 | 12.285 |
| K3 FFT | 13.75 | 10.86 | 15.810 | 11.602 |
| K4 indirect control | 17.10 | 17.18 | 12.803 | 12.803 |
| K5 checked copy | 21.05 | 14.65 | 34.664 | 23.006 |
| K6 FIR with deadlines and interrupts | 94.84 | 72.54 | 34.635 | 25.717 |

The normal and cycle-counter-enabled full checks reproduce each kernel's
output, instruction and cycle totals, and all 13,209 K6 interrupts. The new
cycle fixture also checks a partial turn at a deadline and a load fault
after several completed turns. The generated FFT grows from 33,248 to
40,352 native bytes. K2 and K4 retain their host instruction counts and
native sizes.

## Shared kernels across cores

Build Blackfin `ef7ffd4`, CPU12 `5f909df` and DSP56300 `2380498` with
Clang/LLVM 19.1.7 in Release mode. Use logical CPU 3 on the same host and
report the median over three alternating passes. Each column gives native
execution time followed by the ratio to that core's separately compiled
C++ reference.

| Kernel | Blackfin | CPU12 | DSP56300 |
| --- | ---: | ---: | ---: |
| K1 FIR | 63.77 ms · 8.90× | 94.50 ms · 10.19× | 15.15 ms · 1.63× |
| K2 biquads | 35.26 ms · 4.07× | 130.75 ms · 20.40× | 12.54 ms · 0.71× |
| K6 FIR with deadlines and interrupts | 72.20 ms · 10.04× | 169.62 ms · 17.43× | 27.77 ms · 2.98× |

Each filter processes 262,144 samples. Blackfin and CPU12 use Q1.15.
DSP56300 uses Q1.23 with direct memory bindings and numeric mode-zero
regions. K6 schedules bounds and interrupts in the guest core's cycle
domain, so the count and cost of those events vary by architecture.

## Vector MAC reduction and accumulator bounds

Compare against `ee6a5d0` on the same i5-1135G7 and logical CPU 3 using
two alternating Release pairs. Each time is the mean of two three-run
medians. The core reduces 16 eligible signed integer MAC turns together.
Within guarded groups it also uses bounds from preceding DSP operations
to avoid redundant accumulator saturation checks.

| Kernel | Before (ms) | Revised (ms) | Host instructions / guest before | Host instructions / guest revised |
| --- | ---: | ---: | ---: | ---: |
| K1 FIR | 65.39 | 14.32 | 24.024 | 4.461 |
| K2 biquads | 36.19 | 35.52 | 12.285 | 11.879 |
| K3 FFT | 10.83 | 9.87 | 11.602 | 9.935 |
| K4 indirect control | 17.52 | 17.99 | 12.803 | 12.803 |
| K5 checked copy | 14.65 | 15.72 | 23.006 | 23.006 |
| K6 FIR with deadlines and interrupts | 75.97 | 35.81 | 25.717 | 9.939 |

K1 and K6 native text grows from 27,432 to 28,896 bytes. The full
kernel checks preserve outputs, architectural progress and all 13,209
K6 interrupts with the architectural cycle counter disabled and enabled.
The cycle fixture compares the vector path against single stepping for
deadline tails, watched and cross-window reads, overflows and memory faults
with both memory lookup modes.

## Guarded RAM loads

Two alternating Release pairs on the same host and logical CPU 0
compared guarded RAM loads with revision `e3c14ef`. Each value is the
mean of the two runs' median host-instruction counts per guest instruction.

| Kernel | Before | Guarded loads |
| --- | ---: | ---: |
| K1 FIR | 59.568 | 59.568 |
| K2 biquads | 28.145 | 24.488 |
| K3 FFT | 33.223 | 29.085 |
| K4 indirect control | 23.615 | 22.000 |
| K5 checked copy | 63.658 | 63.658 |
| K6 FIR with deadlines and interrupts | 60.747 | 60.722 |

The full reference check passed all six workloads, including the
instruction and cycle totals and the 13,209 interrupt deliveries in K6.

## Native RAM bounds

Two alternating Release pairs pinned to logical CPU 0 produced the same
host instruction counts per guest instruction in each kernel.

| Kernel | Address and end checks | Width-specific offset bound |
| --- | ---: | ---: |
| K1 FIR | 59.568 | 58.316 |
| K2 biquads | 24.488 | 24.280 |
| K3 FFT | 29.085 | 28.738 |
| K4 indirect control | 22.000 | 21.885 |
| K5 checked copy | 63.658 | 61.992 |
| K6 FIR with deadlines and interrupts | 60.824 | 59.572 |

The full reference check preserved each kernel's outputs, guest instruction
and cycle totals, and all 13,209 interrupt deliveries in K6. In separate
pinned K1 pairs, elapsed execution rose from 312.0 and 309.4 ms to 320.1 and
321.2 ms. The firmware replay has its own timing measurements.

## Cycle-bounded external reads

Two alternating Release pairs on logical CPU 1 measured these host
instructions per guest instruction with no register views bound in the
standalone workloads. The full reference check preserved the outputs,
guest instruction and cycle totals, and all K6 interrupt deliveries.

| Kernel | Before | Register read support |
| --- | ---: | ---: |
| K1 FIR | 58.316 | 58.316 |
| K2 biquads | 24.280 | 24.300 |
| K3 FFT | 28.738 | 28.837 |
| K4 indirect control | 21.885 | 21.615 |
| K5 checked copy | 61.992 | 61.992 |
| K6 FIR with deadlines and interrupts | 59.572 | 59.572 |

## Conditional branches in guarded runs

Two alternating Release pairs on logical CPU 2 reproduced the host
instruction counts per guest instruction and the native code sizes for
all six kernels after admitting conditional branches at the end of
guarded runs. The full reference check preserved each output and timing
count, including all 13,209 K6 interrupts. The SR-18 firmware replay
exercises the additional grouped branches.

## Mapped write notification ranges

Both Release versions retired the same number of host instructions per
guest instruction across the six kernels in two alternating pairs on
logical CPU 2. The generated code grew by 40–144 bytes per kernel. The
full reference check matched the outputs, instruction counts, cycle counts
and all 13,209 K6 interrupt deliveries. The SR-18 replay uses the range
filter in the mapped store path.

## Native lookup image lifetime

In two alternating pairs on logical CPU 2, K1–K5 retired the same host
instructions per guest instruction to three decimal places. K6 measured
59.597 before the change and 59.632 after it. Native code sizes were
identical. The full check reproduced each kernel result, timing counts
and all 13,209 K6 interrupts. In a separate SR-18 replay, borrowing
stable lookup handles reduced the post-boot host instruction count from
21.308 to 20.808 billion across the same 1,315 steps.

## Fixed RAM stores in guarded runs

Two alternating pairs on logical CPU 2 measured these host instruction
counts per guest instruction. The full check reproduced every kernel's
result, timing counts and all 13,209 K6 interrupts. Grouping the short copy
loop in K5 includes retirement of its hardware loop bottom.

| Kernel | Before | After |
| --- | ---: | ---: |
| K1 FIR | 58.316 | 58.316 |
| K2 biquads | 24.256 | 22.343 |
| K3 FFT | 28.763 | 28.336 |
| K4 indirect control | 21.577 | 21.577 |
| K5 checked copy | 61.992 | 47.663 |
| K6 FIR with deadlines and interrupts | 59.632 | 59.628 |

Two paired SR-18 firmware replays used 20.141 billion host instructions
after startup, down from 20.808 billion. Cold compilation and warm loading
preserved all 262,796 timestamped SPORT0 words and 133,509 PCM frames.
The 1,315 post-boot steps in both candidate runs exceeded the 1.451 ms
period for 64 frames at 44.1 kHz.

## Native entry arguments

Passing the runtime and memory bindings together reduces the native entry
from eight arguments to five. Two alternating pairs on logical CPU 5
measured these host instructions per guest instruction. The full check
reproduced each kernel's result and timing, including 13,209 K6 interrupts.

| Kernel | Before | After |
| --- | ---: | ---: |
| K1 FIR | 58.316 | 58.937 |
| K2 biquads | 22.343 | 22.464 |
| K3 FFT | 28.336 | 28.204 |
| K4 indirect control | 21.577 | 21.577 |
| K5 checked copy | 47.663 | 48.330 |
| K6 FIR with deadlines and interrupts | 59.628 | 60.178 |

Two warm SR-18 replay pairs used 19.417 billion post-boot host instructions,
down from 20.141 billion. Cold compilation and warm loading preserved the
262,796 timestamped SPORT0 words and 133,509 stereo PCM frames. Both warm
candidate runs exceeded the 1.451 ms period in every post-boot step.

## Immediate branches in guarded runs

Two alternating Release pairs on logical CPU 2 reduced K4 from 21.577
to 20.423 host instructions per guest instruction. The other five
instruction counts were unchanged at the reported precision. The full
kernel check reproduced all outputs, cycle counts and 13,209 K6
interrupts. The cycle fixture exercises the direct call at an active
hardware loop bottom and verifies its return address and cycle-budget
fallback. [Blackfin programming reference, program sequencer](https://www.analog.com/media/en/dsp-documentation/processor-manuals/Blackfin_pgr_rev2.2.pdf#page=151)

Four warm SR-18 replay pairs on logical CPU 1 reduced post-boot host
instructions from 19.417 to 19.304 billion. Both cold compilation and
warm loading preserved all 262,796 timestamped SPORT0 words and
133,509 stereo PCM frames. Post-boot median times ranged from 1.698 to
1.817 ms before and from 1.712 to 1.804 ms after. The timing pairs
varied in both directions. Each run exceeded the 1.451 ms period in
1,314 of its 1,315 post-boot steps.

## Register-only DSP operations in guarded runs

Standalone DSP register operations can share instruction, cycle and
event guards with surrounding scalar operations. A terminal MAC can
retire the active hardware loop, which lets the FIR tap loads and MAC
execute under one guard. An earlier loop bottom requires scalar execution.

Two alternating Release pairs ran on logical CPU 0. The table reports
host instructions per guest instruction.

| Kernel | Baseline | Grouped DSP |
| --- | ---: | ---: |
| K1 | 58.937 | 45.029 |
| K2 | 22.464 | 19.623 |
| K3 | 28.204 | 22.653 |
| K4 | 20.423 | 20.423 |
| K5 | 48.330 | 48.330 |
| K6 | 60.178 | 46.547 |

The full kernel check reproduced each output, guest cycle count and
all 13,209 K6 interrupts. The cycle fixture compares packed arithmetic
at each cycle and instruction limit against single stepping and checks
an active hardware loop ending within the run.

Four alternating pairs of warm SR-18 replays on logical CPU 2 reduced
post-boot host instructions from 19.304 to 19.251 billion. Cold compilation
and every warm replay preserved the same 262,796 timestamped SPORT0 words
and 133,509 stereo PCM frames. The 1,315 post-boot steps exceeded the
1.451 ms period in 1,314 or 1,315 steps per run. Median times varied
between 2.075 and 4.275 ms for the baseline and between 2.045 and 4.400 ms
for the candidate.

## Wider guards in blocks with repeated DSP products

Blocks with at least two standalone DSP multiplies or MACs can group up
to 12 instructions. The standard group limit is eight. The cycle fixture
compares a 15-instruction block against single stepping at each cycle
limit and checks both hardware loops, including a bottom after the eighth
instruction and cycle-counter rollover.

Two alternating Release pairs on logical CPU 0 reduced K2 from 19.623 to
17.903 and K3 from 22.653 to 19.184 host instructions per guest instruction.
K1, K4, K5 and K6 kept their previous instruction counts. The six full
kernel checks reproduced guest results, guest cycles and 13,209 K6
interrupts.

Four alternating pairs of warm SR-18 replays on logical CPU 2 increased
post-boot host instructions from 19.251 to 19.291 billion. An earlier
trial widening every eligible group used 19.340 billion. Median step
times for the selective change ranged from 1.709 to 1.747 ms, compared
with 1.745 to 1.789 ms for the baseline. The p99 times ranged from
2.365 to 3.368 ms, compared with 2.606 to 3.235 ms. Each candidate run
exceeded the 1.451 ms period in 1,314 of 1,315 post-boot steps. Cold and
warm replays preserved all 262,796 timestamped SPORT0 words and 133,509
stereo PCM frames.

## First native entries in consumer lookups

A consumer lookup can admit the first decoded entry of a variant directly.
Other variant IDs and addresses use the existing span and instruction-start
checks. The transfer fixture covers a first entry, a later span in another
variant, a missing variant and an address inside an instruction.

Four alternating warm SR-18 replay pairs on logical CPU 2 reduced post-boot
host instructions from 19.091 to 18.690 billion. The complete cold and warm
runs reproduced all 262,796 timestamped SPORT0 words and 133,509 stereo PCM
frames. The 64-frame workload still exceeds the 1.451 ms period for at least
1,314 of 1,315 post-boot steps in each candidate run. The full kernel check
reproduced all six guest results and all 13,209 K6 interrupts.

## Load-only DSP bundles in guarded runs

A guarded run can include a bundle with load-only memory lanes. The bundle
commits its DSP and load results together. If a lane needs an external read
or faults, the completed prefix retires and scalar execution retries the
whole bundle at its original PC and cycle. The bundle fixture exercises two
mapped RAM lanes and a second lane that reaches an external callback and
faults. It fails if the guarded path omits prefix retirement.

Four alternating warm SR-18 replay pairs on logical CPU 2 reduced post-boot
host instructions from 18.631 to 18.387 billion. All 262,796 timestamped
SPORT0 words and 133,509 stereo PCM frames matched. Candidate median step
times ranged from 1.672 to 1.887 ms. Each candidate run exceeded the
1.451 ms period in 1,313 of 1,314 prepared steps. The six full kernel checks
preserved the guest results and timing, including all 13,209 K6 interrupts.

## Instruction budget in native SSA

The native entry loads its instruction budget once. The generated block
retires against a private LLVM SSA value and writes the remaining budget
back on every exit, including faults, idle and yield.

After this change, K1–K6 used 44.350, 17.159, 18.704, 19.269, 47.329 and
45.842 host instructions per guest instruction on logical CPU 3. Their
full reference outputs, guest cycles and interrupt counts matched.

Four alternating warm SR-18 replay pairs on logical CPU 2 reduced post-boot
host instructions from 18.387 to 18.014 billion. All 262,796 timestamped
SPORT0 words and 133,509 stereo PCM frames matched. The 1.451 ms period
was exceeded in 1,313 or 1,314 of the 1,314 prepared steps per run.

### Native loop entries

Two alternating pairs on logical CPU 4 compared the loop entry and
back-edge changes with `e7a229c`. Both pairs gave the same retired
host instruction counts per guest instruction to three decimal places.
Elapsed times varied across runs under concurrent load.

| Kernel | Before | With loop entries and direct back edges |
| --- | ---: | ---: |
| K1 FIR | 45.626 | 42.257 |
| K2 biquads | 17.473 | 17.473 |
| K3 FFT | 19.018 | 18.729 |
| K4 indirect control | 19.851 | 19.851 |
| K5 checked copy | 47.330 | 43.999 |
| K6 FIR with deadlines and interrupts | 47.147 | 43.810 |

Splitting groups at loop tops alone left these six counts unchanged.
Linking the actual next PC to the decoded top reduced instruction counts
by 7.4% on K1 and 7.1% on K6.

Four alternating pairs of prepared SR-18 firmware replays on logical CPU
2 preserved all 262,796 timestamped SPORT0 words and 133,509 stereo PCM
frames. Post-boot host instructions fell from 18.056 to 17.907 billion.
Across the four runs per revision, the median step time fell from 1.590
to 1.496 ms and the median number of late steps fell from 1,150 to 837
of 1,314. The median p99 increased from 2.726 to 3.082 ms. Both revisions
missed the 1.451 ms budget at 44.1 kHz and 64 frames.

### Synchronous yields

Checking the yield flag at callback-capable instruction retirement reduced
host instructions per guest instruction across all six full controls.
Against `bd41e92` on logical CPU 4, K1–K6 went from 42.257, 17.473,
18.729, 19.851, 43.999 and 43.810 to 41.583, 16.618, 18.381, 18.889,
42.998 and 43.122 respectively.

Eight alternating warm replay pairs across logical CPUs 0 and 2 preserved
all 262,796 timed SPORT0 words and 133,509 stereo PCM frames. Post-boot
host instructions fell from 17.907 to 17.480 billion in each pair. The
median of four step medians on CPU 0 fell from 1.408 to 1.345 ms. On CPU
2 it rose from 1.696 to 2.302 ms during concurrent work. The candidate
missed 308–401 of 1,314 periods on CPU 0 and 446–1,314 on CPU 2 at
44.1 kHz and 64 frames.

### Decoded hardware loop boundaries

Ending guarded runs at decoded loop bottoms, linking scalar returns
to the decoded top and favoring loop retirement there reduced the
host instruction count across all six kernels. Measurements used
Release builds on logical CPU 4. The full reference check verified all
six results, instruction and cycle totals, and all 13,209 interrupts in K6.

| Host instructions per guest | `8010d52` | Loop boundaries |
| --- | ---: | ---: |
| K1 FIR | 41.583 | 40.335 |
| K2 biquads | 16.618 | 15.275 |
| K3 FFT | 18.381 | 17.487 |
| K4 indirect control | 18.889 | 18.466 |
| K5 checked copy | 42.998 | 42.331 |
| K6 FIR with deadlines and interrupts | 43.122 | 41.897 |

Four alternating warm SR-18 replay pairs on logical CPU 0 kept all
262,796 timed SPORT0 words and 133,509 stereo frames identical.
Median post-boot host instructions fell from 17.480 to 17.386 billion
and median host cycles from 7.581 to 7.277 billion. Across runs, the
median of the 1,314-step p99 times fell from 2.926 to 2.339 ms.
The median step time rose from 1.397 to 1.433 ms and the number of
late steps ranged from 461 to 620 versus 333 to 642 previously. Both
builds exceeded the 1.451 ms period. This comparison kept the SR-18
cache at revision `5939670` for both cores.

### Resolving native transfers

A candidate entered the selected span directly after a read-only lookup.
It serviced interrupts once before consulting the consumer and repeated
the entry checks if the interrupt redirected the PC. A regression test
compares the complete core state after one handler instruction with and
without a lookup at the interrupt boundary.

The comparison used `ab855ef` and SR-18 `dbc23be` on logical CPU 0.
Each prepared replay loaded 2,952 native blocks and compared all 262,796
timed SPORT0 words and 133,509 stereo frames against the corresponding
control. Each configuration used 1,315 post-startup periods at 44.1 kHz
and 64 frames. The table gives medians over alternating pairs. The live
configuration preloaded and indexed entries and used the causal audio
filter. Both ran offline without a JACK server.

| Conversion | Core | Billion host instructions | Billion host cycles | Median ms | p99 ms | Late periods |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Offline, 4 pairs | Control | 17.539 | 6.989 | 1.377 | 2.267 | 395 |
| Offline, 4 pairs | Direct | 17.217 | 7.341 | 1.372 | 2.822 | 442 |
| Live, 8 pairs | Control | 16.748 | 6.715 | 1.326 | 2.236 | 281.5 |
| Live, 8 pairs | Direct | 16.427 | 6.705 | 1.335 | 2.290 | 294 |

All pairs preserved the trace and PCM. One direct live-filter run exceeded
the 1.451 ms deadline on all 1,315 steps and remains in the results. The
lower instruction count did not translate into fewer missed deadlines in
either comparison. Keep the existing transfer path.

### LLVM optimization before object emission

On the i5-1135G7 with LLVM 19.1.7, two alternating Release pairs on
logical CPU 0 compared `0fcfcb3` with early common subexpression
elimination using MemorySSA, instruction combining, dead store elimination
and control-flow simplification. Each column shows the mean of the two
runs for each revision. Execution costs count host instructions and cycles
per guest instruction. The byte counts cover emitted native objects.

| Kernel | Instructions before | After | Cycles before | After | Bytes before | After |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| K1 FIR | 40.335 | 42.243 | 9.171 | 8.679 | 23,976 | 22,208 |
| K2 biquads | 15.275 | 15.870 | 3.385 | 3.396 | 36,504 | 36,360 |
| K3 FFT | 17.487 | 18.083 | 4.043 | 3.870 | 30,376 | 28,024 |
| K4 indirect control | 18.466 | 18.889 | 4.694 | 3.664 | 26,008 | 25,744 |
| K5 checked copy | 42.331 | 43.330 | 8.810 | 9.191 | 7,440 | 7,336 |
| K6 FIR with interrupts | 41.897 | 43.757 | 9.585 | 9.439 | 23,976 | 22,208 |

All six kernels retired more host instructions. The cycle cost increased
for K2 and K5. Total cold preparation for the six kernels rose from 0.949
to 1.025 seconds. The full reference check passed, including all 13,209
interrupts in K6.

Eight alternating SR-18 replay pairs on logical CPU 0 used revision
`dbc23be`, the causal live converter and 2,952 preloaded or previously
prepared blocks with indexed entries. The second four pairs reversed
the order of the first four. Other work ran on the host during some
pairs. All replays preserved 262,796 timestamped SPORT0 words and 133,509
stereo frames exactly, with zero compilations. The aggregate native object
size fell from 34,560,008 to 32,777,384 bytes. The following values are
medians across the eight runs per revision, after startup.

| Metric | Before | After |
| --- | ---: | ---: |
| Billion host instructions | 16.748 | 16.613 |
| Billion host cycles | 6.851 | 6.465 |
| Median step, ms | 1.340 | 1.287 |
| p99 step, ms | 2.295 | 1.943 |
| Late steps out of 1,315 | 362 | 188 |

The 44.1 kHz deadline for 64 frames is 1.451 ms. Three unpaced JACK dummy
runs each received all 28 MIDI messages with zero drops and no code
preparation. Each sent 12 strikes. JACK reported a memory lock
failure. The second run overlapped a lint job. The third ran after
the other tests and lint finished.

| Run | XRuns | Missing periods | Total periods | Worst render, ms | Windows reaching −80 dBFS |
| --- | ---: | ---: | ---: | ---: | ---: |
| First | 6 | 4,732 | 4,905 | 3.685 | 1 |
| Second | 36 | 4,897 | 4,899 | 4.274 | 0 |
| Third | 15 | 4,746 | 4,863 | 3.034 | 1 |

The prepared replay improvement still leaves the real-time requirement open.

```sh
cmake --preset release
cmake --build --preset release --target blackfin-kernels
taskset -c 0 build/release/test/bench/blackfin-kernels all
build/release/test/bench/blackfin-kernels --full-check
```

## Short conditional branches and DAG setup

The comparison uses the same host and logical CPU 0 with Clang/LLVM
19.1.7. The baseline is `3f072e4`. Two pairs ran in opposite order.
Each cell gives the mean of the two per-run medians per guest instruction.

| Kernel | Host instructions before | After | Host cycles before | After |
| --- | ---: | ---: | ---: | ---: |
| K1 FIR | 42.243 | 42.243 | 8.465 | 8.514 |
| K2 biquads | 15.870 | 15.493 | 3.330 | 3.231 |
| K3 FFT | 18.083 | 18.140 | 3.874 | 3.753 |
| K4 indirect control | 18.889 | 18.885 | 3.718 | 3.726 |
| K5 checked copy | 43.330 | 43.330 | 9.398 | 9.442 |
| K6 FIR with interrupts | 43.757 | 43.757 | 9.581 | 9.258 |

K2 had the largest instruction reduction. K3 retired slightly more host
instructions. Total preparation for the six kernels averaged 0.992 seconds
before and 1.002 seconds after the change. A separate public Core test
checks the complete state against single stepping for 1,344 combinations
of branch outcome, loop configuration, cycle deadline and instruction limit.

Eight alternating pairs used SR-18 revision `a4c483b`, the live converter
and the same MIDI pattern offline. The second four pairs reversed the
starting order. All 16 replays loaded 2,952 native objects without
compilation or fallback and reproduced all 262,796 timestamped SPORT0
words and 133,509 stereo frames exactly. The objects grew from
32,777,384 to 33,026,952 bytes. The table reports medians across runs
for 1,315 post-boot steps at 44.1 kHz and 64 frames.

| Metric | Before | After |
| --- | ---: | ---: |
| Billion host instructions | 16.277 | 16.115 |
| Billion host cycles | 6.409 | 6.453 |
| Median step, ms | 1.265 | 1.281 |
| p99 step, ms | 2.005 | 1.9365 |
| Late steps | 185 | 167.5 |

All eight pairs used fewer host instructions. The p99 fell in six pairs
and the late count fell in three. The median step and host cycle count
increased slightly. Every p99 exceeded the 1.451 ms deadline.

After refactoring the guard predicate, all 2,952 pattern objects and all
3,212 objects in the separate twelve-strike cache had identical ELF payloads
to the measured build. The twelve-strike offline replay also matched all
748,628 timestamped SPORT0 words.

Two normal-clock runs on a synchronous JACK dummy server at 44.1 kHz
and 64 frames received all 28 MIDI events without drops. Neither run
required further native preparation. JACK ran without real-time scheduling
and reported a memory lock failure. Missing audio prevented a latency pass.

| Run | Missing periods | Total periods | XRuns | Render p99 (µs) | Worst render (µs) |
| --- | ---: | ---: | ---: | ---: | ---: |
| First | 4,352 | 4,892 | 26 | 2,476 | 3,469 |
| Second | 4,187 | 4,848 | 85 | 2,462 | 2,910 |

## Repeated deadline misses and instruction fetch

On the i5-1135G7, five offline SR-18 pattern replays with core `5c23521`
and consumer `d03f565` missed 184, 50, 86, 113 and 157 of the 1,315
post-boot deadlines on CPU 0. Nine steps missed the 1.451 ms deadline
in all five runs. Four of those steps started about 12 ms after successive
quarter notes. Their zero-based indices after boot were 74, 419, 763 and
1,108. To locate them from reset, add 787 and multiply by 64/44,100 s.
The MIDI Start byte completed at cycle 495,128,000 of the 400 MHz clock.

Separate runs bracketed each step with user-mode performance counters
on the rendering thread. Each row compares the median across all step
positions with the median across the four selected positions. Take the
median of three replays at each position first. Counter pairs were
measured separately. The two instruction cache events use this host's
`icache_data.stalls` and `icache_64b.iftag_miss` encodings.

| Host event per step | All positions | Four recurring positions |
| --- | ---: | ---: |
| Retired instructions | 12,242,673 | 12,329,421 |
| CPU cycles | 4,724,590 | 6,255,597 |
| Code fetch stall cycles | 165,558 | 717,620 |
| L1 instruction cache tag misses | 608,708 | 654,043 |
| Retired branches | 2,511,118 | 2,528,495 |
| Mispredicted branches | 1,696 | 11,132 |

The recurring positions cost 32% more cycles for 0.7% more instructions.
Code fetch stalls and branch mispredictions rose together. These counters
can overlap and cannot attribute the cycle difference to a single cause.

### Native code placement experiment

The default loader placed the observed entry points on page boundaries.
A local LLVM 19 RTDyld section allocator offset each code section by
`64 * ((guest_address * 2654435769U) >> 26)` bytes with unsigned 32-bit
arithmetic for alignments up to 64 bytes. Larger alignments kept their
original placement. This changes the host addresses without recompiling
the cached objects. It can cost up to 4,032 extra bytes per code section
before page rounding.

Four alternating pairs measured instruction fetch counters at every
step. Each row gives the median of per-run statistics. The last two
columns use the median of the four recurring steps in each run.

| Placement | Mean L1I tag misses per step | Late steps | Recurring step ms | Recurring fetch stall cycles |
| --- | ---: | ---: | ---: | ---: |
| Default | 610,890 | 189.5 | 1.701 | 678,577 |
| Offset | 591,312 | 116 | 1.675 | 666,946 |

The offset reduced late counts in all four instrumented pairs. The
recurring steps still exceeded the 1.451 ms budget.

Four more pairs reversed the starting order and read counters only
around the entire post-boot interval. Here each column reports a median
over the four runs per build.

| Placement | Billion host cycles | Median step ms | p99 ms | Late steps |
| --- | ---: | ---: | ---: | ---: |
| Default | 6.478 | 1.281 | 2.1115 | 228.5 |
| Offset | 6.329 | 1.2385 | 2.099 | 180 |

Both p99 and late count improved in two pairs and regressed in two.
Every offline replay loaded 2,952 objects without compilation or fallback
and matched 262,796 timestamped SPORT0 words and 133,509 stereo frames
exactly against the same reference.

A separate synchronous JACK dummy server ran at normal speed without
real-time scheduling. JACK could not lock memory. Each run preloaded 484
additional blocks, needed no preparation during playback and received
all 28 MIDI events without drops. Rows follow execution order.

| Placement | Missing audio periods | Total periods | XRuns | Render p99 µs | Detected attacks |
| --- | ---: | ---: | ---: | ---: | ---: |
| Default | 4,479 | 4,874 | 33 | 3,571 | 1/12 |
| Offset | 3,114 | 4,907 | 42 | 2,442 | 8/12 |
| Offset | 2,775 | 4,894 | 54 | 2,447 | 11/12 |
| Default | 3,196 | 4,855 | 19 | 2,187 | 11/12 |

The first control accumulated 1,766 periods of backlog, compared with
seven for the last control. Both offset runs lost fewer audio periods
and had more XRuns than either control. Missing attacks prevent latency
qualification. Retain the default loader pending a more consistent
deadline improvement.

### Native block diversity at recurring deadlines

On core `dc26e77` and consumer `8e0cca2`, trace each admitted call to
`run_entered` in a separate untimed replay. Record the guest PC before
and after the call. Assign it to a step using the integer part of
`cycles_after * 44100 / (64 * 400000000)`. This places a return exactly
on a boundary in the following bin. Compare each recurring position
with the preceding step. The indices below include boot.

| Step | Calls | Distinct entry PCs | Distinct (entry PC, return PC) pairs | Calls in ten most common pairs |
| ---: | ---: | ---: | ---: | ---: |
| 860 | 20,457 | 159 | 275 | 4,953 |
| 861 | 20,616 | 476 | 670 | 4,778 |
| 1,205 | 20,420 | 210 | 337 | 4,891 |
| 1,206 | 20,727 | 503 | 719 | 4,683 |
| 1,549 | 20,396 | 160 | 279 | 4,906 |
| 1,550 | 20,747 | 507 | 727 | 4,689 |
| 1,894 | 20,415 | 218 | 347 | 4,892 |
| 1,895 | 20,735 | 510 | 724 | 4,687 |

Each recurring step had less than 2% more calls and more than twice
as many distinct entries as its neighbor. The ten most common pairs
accounted for fewer calls in each recurring step. These counts cover
transfers between calls. They omit branches within native functions
and cannot identify which host branches the CPU mispredicted.

A second trace included each prepared span's first address. Across bins
787–2,100, 26,788,025 of 26,955,480 calls (99.38%) started there. The
sequence of entry and return PCs matched the first trace in all eight
selected bins. Within each recurring bin, 203–227 span bases appeared
just once, compared with 9–69 in the preceding bin. The recurring bins
visited 415–437 distinct span bases. Of these, 313–335 received at most
four calls each, together accounting for only 435–586 calls per bin.
A benchmark repeating only the most frequent transfers would omit this
part of the workload.

### First-entry and sequential branch weights

Test LLVM weights of 100:1 for the first PC over resume dispatch in
`Lowering::Lowering` and for sequential progress over resume dispatch in
the final conditional of `Lowering::dispatch_next`. Keep the explicit
target switches unchanged. Rebuilding the 2,952 objects changed 1,788
object sizes. Total object bytes fell from 33,026,952 to 32,934,976.

Four paired pattern replays on CPU 0 reversed the order in pairs two
and four. Measure the complete post-boot interval with counters enabled
once. Report medians of four runs, including the 1,315 step times per
run at 44.1 kHz and 64 frames.

| Build | Billion instructions | Billion cycles | Median step ms | p99 ms | Late steps |
| --- | ---: | ---: | ---: | ---: | ---: |
| Default | 16.115 | 6.660 | 1.3025 | 2.3325 | 326.5 |
| Weighted | 16.106 | 6.436 | 1.2520 | 2.3445 | 197.5 |

All four pairs had fewer late steps. The p99 increased in two pairs
and fell in two. Separate instrumented runs with the weights used the
same counter protocol as above. At the four recurring positions the
median fetch stalls were 624,771.5 cycles and the median branch misses
were 12,128.5. The corresponding medians over all positions were
178,629 and 1,766. Every replay matched 262,796 timestamped SPORT0
words and 133,509 stereo frames exactly with zero fallback blocks.

The separate twelve-strike replay matched all 748,628 timestamped
SPORT0 words. The synchronous JACK dummy server used normal speed
without real-time scheduling. The memory lock failed. Each run
preloaded 484 additional blocks before activation, needed zero
preparation periods and received all 28 MIDI events without drops.
Rows are in execution order.

| Build | Missing periods | Total periods | XRuns | Render p99 µs | Detected attacks |
| --- | ---: | ---: | ---: | ---: | ---: |
| Weighted | 4,350 | 4,898 | 54 | 2,578 | 3/12 |
| Default | 4,781 | 4,875 | 87 | 3,098 | 1/12 |
| Default | 4,694 | 4,892 | 30 | 2,345 | 1/12 |
| Weighted | 2,884 | 4,885 | 13 | 2,112 | 11/12 |

Keep the weights for the lower late counts in all four offline pairs
and fewer missing periods in both live pairs. The size of the benefit
varied substantially. The weighted runs still lost attacks and exceeded
the 1.451 ms render budget. These results do not establish a reduction
in branch misses or qualify live latency.

After formatting, recompilation reproduced every ELF payload in the
2,952-object pattern cache and the 3,212-object twelve-strike cache.

### Evaluating inline storage for native transfers

On 2026-12-12, a 997 Hz user-cycle profile of the SR-18 key-52 replay
through 4.8 billion guest cycles attributed 17.23% of samples by period
to `Core::run_with_limit`. Samples clustered around the variant and span
loads after a consumer lookup. Sampling alone cannot establish load latency.

The candidate stored one variant inside the image and one span inside
each variant with LLVM 19 SmallVector. Placing the variants before the
report kept the common lookup fields together. A single-span,
single-variant image needed no separate allocations for these two
lists. Public handles, entry checks and ownership rules stayed unchanged.

#### Initial layout experiment

Compare Blackfin `07cc9dd` with this layout using SR-18 `939ecd3` on
logical CPU 0 of the i5-1135G7. Link the changed core translation unit
against the same release objects and use the same cached native code.
For each prepared pattern replay, time 1,315 post-startup steps with
the live audio filter at 44.1 kHz and 64 frames. Reverse execution order
in pairs two and four. Each run loaded 2,952 blocks without compilation
or fallback and matched 262,796 timed SPORT0 words and 133,509 stereo
frames exactly.

| Pair | Original p99 ms | Inline p99 ms | Original late | Inline late |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 2.350 | 2.164 | 242 | 205 |
| 2 | 1.694 | 1.640 | 130 | 49 |
| 3 | 2.291 | 1.983 | 219 | 125 |
| 4 | 2.091 | 2.045 | 114 | 176 |

The median of the four p99 values fell from 2.191 to 2.014 ms. The
median step fell from 1.249 to 1.221 ms. Median host cycles fell from
6.360 to 6.264 billion while retired instructions increased from 16.106
to 16.145 billion. The fourth pair missed more deadlines with inline storage.

The separate twelve-strike replay matched all 748,628 timed SPORT0 words.
On an isolated synchronous JACK dummy server without real-time scheduling,
each run preloaded 484 blocks, needed zero preparation periods and received
all 28 MIDI events without drops. Memory locking failed. Rows follow
execution order.

| Layout | Missing periods | Total periods | XRuns | Render p99 µs | Detected attacks |
| --- | ---: | ---: | ---: | ---: | ---: |
| Inline | 2,315 | 4,861 | 34 | 2,252 | 10/12 |
| Original | 3,146 | 4,907 | 10 | 2,241 | 9/12 |
| Original | 2,607 | 4,891 | 9 | 2,091 | 12/12 |
| Inline | 2,056 | 4,874 | 15 | 2,006 | 12/12 |

Both inline runs lost fewer audio periods and recorded more XRuns than
their paired controls. The second inline run detected every attack with
a logical p99 latency of 34.673 ms. The 1.451 ms render deadline and the
5 ms latency target remain open.

#### Repeating the comparison with complete release builds

The final candidate also qualified the iterator pointers explicitly
and extracted transfer resolution into a private helper. This changed
the host code for the execution loop. Repeat the same four offline pairs
and two JACK pairs. Each version used its own cache. Recompilation
reproduced all 2,952 ELF payloads for the pattern and all 3,212 for the
twelve-strike workload. The timed SPORT0 traces and pattern stereo frames
again matched exactly, with zero fallback blocks.

| Pair | Original p99 ms | Inline p99 ms | Original late | Inline late |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 2.108 | 2.228 | 142 | 204 |
| 2 | 1.884 | 1.875 | 85 | 107 |
| 3 | 1.843 | 1.961 | 114 | 128 |
| 4 | 2.353 | 2.040 | 281 | 218 |

Across the four runs, median p99 was 1.996 ms for the original and
2.0005 ms for the candidate. Median late counts rose from 128 to 166
per 1,315 steps. Median host cycles rose from 6.231 to 6.261 billion
and retired instructions from 16.106 to 16.225 billion.

| Layout | Missing periods | Total periods | XRuns | Render p99 µs | Detected attacks |
| --- | ---: | ---: | ---: | ---: | ---: |
| Inline | 4,386 | 4,867 | 87 | 2,512 | 6/12 |
| Original | 3,970 | 4,874 | 23 | 2,296 | 9/12 |
| Original | 4,127 | 4,895 | 44 | 2,327 | 7/12 |
| Inline | 4,217 | 4,874 | 32 | 2,478 | 2/12 |

Every run received all 28 MIDI events with zero drops and needed zero
preparation periods. Missing attacks prevent a latency pass. The original
also lost more periods here than during the initial experiment. Compare
within each pair to limit the effect of changing host load. The final
candidate lost more periods and had a higher render p99 in both pairs.
Keep the original storage and transfer path. The experiment does not
isolate the effect of the helper extraction from the storage change.

### Direct jumps over a single instruction

Use the same eight bins as the native diversity trace above. A recurring
direct jump skipped a single 16-bit instruction. It returned to the
dispatcher 2,136 times in these bins. The candidate extended the block
past one skipped instruction when the target also decoded
within the requested bounds. Across the common 2,952 pattern inputs,
three ELF payloads changed. Total native object size increased from
32,934,976 to 32,946,880 bytes.

Repeat the untimed entry trace on SR-18 `939ecd3` with the candidate.
Compare with the trace on the previous selector. The same transition
appeared once in the eight bins, which recorded 162,378 native calls
in total. Across bins 787–2,100, calls fell from 26,955,480 to 26,598,089
(1.33%). The instrumented replay reproduced all 262,796 timed SPORT0
words and 133,509 stereo frames. The separate twelve-strike replay
matched all 748,628 timed words.

For timing, compare against Blackfin `a5bfe0f` without tracing on CPU 0
of the i5-1135G7. Use the live filter and 1,315 prepared post-startup
steps of 64 frames at 44.1 kHz. Reverse execution order in pairs two
and four. Check each trace and PCM stream against the same reference.

| Pair | Original p99 ms | Joined p99 ms | Original late | Joined late |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 1.913 | 1.862 | 136 | 138 |
| 2 | 2.103 | 1.972 | 145 | 145 |
| 3 | 2.086 | 2.040 | 141 | 115 |
| 4 | 2.481 | 1.643 | 251 | 141 |

Each run loaded 2,952 blocks, compiled none, used no fallback and matched
both references. The p99 decreased in every pair. Its median fell from
2.0945 to 1.917 ms. Median host instructions fell from 16.106 to 16.046
billion. Median host cycles rose from 6.280 to 6.296 billion and median
step time rose from 1.2145 to 1.225 ms. Late counts fell in two pairs,
tied in one and rose in one.

On a synchronous JACK dummy server at normal speed without real-time
scheduling, repeat the twelve strikes. Reverse the initial order for
two additional pairs after the first two favored the original selector.
All runs preloaded 484 blocks and received 28 MIDI events with no drops
and no preparation periods. Memory locking failed. Rows follow execution
order.

| Selector | Missing periods | Total periods | XRuns | Render p99 µs | Detected attacks |
| --- | ---: | ---: | ---: | ---: | ---: |
| Joined | 2,857 | 4,861 | 15 | 2,400 | 8/12 |
| Original | 2,084 | 4,855 | 18 | 2,060 | 12/12 |
| Original | 1,991 | 4,867 | 19 | 2,062 | 12/12 |
| Joined | 3,487 | 4,853 | 40 | 2,291 | 9/12 |
| Original | 1,926 | 4,854 | 15 | 2,044 | 12/12 |
| Joined | 2,277 | 4,838 | 28 | 2,183 | 12/12 |
| Joined | 3,398 | 4,857 | 17 | 2,454 | 7/12 |
| Original | 2,642 | 4,835 | 18 | 2,082 | 11/12 |

The candidate lost more audio periods and had a higher render p99 in
all four pairs. The original detected 47 of 48 attacks and the candidate
detected 36. Count the first sample in either channel with absolute
amplitude of at least 0.0001 in the first 100 ms after each strike.
At 44.1 kHz, 220 frames is the last integer delay within 5 ms. Only
14 original and 12 candidate strikes reached that threshold in time.
All 48 strikes per selector count toward this check, including misses.
Keep the original selector despite the lower call count and better
pattern p99. Neither version met the live deadlines.

The retained `.text.local_jump` assembly fixture exercises two jumps
over 16-bit and 32-bit instructions in a complete span. Compare freshly
compiled and reloaded execution at the exact first jump deadline, after
the second jump and on exit. The bounded selection cases also cover a
split instruction, two skipped instructions and a truncated target.

### Guarded indirect transfers

At Blackfin `2c8fdc0`, a guard can end in an immediate branch. Extend
that rule to register jumps, register calls and RTS. Resolve the target
after executing the prefix. If bit zero is set, retire only that prefix
and fault at the transfer. This preserves the caller's RETS and any
active hardware loop counter. For a valid call the link still comes
from loop-aware fallthrough.

Assemble `.text.indirect` in `test/isa/cycles.s` with GNU as 2.42 for
BF531. Compare the 18 bytes with the fixture. For CALL (P0), JUMP
(PC + P0) and RTS, compare complete machine state with single stepping
at cycle limits 1 through 8, with even and odd targets and with LC0 at
zero and two. The first two instructions compute P0 or update data
registers. A fault must leave exactly those two instructions retired.
The successful cases retire three instructions in seven cycles.
All six full kernel checks matched the expected instruction, cycle
and interrupt counts.

Use SR-18 `293682e`, firmware 1.02 and the pattern and twelve-strike
inputs from the preceding experiments. Rebuilding the same 2,952
pattern blocks changed 638 ELF payloads. Their total size across all
blocks rose from 32,934,976 to 32,942,696 bytes.
The twelve-strike replay matched all 748,628 timestamped SPORT0 words.
Every pattern run reproduced all 262,796 timed words and 133,509 stereo
frames. Prepared playback loaded 2,952 blocks, compiled zero and used
no fallback.

Alternate order on logical CPU 0 of the i5-1135G7. Measure 1,315 prepared
post-startup steps of 64 frames at 44.1 kHz. Other compute jobs were
active on the machine, so retain both slow outliers.

| Pair | Original p99 ms | Grouped p99 ms | Original late | Grouped late |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 2.967 | 2.074 | 658 | 318 |
| 2 | 2.261 | 2.385 | 451 | 423 |
| 3 | 2.326 | 2.446 | 490 | 548 |
| 4 | 2.386 | 3.181 | 331 | 1,011 |

Host instructions fell from 16.106 to 15.919 billion in every pair.
Median cycles fell from 6.737 to 6.629 billion, while the median of
step medians rose from 1.385 to 1.3905 ms. The grouped p99 was higher
in three pairs. These results show reduced instruction count without
a consistent reduction in elapsed time.

Repeat twelve strikes on a separate synchronous dummy JACK server at
44,100 Hz and 64 frames without real-time scheduling. For each run,
identify the first frame in either channel at or above 0.0001 absolute
amplitude in the 100 ms following each strike. Count misses among the
48 attempts per version in each round. At this rate the 5 ms limit
is 220 whole frames. Compare four pairs per round, starting the pairs with
grouped, original, original and grouped respectively. The first round overlapped
other CPU-intensive work. Repeat the entire series after the builds
and static analysis finished.

| Round | Version | Missing / total periods | XRuns | Median render p99 µs | Detected | Within 5 ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| 1 | Original | 18,557 / 19,511 | 356 | 2,538.5 | 9/48 | 1/48 |
| 1 | Grouped | 18,714 / 19,467 | 630 | 3,139 | 9/48 | 0/48 |
| 2 | Original | 16,365 / 19,546 | 146 | 2,410.5 | 23/48 | 4/48 |
| 2 | Grouped | 14,352 / 19,494 | 170 | 2,393.5 | 27/48 | 6/48 |

Each run preloaded 484 blocks before JACK activation, received all
28 MIDI events without drops and used zero preparation periods. JACK
reported a memory lock warning. The second round favored grouping on
missing periods and render p99 in three of four pairs. Total XRuns
increased in both rounds. The host load varied considerably. These
dummy-server runs do not establish a live speedup or hardware latency.

Keep the grouped path for the repeatable 1.16% reduction in host
instructions on the prepared pattern. Both versions miss the audio
deadline. The application still needs a separate live qualification.

After extracting the target and dispatch helpers, rebuild both sets
of native objects. All 2,952 pattern and 3,212 strike-cache ELF payloads
were byte-identical to those used for timing. Repeat the twelve strikes
with that build and compare all 748,628 timed words again. Host timing
above refers to the measured build.

### Resolving the first prepared entry

On the i5-1135G7 a user-cycle profile of Blackfin `2d42bd4` with
SR-18 `536474c` attributed 14.81% of sampled cycles to
`Core::run_with_limit`. The profile covers startup, on-demand and
prepared playback. The timing below covers only the prepared pattern
after startup. Use firmware 1.02, the live audio filter at 44.1 kHz and
1,315 steps of 64 stereo frames on logical CPU 0.

Test keeping the first span pointer, variant ID and entry address beside
the variant vector in the immutable image. Check both ID and address
before using the span. Other entries still require the selected variant's
span search and instruction boundary check. Compare two separate 32-bit
fields with a single 64-bit key containing the ID in its high half.

Link each core translation unit into the same release harness with
Clang 19 and ThinLTO. Reuse the original code generator and cache identity
for these experiments. Each run loaded 2,952 prepared objects, compiled
none and needed zero fallback blocks. All sixteen runs matched the
baseline's 262,796 timed SPORT0 words and 133,509 stereo frames exactly.
Use four pairs per layout, starting with the control in odd pairs and the
candidate in even pairs. Each row gives medians across four runs.

| Layout | Billion host instructions | Billion cycles | Median ms | p99 ms | Late steps |
| --- | ---: | ---: | ---: | ---: | ---: |
| Control for separate fields | 15.919 | 6.249 | 1.2115 | 2.126 | 156 |
| Separate fields | 15.973 | 6.137 | 1.2045 | 1.9675 | 108.5 |
| Control for packed key | 15.919 | 6.308 | 1.2335 | 2.116 | 183.5 |
| Packed key | 16.000 | 6.255 | 1.2195 | 2.043 | 159 |

The separate fields lowered p99 and late counts in three of four pairs.
The packed key did so in two pairs. Both layouts increased the number
of host instructions. Neither met the 1.451 ms deadline consistently.

The separate fields also reproduced all 748,628 timed words in the
twelve-strike replay. Repeat the strikes on an isolated synchronous JACK
dummy server without real-time scheduling. Use the same 44.1 kHz and
64 frames with the emulator on CPU 0. Keep the detection threshold of
0.0001 in either channel within 100 ms of each strike. Count attacks
within 220 frames toward the 5 ms limit. Rows follow execution order.

| Pair | Layout | Missing / total periods | XRuns | Render p99 µs | Detected | Within 5 ms |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 1 | Separate | 2,475 / 4,902 | 13 | 2,124 | 12 | 4 |
| 1 | Control | 2,905 / 4,892 | 20 | 2,389 | 11 | 3 |
| 2 | Control | 2,577 / 4,880 | 26 | 2,327 | 11 | 3 |
| 2 | Separate | 4,863 / 4,864 | 58 | 3,514 | 0 | 0 |
| 3 | Control | 4,860 / 4,885 | 135 | 2,626 | 0 | 0 |
| 3 | Separate | 4,432 / 4,840 | 57 | 2,618 | 3 | 0 |
| 4 | Separate | 3,849 / 4,838 | 41 | 2,512 | 5 | 2 |
| 4 | Control | 4,146 / 4,917 | 58 | 3,070 | 6 | 1 |

All runs preloaded 484 additional blocks, received all 28 MIDI events
without drops and required zero preparation periods. JACK warned about
memory locking. Other CPU-intensive jobs were active during the series.
After pair two, reverse the starting order for two additional pairs.
Keep both runs with zero detected attacks.

Separate fields reduced missing periods in three pairs but increased
total losses from 14,488 of 19,574 to 15,619 of 19,444. Detected attacks
fell from 28 to 20 of 48. Median render p99 rose from 2,507.5 to 2,565 µs.
The load varied too much to attribute the timing differences to the
layout. Keep the existing lookup path. Neither version passes live
qualification.

### Counting cycles across CCEN changes

Use the 15 single-cycle instructions at the register-run entry in
`test/isa/cycles.s`. Split the run after each of the first 14 instructions
with `run_until`. Toggle SYSCFG.CCEN at the split in both directions.
Start the guest counter four ticks below 64-bit rollover with a distinct
CYCLES2 latch. At each deadline check the nominal progress, low word,
live high word and unchanged latch independently. No instruction in this
sequence reads CYCLES.

Compare `fe21963` with an LLVM select in `Lowering::advance_cycles`.
The candidate uses a zero increment when CCEN is clear and always writes
the sum and carry. The control branches around the counter update when
disabled. Both advance nominal time unconditionally.

Run the six complete release workloads with default settings on CPU 2,
then with [`--ccen`](../test/bench/README.md) on CPU 0. Within each
mode use control, candidate, candidate, control order. Columns show
host instructions per guest instruction with counting off and on,
then native object bytes. Concurrent host work makes elapsed time
comparisons across modes unreliable.

| Kernel | Branch off | Select off | Branch on | Select on | Branch bytes | Select bytes |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| K1 | 41.922 | 43.214 | 43.864 | 43.214 | 22,200 | 22,080 |
| K2 | 15.396 | 15.908 | 16.097 | 15.908 | 36,760 | 36,576 |
| K3 | 18.016 | 18.495 | 18.661 | 18.495 | 27,888 | 27,704 |
| K4 | 17.115 | 18.038 | 18.423 | 18.038 | 26,496 | 26,328 |
| K5 | 43.330 | 44.663 | 45.330 | 44.663 | 7,360 | 7,320 |
| K6 | 43.440 | 44.728 | 45.384 | 44.728 | 22,200 | 22,080 |

The select does the same work in both modes. It saves instructions
with counting enabled and costs more with counting disabled. Both
variants passed all six full output checks, including 13,209 interrupt
deliveries in K6 with CCEN set.

Repeat the prepared 44.1 kHz SR-18 pattern with firmware 1.02,
consumer `cce11b0` and 64-frame steps on CPU 0. Alternate the order
across four pairs. The candidate and control both loaded all 2,952
objects with zero compilations during each paired run. Every replay
matched all 262,796 timed SPORT0 words and all 133,509 stereo frames
bit for bit. The table gives medians across runs for the first four
metrics and sums all late steps after startup in the last column.

| Counter | Billion host instructions | Billion host cycles | Median ms | p99 ms | Late / 5,260 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Branch | 15.548 | 6.492 | 1.353 | 2.405 | 2,409 |
| Select | 15.499 | 6.861 | 1.257 | 2.352 | 1,794 |

The select saved 0.31% of host instructions. Time varied substantially
under concurrent host load. The control missed 1,300 deadlines in the
first run and the candidate missed 923 in the fourth. The candidate
lowered p99 and late counts in pairs one and three and raised them in
pairs two and four. Neither met the 1.451 ms deadline consistently.

The twelve-strike replay matched all 748,628 timed words. Run the same
probe on an isolated synchronous JACK dummy server at normal speed and
44.1 kHz with 64-frame periods. Use control, candidate, candidate,
control order. Count attacks over 0.0001 within 100 ms of the MIDI event.

| Run | Periods | Missing audio | XRuns | Render p99 µs | Attacks / 12 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Branch 1 | 4,893 | 2,840 | 27 | 2,341 | 11 |
| Select 1 | 4,880 | 3,377 | 53 | 2,373 | 7 |
| Select 2 | 4,914 | 3,785 | 87 | 2,446 | 7 |
| Branch 2 | 4,870 | 3,316 | 62 | 2,302 | 7 |

Each run received all 28 MIDI events and needed zero preparation
periods. JACK reported a memory lock warning. Missing attacks prevent
a latency pass. Keep the existing branch. The candidate increased
render p99 and missing periods in both live pairs under this load.

### Direct entry after a native transfer

Compare `955a4cb` with direct entry into the span returned by
`select_target`. The caller still resolves each uncovered PC, including
any board checks for changed code or pending events. If the resolver
requests a yield, install its valid target and stop before executing it.
The core test resumes with no resolver in both ownership modes.

For a focused transfer measurement, prepare two separate single-variant
images with variant ID zero. Place `R0 += 1` and a short jump to the other
image at each address. The little-endian bytes are `08 64 07 20` at
0x1000 and `08 64 f7 2f` at 0x1010. Reset at 0x1000 and install the first
image. Select the image by exact PC in the lookup. Measure only
`run_until(30000000, 15000000, lookup)` with the benchmark counters.
Require 10 million retired instructions, 30 million cycles, R0 equal
to 5 million and PC back at 0x1000. Divide by 5 million block executions
(the first block is already installed). Run on CPU 2 in control,
candidate, candidate, control order. Both repetitions give the same
rounded host instruction counts.

| Image lifetime | Control per block | Direct entry per block |
| --- | ---: | ---: |
| Retain each image | 231 | 224 |
| Borrow until return | 205 | 195 |

Run the six full release kernels on CPU 2. K1 through K5 reproduce
the previous instruction counts per guest instruction to three decimals.
K6 changes from 43.440 to 43.431. Native code sizes agree in all six.
These kernels keep code in one image. The focused test exercises the
consumer lookup path.

Repeat the prepared pattern on CPU 0 with consumer `58d9b34`, firmware
1.02 and 64-frame steps at 44.1 kHz. Alternate run order across four
pairs. Check all 262,796 timed SPORT0 words and 133,509 stereo frames
against the control. Require all 2,952 objects to load from cache with
zero compilations. The first four metrics below are medians across runs.
The final column sums late steps after startup.

| Dispatch | Billion host instructions | Billion host cycles | Median ms | p99 ms | Late / 5,260 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Control | 15.548 | 5.956 | 1.1745 | 1.885 | 376 |
| Direct entry | 15.467 | 5.966 | 1.1775 | 1.944 | 408 |

All eight comparisons match bit for bit. Direct entry retires 0.52%
fewer host instructions. Render p99 and late counts rise in the first
three pairs and fall in the fourth. The variation between runs exceeds
the median difference.

The separate twelve-strike replay matches all 748,628 timed words.
Run the normal-clock probe on an isolated synchronous JACK dummy server
at 44.1 kHz with 64-frame periods. Count attacks above 0.0001 within
100 ms of each strike.

| Run | Periods | Missing audio | XRuns | Render p99 µs | Attacks / 12 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Control 1 | 4,882 | 3,234 | 55 | 2,314 | 11 |
| Direct 1 | 4,863 | 3,818 | 49 | 3,438 | 6 |
| Direct 2 | 4,913 | 3,471 | 137 | 2,666 | 8 |
| Control 2 | 4,877 | 4,152 | 96 | 2,539 | 3 |

Each run received all 28 MIDI events without drops or preparation
periods. JACK reported a memory lock warning. Render p99 rose in both
pairs. Missing periods and XRuns moved in opposite directions in each
pair. Keep the original dispatch loop. The reduction in retired
instructions did not translate into a repeatable timing improvement.

### Shared retirement of two instructions

At `5976cf8`, two instructions can retire under a shared guard when a
comparison precedes a conditional branch. Test the same guard on every
eligible pair. Preserve the instruction and cycle budgets, timer checks,
loop boundaries and memory retry logic.

Use the final two instructions of `.text.loop_edge` in `cycles.s` as
a separate image without an LSETUP hint. With LC0 set to three, set
the bottom first to the increment and then to the store. Require four
and six retired instructions respectively and a final stored value of
six. Split at cycle one without a loop and verify the store is still
pending. A misaligned destination must fault at the second PC after
one instruction and one cycle, leaving R1 at two and memory unchanged.

Run all six full release kernels on CPU 2. The instruction columns report
host instructions per guest instruction. Native sizes are in bytes.

| Kernel | Control instructions | Pair instructions | Control bytes | Pair bytes |
| --- | ---: | ---: | ---: | ---: |
| K1 | 41.922 | 41.922 | 22,200 | 22,616 |
| K2 | 15.396 | 15.396 | 36,760 | 36,760 |
| K3 | 18.016 | 18.057 | 27,888 | 28,840 |
| K4 | 17.115 | 16.841 | 26,496 | 27,736 |
| K5 | 43.330 | 43.329 | 7,360 | 7,568 |
| K6 | 43.440 | 43.440 | 22,200 | 22,616 |

The five-million-block transfer benchmark falls from 231 to 226 host
instructions per block when retaining images and from 205 to 200 when
borrowing. Each block has one increment and a direct jump.

With SR-18 firmware 1.02 and consumer `58d9b34`, sum executable ELF
section sizes across the same 2,952 cached pattern objects. The size
changes for 1,232 objects. The total grows from 26,742,079 to 27,409,927
bytes (+2.50%). Alternate control and candidate order across four pairs
on CPU 0 at 44.1 kHz with 64-frame steps. Report medians across runs
and count late steps after startup.

| Guard | Billion host instructions | Billion host cycles | Median ms | p99 ms | Late / 5,260 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Control | 15.548 | 6.402 | 1.200 | 2.192 | 1,038 |
| All eligible pairs | 15.499 | 5.800 | 1.136 | 1.905 | 457 |

The table covers pairs three through six. In the first pair Clang-Tidy
ran on CPU 4, the sibling of CPU 0. Control and candidate missed 1,315
and 1,314 of 1,315 deadlines with p99 of 2.753 and 2.609 ms respectively.
Move Clang-Tidy to CPU 3 during pair two. That pair missed 137 and 532
deadlines with p99 of 2.151 and 2.431 ms. Repeat both orders after the
move. Pairs three and four preceded the JACK runs and five and six
followed them. All twelve runs loaded 2,952 objects without compilation
and matched all 262,796 timed SPORT0 words and 133,509 stereo frames.

Across pairs three through six the candidate reduces host instructions
by 0.31%. Both median and p99 render time fall in each pair. In the
last pair p99 differs by only 1 µs and the candidate misses 113
deadlines against 85 for the control. Host load varied across runs.

The twelve-strike replay matches 748,628 timed words exactly.
Run the isolated synchronous JACK dummy probe at normal clock speed
with 64 frames and 44.1 kHz. Count attacks above 0.0001 within 100 ms.

| Run | Periods | Missing audio | XRuns | Render p99 µs | Attacks / 12 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Control 1 | 4,904 | 3,237 | 76 | 2,393 | 8 |
| Pairs 1 | 4,862 | 2,925 | 53 | 2,358 | 11 |
| Pairs 2 | 4,883 | 1,600 | 39 | 2,114 | 12 |
| Control 2 | 4,900 | 1,975 | 36 | 2,239 | 12 |

JACK reported a memory lock warning. Each run received 28 MIDI events
without drops or preparation periods. Render p99 and missing periods
fell in both pairs. The second pair detected all strikes on both builds.
Logical MIDI-to-audio p99 rose from 20.888 to 22.715 ms in that pair.
The first pair missed attacks on both builds. Live qualification remains
open.

### Predicting the loop counter from LSETUP

Keep the index alongside the decoded top and bottom. A repeating loop 1
has priority at a shared bottom, so only its own live bottom and count
need checking for that prediction. Loop 0 still requires a distinct
loop 1 bottom. Check nine live register combinations on the compiled
store loop with each prediction. Run once with a three-instruction
budget and again with a cycle deadline before the store. Verify the
PC, both counts, RAM and guest progress.

Compare against `93c6b8b` with Clang and LLVM 19 release builds. Pin the
kernel benchmark to CPU 2 and run four pairs in alternating order, then
repeat with `--ccen`. Each value is the median host count per guest
instruction across four full benchmark invocations. Firmware preparation
and Clang-Tidy ran concurrently. Treat cycle counts as host observations.

| Kernel | CCEN | Instructions before | After | Cycles before | After | Cycle change |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| K1 | Off | 41.922 | 34.422 | 8.7710 | 6.7825 | -22.67% |
| K2 | Off | 15.396 | 14.841 | 3.5925 | 3.1145 | -13.31% |
| K3 | Off | 18.057 | 16.753 | 3.9595 | 3.5505 | -10.33% |
| K4 | Off | 16.841 | 15.880 | 3.3175 | 3.2260 | -2.76% |
| K5 | Off | 43.329 | 34.998 | 9.2105 | 7.0890 | -23.03% |
| K6 | Off | 43.440 | 35.940 | 9.3270 | 7.4675 | -19.94% |
| K1 | On | 43.864 | 36.364 | 9.3465 | 7.2100 | -22.86% |
| K2 | On | 16.097 | 15.541 | 3.6285 | 3.3855 | -6.70% |
| K3 | On | 18.719 | 17.415 | 4.0700 | 3.8505 | -5.39% |
| K4 | On | 18.072 | 17.111 | 4.0605 | 3.5645 | -12.22% |
| K5 | On | 45.330 | 36.998 | 9.7160 | 7.6405 | -21.36% |
| K6 | On | 45.384 | 37.884 | 9.9810 | 8.1030 | -18.82% |

Median host cycles per instruction fall in all twelve comparisons.
K4 with counting disabled takes 26.7 ms versus 26.0 ms despite the
lower cycle count. Other measured wall times fall. Native size increases
by 32 to 160 bytes per kernel compared with the control.

Compare the embedded ELF objects by guest input and settings, excluding
the compiler identity and artifact checksums. Of 2,952 prepared pattern
objects, 207 differ from the original control. Their combined size
increases by 14,792 bytes. Only 17 differ between the two predictions.

The initial experiment always predicted loop 0. Its median p99 on
the audible pattern rose from 1.990 to 2.188 ms across four pairs.
A second set measured 1.894 versus 1.902 ms. In the second of two
JACK runs it detected only nine of twelve attacks. Use the decoded
index for the following measurements.

Pin the 44.1 kHz pattern comparison to CPU 0 with 64-frame periods.
All runs load 2,952 cached objects without compilation or fallback and
match 262,796 timed SPORT0 words and 133,509 stereo frames byte for
byte. The separate twelve-strike replay matches 748,628 timed words.
Alternate the order of each pair. Each set contains four pairs with
1,315 measured steps per run. The first set overlaps Clang-Tidy and
strike preparation on another core. The second follows the JACK runs.

| Set | Build | Billion host instructions | Billion host cycles | Median ms | p99 ms | Late / 5,260 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| First | Control | 15.4988 | 5.8837 | 1.150 | 1.949 | 414 |
| First | Decoded | 15.4699 | 5.9066 | 1.161 | 1.954 | 505 |
| Second | Control | 15.4988 | 6.0975 | 1.203 | 2.185 | 1,127 |
| Second | Decoded | 15.4699 | 5.9673 | 1.158 | 1.988 | 538 |

Host instructions fall by 0.19% in both sets. Render p99 is slightly
higher in the first set and lower in the second. The second set includes
a control run with 604 late steps. The full pattern shows a smaller and
less consistent benefit than the individual kernels.

In the isolated synchronous JACK dummy probe, use the same 64-frame
period and the normal 44.1 kHz clock. Both versions preload 484
additional blocks before activation. Every run receives 28 MIDI events
with zero drops and zero preparation periods. JACK reports a memory lock
warning. Count attacks crossing 0.0001 within 100 ms.

| Version | Periods | Missing audio | XRuns | Render p99 µs | Attacks / 12 | Logical latency p99 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Control 1 | 4,929 | 2,136 | 28 | 1,993 | 12 | 14.183 |
| Decoded 1 | 4,868 | 1,401 | 20 | 2,039 | 12 | 17.744 |
| Decoded 2 | 4,851 | 3,287 | 83 | 2,956 | 6 | 60.030 |
| Control 2 | 4,892 | 3,102 | 115 | 2,392 | 12 | 63.281 |

Latency uses detected attacks only. The second candidate run reached
447 periods of backlog and missed six attacks. Both versions exceed
the 1.451 ms render deadline and the 5 ms latency target. The kernel
improvement leaves live performance unresolved.

### Experiment with immediate entry after lookup (rejected)

A prepared audible pattern run on `ec2933a` sampled user-mode cycles
after boot at a period of 400,009. Match native entry ranges to the
linked objects and restrict the samples to the prepared interval.
Of 14,389 samples, 67.0% fell in generated code, 23.4% in
`Core::run_with_limit`, 5.3% in the consumer lookup callback and 1.3%
in PCM conversion. These are sampled costs, including inlined work.

The candidate resolves an uncovered target and calls its native
block in the same iteration. This avoids another trip through the budget and span selection
logic. Exercise an alternate instruction at the second halfword of
a wide instruction. Check zero budget, an odd PC, all three selection
modes and resumption after a one-instruction budget. Only extended
blocks admit the alternate entry. The existing tests cover requests
to yield during lookup, interrupt redirection and exact cycle deadlines.

Run `blackfin-transfers` on CPU 2 with five million blocks per mode.
Alternate order between each pair and compare with `ec2933a`.
The medians for 16 pairs were as follows.

| Ownership | Instructions per block, control → candidate | Cycles per block, control → candidate |
| --- | ---: | ---: |
| Retain | 226 → 219 | 51.58 → 51.50 |
| Borrow | 200 → 190 | 44.36 → 45.33 |

A shorter six-pair run during concurrent compilation had higher candidate
cycle counts for both modes. The reduction in instructions did not
translate into consistent cycle savings.

For the prepared firmware pattern, alternate four pairs on CPU 0 with
1,315 post-boot periods each at 44.1 kHz and 64 frames. Each run loaded
2,952 objects without compilation and matched all 262,796 timed SPORT0
words and 133,509 stereo frames. A separate twelve-strike replay matched
748,628 timed words. All embedded ELF objects matched across builds in
both the pattern and expanded 3,212-object caches.

| Version | Median host instructions (G) | Median host cycles (G) | Median of run p99 (ms) | Late periods / 5,260 |
| --- | ---: | ---: | ---: | ---: |
| Control | 15.4699 | 5.8684 | 1.917 | 426 |
| Immediate | 15.3891 | 5.9304 | 2.038 | 482 |

The isolated synchronous JACK dummy server reported a memory lock
warning. Preload 484 additional blocks before activation. Each run
accepted all 28 MIDI events with zero preparation periods. Detect attacks
above 0.0001 within 100 ms. Latency only covers detected attacks.

| Run | Periods | Missing audio | XRuns | Render p99 µs | Attacks / 12 | Logical latency p99 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Control 1 | 4,858 | 4,438 | 77 | 3,396 | 3 | 88.144 |
| Immediate 1 | 4,912 | 4,335 | 83 | 2,410 | 2 | 12.834 |
| Immediate 2 | 4,888 | 2,888 | 124 | 2,376 | 10 | 43.810 |
| Control 2 | 4,898 | 4,897 | 90 | 2,643 | 0 | — |

The second control capture was silent. The host had concurrent CPU
load and both versions missed the live targets. Keep the existing
dispatch loop and the new regression test for overlapping entries.

### Per-access bounds for grouped loads

The native code for a frequently executed six-instruction run checked
the first readable RAM window twice. At group entry it required at least
one readable byte. At the access it checked the offset for the actual
width in each window, then tried the timed register view. Keep the
per-access checks and the interrupt check for parallel bundles. Remove
the byte test at group entry. A miss still retires the completed prefix
before the scalar access.

Exercise two reads of one external word with no mapped RAM. The first
reads the snapshot at cycle 0. When the view expires at cycle 2 the
second read calls the owner, whose yield stops the run after the third
instruction. Extending the deadline to cycle 3 lets the run finish all
four instructions without a callback.

Two LLVM 19 trials inserted GVN after instruction combining. Default
GVN increased host instructions per guest in K1 from 34.422 to 34.738.
Disabling both ordinary and load partial redundancy elimination left
all six instruction counts unchanged at three decimals. A separate trial
promoted the elapsed cycle count to SSA with synchronization around
callbacks. K1 rose to 37.267 and K5 rose from 34.998 to 38.331.
Discard all three trials before measuring the per-access checks.

Compare with `dcf8b0d` on the same host. Alternate four Release pairs on
logical CPU 2 for the six reference kernels. Report medians of the run
results. The full checks pass with CCEN both clear and set, including
all 13,209 interrupt deliveries in K6.

| Kernel | Host instructions / guest, before → after | Host cycles / guest, before → after | Native bytes, before → after |
| --- | ---: | ---: | ---: |
| K1 | 34.422 → 33.801 | 6.472 → 6.809 | 22,664 → 22,648 |
| K2 | 14.841 → 14.614 | 3.0285 → 2.9745 | 36,872 → 36,712 |
| K3 | 16.753 → 16.654 | 3.493 → 3.477 | 29,000 → 28,968 |
| K4 | 15.880 → 15.764 | 3.033 → 3.069 | 27,768 → 27,752 |
| K5 | 34.998 → 34.332 | 6.857 → 6.539 | 7,608 → 7,592 |
| K6 | 35.940 → 35.327 | 7.2885 → 7.157 | 22,664 → 22,648 |

Median total preparation time fell from 1.071 to 1.043 seconds. All
kernels emitted fewer bytes and retired fewer instructions. Cycles per
guest increased in K1 and K4.

Of the 2,952 prepared firmware objects, 1,547 changed. Total ELF bytes
fell from 33,627,328 to 33,563,560. Four alternating replay pairs on CPU
0 compiled zero objects. Every replay reproduced all 262,796 timed SPORT0
words and 133,509 stereo frames. The separate twelve-strike comparison
matched 748,628 timed words.

| Version | Median host instructions (G) | Median host cycles (G) | Median of run p99 (ms) | Late periods / 5,260 |
| --- | ---: | ---: | ---: | ---: |
| Control | 15.4699 | 5.9226 | 1.9615 | 528 |
| Per access | 15.3601 | 5.8951 | 2.011 | 412 |

The post-boot instruction count fell by 0.71%. Three pairs missed fewer
64-frame deadlines at 44.1 kHz. The median of the run p99 values rose.

The synchronous JACK dummy probe ran on an isolated server with the
same rate and period. JACK warned that it could not lock memory. Each
run preloaded 484 additional blocks, accepted all 28 MIDI events and
used zero preparation periods. Count attacks above 0.0001 within 100 ms.
Latency covers detected attacks on the logical timeline.

| Run | Periods | Missing audio | XRuns | Render p99 µs | Attacks / 12 | Logical latency p99 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Control 1 | 4,836 | 2,380 | 23 | 2,295 | 10 | 36.469 |
| Per access 1 | 4,850 | 1,861 | 28 | 2,174 | 12 | 14.065 |
| Per access 2 | 4,862 | 2,070 | 28 | 2,109 | 12 | 67.322 |
| Control 2 | 4,875 | 1,877 | 50 | 2,113 | 12 | 12.464 |

Keep the simpler per-access check for the consistent reduction in
code size and executed instructions. Neither version meets the live
render, XRun or latency requirements.

### Group boundaries at forward conditional targets

Compare `f6d0548` with a change to `Lowering::instructions` that starts
a new group at every decoded conditional destination. The control
already does this for backward branches. A forward branch into the
middle of a group normally enters the scalar path. Splitting there
allows the shared suffix to retire as a group on both paths, but adds
a guard to the untaken path if it previously had a single group.

The initial conditional fixture in `test/isa/cycles.s` skips two increments
before a three-instruction suffix. Check final registers and progress
on both paths. The taken path executes six instructions in 14 cycles.
The other executes eight in eight cycles. Compare single stepping
with cycle deadlines 0–26 from both branch inputs, the join and the
next halfword. Cross-check the encoded bytes with GNU as.

On the i5-1135G7, K1–K6 retired the same number of host instructions
per guest instruction to three decimals in both builds. Full checks
also passed with CCEN enabled. Of 2,952 consumer objects, 287 changed.
Their combined ELF size across the whole set grew from 33,563,560
to 33,574,176 bytes.

For the pattern replay use SR-18 `ec0be39` with firmware 1.02 and the
live filter at 44.1 kHz. Alternate order across four pairs on logical
CPU 0. Each run loaded 2,952 objects and compiled none. All 262,796
timed SPORT0 words and 133,509 stereo frames matched byte for byte.
A separate twelve-strike comparison reproduced all 748,628 timed
words. The following medians cover 1,315 post-startup 64-frame
periods per run. Late counts sum all four runs.

| Group boundaries | Host instructions (G) | Host cycles (G) | Median ms | p99 ms | Late / 5,260 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Control | 15.3601 | 5.8985 | 1.163 | 1.936 | 421 |
| Forward targets | 15.3595 | 5.8911 | 1.1565 | 1.862 | 553 |

The instruction reduction is about 0.004%. The forward-target run
in the second pair alone missed 283 deadlines. Keep this outlier.
Clang-tidy ran concurrently with these comparisons and the first
four synchronous JACK dummy runs. Reverse the order for another
four JACK runs after linting finishes. There is no real-time scheduling
on this isolated server. Measure attacks above 0.0001 within 100 ms
on the sample timeline and compute p99 only for detected attacks.

| Run | Periods | Missing | XRuns | Render p99 µs | Attacks | Latency p99 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Control 1 | 4883 | 3276 | 38 | 2310 | 12/12 | 94.7206 |
| Forward 1 | 4906 | 981 | 28 | 1882 | 12/12 | 5.5186 |
| Forward 2 | 4858 | 968 | 33 | 2021 | 12/12 | 5.4959 |
| Control 2 | 4880 | 2220 | 64 | 2323 | 10/12 | 22.3585 |
| Forward 3 | 4887 | 2372 | 8 | 2468 | 11/12 | 29.1837 |
| Control 3 | 4912 | 452 | 9 | 1693 | 12/12 | 4.8501 |
| Control 4 | 4839 | 1205 | 16 | 2021 | 12/12 | 33.8755 |
| Forward 4 | 4911 | 650 | 11 | 1853 | 12/12 | 8.1562 |

All runs preloaded 484 blocks and took 28 MIDI messages without
drops or preparation periods. JACK reported a memory locking warning.
The advantage in the first two pairs did not hold in both additional
pairs. Given the small change in instruction count, increased object
size and mixed deadline results, keep the original entry boundaries.

### Extending a group through a forward conditional

In a second experiment keep the original group starts. If the first
operation that ends a group is a forward conditional at position 9–12,
allow that branch and the preceding operations to retire together.
The normal loop checks still apply. This can avoid a separate guard
for the comparison and branch. The existing conditional timing bound
covers both taken and untaken paths.

Extend the assembly fixture with nine increments before the original
prefix. The conditional is now instruction 12. The taken path executes
15 instructions in 23 cycles and the other executes 17 in 17 cycles.
Also compare deadline stops starting after the nine increments, directly
at the join and one instruction into the suffix.

Of the 2,952 pattern objects, 237 changed. Combined ELF size fell
from 33,563,560 to 33,529,912 bytes. Both frequently sampled blocks
at 0x1338e and 0x135a0 changed. Their leading runs end with forward
branches at positions 12 and 9 respectively.

Measure the same four replay pairs after the other builds and lint
checks finish. Both variants pass all six full kernel checks with
CCEN enabled. Host instructions per guest instruction agree to three
decimals across K1–K6. Every pattern run compiled zero objects and
used zero fallback blocks. The timed words and PCM matched the same
references as in the first experiment. The separate twelve-strike
trace matched as well.

| Conditional group | Host instructions (G) | Host cycles (G) | Median ms | p99 ms | Late / 5,260 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Control | 15.3601 | 5.7799 | 1.135 | 1.7195 | 253 |
| Extended | 15.2050 | 5.6558 | 1.1165 | 1.7855 | 309 |

Host instructions decreased by 1.01% in every pair. Median host
cycles fell by 2.15%. Three pairs recorded fewer late periods with
the extension. The second pair recorded 212 late periods with the
extension and 14 with the control. The aggregate late count and
median p99 increased.

| Run | Periods | Missing | XRuns | Render p99 µs | Attacks | Latency p99 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Control 1 | 4894 | 604 | 19 | 1891 | 12/12 | 8.5254 |
| Extended 1 | 4854 | 1132 | 13 | 2166 | 10/12 | 5.7000 |
| Extended 2 | 4852 | 551 | 12 | 1776 | 12/12 | 12.1018 |
| Control 2 | 4828 | 413 | 20 | 1753 | 12/12 | 8.3027 |
| Extended 3 | 4831 | 449 | 32 | 1738 | 12/12 | 5.6565 |
| Control 3 | 4829 | 519 | 17 | 1861 | 12/12 | 12.3549 |
| Control 4 | 4846 | 413 | 15 | 1759 | 12/12 | 40.4098 |
| Extended 4 | 4903 | 1247 | 16 | 2028 | 12/12 | 33.4844 |

Each of these synchronous dummy JACK runs accepted 28 MIDI events
with zero drops and zero preparation periods. The extended version
missed 3,379 periods versus 1,949 for the control. It detected 46 of
48 attacks versus 48 of 48. The lower instruction count in pattern
playback does not establish a live improvement.

After extracting the group-size calculation into a helper, compile
both object sets again. All 2,952 pattern objects and all 3,212 strike
objects match the timed version byte for byte after removing cache
metadata and digests. Repeat both trace comparisons and the pattern
PCM comparison with the refactored compiler.

For a second workload measure the entire release process, including
startup, without audio output. Pin the twelve-strike replay to CPU 0
and stop at 3,458,712,018 guest cycles. Each invocation loaded 3,070
blocks and compiled zero. Alternate control, extended, extended,
control. Retired host instructions in billions were 76.6805, 76.0854,
76.0853 and 76.6805. Host cycles in billions were 28.5184, 29.0616,
29.4019 and 32.1990.

Repeat two JACK pairs after the refactor on the same isolated server.

| Run | Periods | Missing | XRuns | Render p99 µs | Attacks | Latency p99 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Extended 1 | 4871 | 1404 | 18 | 2194 | 12/12 | 13.4336 |
| Control 1 | 4851 | 1036 | 22 | 2056 | 12/12 | 87.8859 |
| Control 2 | 4869 | 2014 | 25 | 2300 | 10/12 | 50.2492 |
| Extended 2 | 4895 | 1515 | 7 | 2242 | 10/12 | 8.2256 |

Keep the extended groups for the reproducible reduction in work on
both firmware streams and the smaller pattern objects. The last two
pairs show fewer missing periods in total but only one pair improved.
No run met the zero-XRun and uninterrupted-audio requirements.

### Guarded stores in DSP packets

Compare against `7a3be24` with SR-18 `4b3c5aa`, firmware 1.02 and the
diagnostic pattern image `22840d12` on logical CPU 0 of the i5-1135G7.
Use the live PCM filter at 44.1 kHz and periods of 64 frames. Measure
user instructions and cycles in the prepared pass from the first
period with a deadline of at least 457,000,000 cycles through the
last period, including the partial period. Compute the realtime factor
and accumulated delay on the 1,314 full periods only. Compare every
timestamped SPORT0 word and every float PCM byte across builds.

Exercise both store positions with the last packets in `test/isa/bundle.s`.
The first packet must store the old DSP destination, even when a mapped
write observer requests a yield. A failed second store must see the
completed prefix and leave the parallel load and pointer update uncommitted.
Check all six full kernels with cycle counting both enabled and disabled.

The decoder already rejects packets with two stores. The candidate
allows a store through the existing bundle guard unless a load follows
it in the second slot. Pass the packet retry block to the store so
alignment, mapping and write notifications can redirect to the scalar
path before committing memory. Retain the existing interrupt check.

In each run the cache supplied 3,130 blocks without compilation.
The native objects differed for 276 blocks. Total ELF size increased
from 36,434,392 to 36,521,808 bytes. The instrumented runs matched
262,796 timestamped words and 133,509 stereo frames across both builds.
Host instruction counts fell by 1.82%. Median host cycles decreased
by 0.42%, while median p99 rose from 1.495 to 1.819 ms.

| Run | Billion instructions | Billion cycles | Realtime factor | p99 ms | Over budget | Simulated misses | Peak delay ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| control1 | 15.3650 | 5.6356 | 1.259 | 1.506 | 17 | 19 | 0.374 |
| candidate1 | 15.0858 | 5.6924 | 1.243 | 1.878 | 63 | 117 | 4.101 |
| candidate2 | 15.0858 | 5.7224 | 1.243 | 1.89 | 86 | 174 | 2.48 |
| control2 | 15.3650 | 5.7142 | 1.242 | 1.834 | 69 | 127 | 2.78 |
| control3 | 15.3650 | 5.6932 | 1.246 | 1.483 | 15 | 17 | 0.288 |
| candidate3 | 15.0858 | 5.5198 | 1.287 | 1.605 | 26 | 35 | 0.513 |
| candidate4 | 15.0858 | 5.5885 | 1.267 | 1.76 | 54 | 86 | 2.423 |
| control4 | 15.3650 | 5.5807 | 1.272 | 1.461 | 16 | 23 | 0.716 |

Repeat with the unmodified consumer pattern benchmark, starting with
the candidate. Each invocation compares on-demand and prepared output
internally. Use the same caches and reverse the order between pairs.

| Run | Realtime factor | p99 ms | Over budget | Simulated misses | Peak delay ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| candidate5 | 1.302 | 1.388 | 9 | 10 | 0.276 |
| control5 | 1.293 | 1.597 | 24 | 36 | 2.162 |
| control6 | 1.3 | 1.374 | 5 | 7 | 0.348 |
| candidate6 | 1.305 | 1.483 | 15 | 19 | 0.462 |
| candidate7 | 1.26 | 1.5 | 26 | 29 | 0.529 |
| control7 | 1.274 | 1.709 | 49 | 60 | 0.66 |
| control8 | 1.261 | 1.563 | 31 | 42 | 0.474 |
| candidate8 | 1.276 | 1.481 | 17 | 26 | 1.194 |

The unmodified benchmark has fewer late renders and a lower p99 in
three of four pairs. Its median p99 falls from 1.580 to 1.482 ms.
Keep the reduction in host instructions with exact output. The change
in timing depends on the executable, and even the best run exceeded
the period budget on nine renders with the candidate. These measurements
do not establish live JACK performance.

### Grouped register moves in DSP runs

Compare the release build at `fa24c25` with a build that groups moves
to and from accumulator parts, ASTAT and RETS. Run the six full kernels
on CPU 3 in three pairs, reversing the order for the middle pair.
The table reports median retired host instructions per guest instruction
with CCEN off. Both firmware caches were being populated on other
cores, so omit wall time from this comparison. Check all six workloads
again with CCEN enabled, including the 13,209 interrupts in K6.

| Kernel | Control | Grouped | Change | Control native bytes | Grouped native bytes |
| --- | ---: | ---: | ---: | ---: | ---: |
| K1 | 33.801 | 33.782 | -0.06% | 22648 | 23240 |
| K2 | 14.614 | 13.082 | -10.48% | 36712 | 36304 |
| K3 | 16.654 | 16.192 | -2.77% | 28968 | 29016 |
| K4 | 15.764 | 15.764 | +0.00% | 27752 | 27752 |
| K5 | 34.332 | 34.332 | +0.00% | 7592 | 7592 |
| K6 | 35.327 | 35.309 | -0.05% | 22648 | 23240 |

K2 reads the accumulator word between a product and an addition
in both sections of each biquad stage. K3 reads the imaginary
component of a complex product before rounding. K1 and K6 read
the accumulator just once per 64-tap sum. The two kernels grow
by 592 native bytes for a small reduction in retired instructions.

The accumulator fixture checks a negative extension, a full word,
the status write mask and an immediate return through a newly written
RETS. Repeat with a deadline before each instruction, a live hardware
loop ending inside the sequence and an odd return address. Verify
the counter on the faulting return includes only the preceding moves.

Use the same prepared pattern procedure as for grouped packet stores,
with the consumer at `fd78ee9` and its diagnostic image `3463a1eb`.
Run four pairs on CPU 0 with host counters and cross-build output
comparison. Alternate the order between pairs. All runs loaded 3,137
objects with no compilation. Five ELF objects changed. Their combined
effect reduced total ELF size from 36,989,456 to 36,987,560 bytes.
The 262,796 timestamped SPORT0 words and 133,509 stereo frames matched
exactly. Host instructions dropped by 0.80% and median cycles by 0.67%.
The median p99 increased from 1.563 to 1.738 ms.

| Run | Billion instructions | Billion cycles | Realtime factor | p99 ms | Over budget | Simulated misses | Peak delay ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| control1 | 15.2073 | 5.5851 | 1.281 | 1.396 | 7 | 9 | 0.339 |
| candidate1 | 15.0857 | 5.6769 | 1.258 | 1.713 | 49 | 73 | 4.332 |
| candidate2 | 15.0857 | 5.5884 | 1.278 | 1.992 | 36 | 77 | 7.999 |
| control2 | 15.2073 | 5.6081 | 1.275 | 1.784 | 42 | 69 | 1.9 |
| control3 | 15.2073 | 5.5878 | 1.278 | 1.592 | 20 | 28 | 1.189 |
| candidate3 | 15.0857 | 5.5323 | 1.294 | 1.762 | 45 | 75 | 1.965 |
| candidate4 | 15.0857 | 5.4873 | 1.304 | 1.376 | 8 | 8 | 0.216 |
| control4 | 15.2073 | 5.6214 | 1.271 | 1.534 | 24 | 26 | 0.342 |

Repeat with the unmodified consumer benchmark, starting with the
candidate. Each invocation checks both passes internally.

| Run | Realtime factor | p99 ms | Over budget | Simulated misses | Peak delay ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| candidate5 | 1.29 | 1.628 | 45 | 50 | 0.385 |
| control5 | 1.279 | 1.751 | 53 | 75 | 4.06 |
| control6 | 1.31 | 1.355 | 7 | 7 | 0.17 |
| candidate6 | 1.281 | 1.686 | 52 | 65 | 2.598 |
| candidate7 | 1.316 | 1.387 | 5 | 6 | 0.277 |
| control7 | 1.284 | 1.763 | 53 | 89 | 2.177 |
| control8 | 1.273 | 1.516 | 24 | 27 | 0.647 |
| candidate8 | 1.314 | 1.446 | 11 | 16 | 1.561 |

The median realtime factor rose from 1.282 to 1.302. The median p99
fell from 1.634 to 1.537 ms. The direction of the p99 change depends
on the executable. Keep the reduction in retired instructions for the
filter and FFT kernels and the firmware. Even the best candidate run
missed the render budget on five blocks. Live timing remains open.

### Range checks on native transfers

Compare with `25f0b80`. Keep the first guest address and exclusive end
of the sorted spans in their variant. An out-of-range PC can now miss
without reading the span vector. A transfer to the first address can
use the same lower bound for admission. A PC inside a multi-span range
still needs a span search and a decoded instruction boundary check.
Bind the dispatch loop to the same core implementation as its state
and bus for the duration of the call. The public interface and native
entry ABI are unchanged.

Test both compilation and artifact loading with spans supplied in
reverse order at 0x1000 and 0xfffffffc. Check both entries, the gap,
addresses below the lower bound and the exclusive upper bound.

On the i5-1135G7 run twelve pairs of `blackfin-transfers` on CPU 2
with five million blocks per ownership mode. Reverse the order on
even pairs. Report medians of the user-mode hardware counters.

| Mode | Instructions per block, old → new | Cycles per block, old → new |
| --- | ---: | ---: |
| Retain | 226 → 221 | 48.099 → 45.747 |
| Borrow | 200 → 193 | 41.875 → 39.378 |

Repeat the prepared pattern test with SR-18 `c74178e`, firmware 1.02
and diagnostic bank `0cbf1b9b` on CPU 0. Compare the 1,314 full periods
at 64 frames and 44.1 kHz for throughput. The historical p99 and late
counts also include the last partial period. Alternate order on each
pair. In the first four pairs measure user-mode instructions and cycles
across the prepared post-boot interval and save digital output for a
byte comparison across builds. Repeat four pairs with the standard
release benchmark and its internal comparison of the two passes.

| Run | Billion instructions | Billion cycles | Realtime factor | p99 ms | Over budget | Simulated misses | Peak delay ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| old1 | 15.08579 | 5.57143 | 1.262 | 1.734 | 41 | 56 | 1.853 |
| new1 | 14.92578 | 5.4715 | 1.284 | 1.46 | 15 | 20 | 0.378 |
| new2 | 14.92578 | 5.52187 | 1.274 | 1.798 | 65 | 121 | 2.135 |
| old2 | 15.08579 | 5.62401 | 1.253 | 1.954 | 52 | 116 | 9.939 |
| old3 | 15.08579 | 5.4472 | 1.292 | 1.443 | 12 | 13 | 0.404 |
| new3 | 14.92578 | 5.64714 | 1.245 | 1.825 | 74 | 124 | 2.071 |
| new4 | 14.92578 | 5.53505 | 1.272 | 1.462 | 17 | 21 | 0.44 |
| old4 | 15.08579 | 5.52564 | 1.269 | 1.591 | 27 | 39 | 0.544 |

| Run | Realtime factor | p99 ms | Over budget | Simulated misses | Peak delay ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| old1 | 1.237 | 1.817 | 64 | 109 | 2.202 |
| new1 | 1.254 | 1.761 | 35 | 65 | 1.993 |
| new2 | 1.255 | 1.769 | 51 | 82 | 2.208 |
| old2 | 1.24 | 1.648 | 47 | 55 | 0.484 |
| old3 | 1.26 | 1.38 | 8 | 10 | 0.245 |
| new3 | 1.207 | 1.834 | 80 | 135 | 2.356 |
| new4 | 1.265 | 1.48 | 17 | 19 | 0.274 |
| old4 | 1.245 | 1.491 | 18 | 31 | 0.38 |

All runs loaded 3,145 objects without compilation. The 262,796
timestamped SPORT0 words and 133,509 stereo frames matched. Replay
twelve MIDI strikes separately with the unmodified bank `4a5040aa`.
All 748,628 timed words matched through guest cycle 3,458,712,018.
The expanded caches contain 3,408 identical ELF payloads totaling
40,900,096 bytes per build.

The instrumented pattern retired 1.06% fewer instructions and used
0.36% fewer median host cycles. The median realtime factor for the
ordinary benchmark rose from 1.2425 to 1.2545. Its median p99 rose
from 1.5695 to 1.765 ms, while the instrumented median p99 fell from
1.6625 to 1.630 ms. Neither set shows a reliable deadline improvement.

Run the isolated twelve-hit JACK probe with bank `4a5040aa` and the
expanded caches. Use a non-realtime dummy server on CPU 2, client on
CPU 1 and probe on CPU 6 at 44.1 kHz and 64 frames. Each client
preloaded 667 additional blocks, needed zero preparation periods and
received all 28 MIDI events. JACK reported a memory lock warning.
All twelve attacks per run reached −80 dBFS within 100 ms. Measure
attack latency on the JACK frame timeline.

| Run | Periods | Missing periods | XRuns | Render p99 µs | Attack p99 ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| old1 | 4876 | 857 | 11 | 1854 | 4.762 |
| new1 | 4873 | 786 | 16 | 2143 | 11.124 |
| new2 | 4870 | 615 | 17 | 1772 | 6.800 |
| old2 | 4862 | 791 | 14 | 1884 | 8.407 |

Keep the change for the lower transfer cost in both ownership modes
and the smaller instruction count on the firmware workload. The two
new JACK runs lost fewer audio periods and reported more XRuns than
their paired controls. Neither meets the live requirements.

### A transfer following eight guarded instructions

Compare against `6a3d4c1` on the i5-1135G7. When eight eligible
instructions precede a branch or RTS, allow the transfer to retire
with the prefix. The maximum group size remains twelve. The existing
rules for loop boundaries, guarded memory, faults, cycle limits and
forward conditionals still apply. Compare an RTS after eight increments
against single stepping with budgets of 1–14 instructions and deadlines
of 1–24 cycles. Include an active hardware loop ending inside the
prefix. An odd return target must fault at RTS after exactly eight
increments when the loop is inactive.

Run `blackfin-transfers --prefix` on CPU 2 with five million blocks per
ownership mode. Use the same benchmark object with each core and reverse
order on even pairs. The table reports medians over ten pairs.

| Ownership | Original instructions/block | Revised | Original cycles/block | Revised |
| --- | ---: | ---: | ---: | ---: |
| Retain | 325.500 | 295.501 | 70.032 | 63.448 |
| Borrow | 297.500 | 267.500 | 62.900 | 56.845 |

Repeat the SR-18 pattern benchmark on CPU 0 at 44.1 kHz and 64 frames
with consumer `d41358c`. Of 3,145 native objects, 149 changed. Total
ELF size fell from 37,459,440 to 37,453,672 bytes. Prepared runs
loaded the complete cache without compilation. The instrumented
replays produced identical 262,796 timed SPORT0 words and 133,509
stereo frames. Median instruction count fell from 14.92577 billion
to 14.89938 billion, about 0.18%. The first four pairs of instrumented
and ordinary builds overlapped other work including static analysis
and compilation. Their median p99 times moved in opposite directions.

| Series | Original p99 ms | Revised p99 ms | Original realtime factor | Revised |
| --- | ---: | ---: | ---: | ---: |
| Instrumented | 2.1795 | 2.0045 | 1.1715 | 1.1870 |
| Ordinary | 1.9465 | 2.0380 | 1.1885 | 1.1840 |
| Ordinary after builds and analysis | 1.6230 | 1.5260 | 1.2565 | 1.2485 |

The last series used four more pairs with reversed order on alternating
pairs. Median over-budget periods fell from 38.5 to 22.5. None of the
runs met every deadline. Neither median throughput nor p99 consistently
improved across the series.

Repeat the twelve-hit MIDI replay with bank `53bb7fde`. Both builds
reached cycle 3,458,712,025 with byte-identical traces of 748,628 timed
SPORT0 words. Use the resulting caches for a separate isolated JACK
dummy server on CPU 2, emulator on CPU 1 and probe on CPU 6. Run at
44.1 kHz and 64 frames without real-time scheduling. Search for
−80 dBFS in the first 100 ms after each strike on the frame timeline.
The p99 attack latency includes detected strikes only. JACK reported
a memory lock warning.

| Build | Periods | Missing | XRuns | MIDI | Dropped | Preparation periods | Render p99 µs | Attacks | Attack p99 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| old1 | 4887 | 1812 | 12 | 28 | 0 | 0 | 2322 | 10/12 | 6.9698 |
| new1 | 4902 | 1432 | 9 | 28 | 0 | 0 | 2247 | 10/12 | 5.6442 |
| new2 | 4902 | 1292 | 8 | 28 | 0 | 0 | 2251 | 12/12 | 5.6927 |
| old2 | 4864 | 1372 | 10 | 28 | 0 | 0 | 2175 | 12/12 | 14.7807 |

The full-prefix benchmark saves about 30 host instructions per block
and 9–10% of median cycles in both ownership modes. The benefit in
the firmware pattern is much smaller. Both revised JACK runs lost
audio periods and had XRuns. All MIDI events arrived, but two of the
first run's twelve strikes lacked a detected onset. Live qualification
remains open.

### Transfers with a masked interrupt

Compare against `b8a6bc2` on the i5-1135G7. The new
`blackfin-transfers --masked` workload keeps IVG10 latched but masked
for five million two-instruction blocks per ownership mode. The
companion ISA test raises IVG10 before the firmware unmasks it with
STI. Check that it remains pending until the reset handler executes
RTI and that the interrupt return address identifies the user PC.

An initial experiment checked the mask at every native entry and
uncovered transfer. In eight alternating pairs on CPU 2 this reduced
median host cycles per borrowed block from 59.52 to 48.08 with IVG10
pending, but increased them from 40.28 to 48.16 without it. The normal
path gained 19 host instructions per borrowed block. Discard that
version.

Count interrupt service requests across both passes of the SR-18
pattern benchmark with consumer `32594e7`, firmware 1.02 and the
[revised drum bank](https://github.com/Weichwolf/sr18-emu/pull/369)
plus the three-note diagnostic. Of 87,950 calls, 102 found no
unmasked latched bit, 13,694 found global interrupt disable set
with an unmasked bit and none found the timer due. These counts
include startup. The remaining calls still require priority checks.

Move the deadline check into interrupt service so it can skip calling
the timer implementation when nothing is due. Leave the transfer
path unchanged. Repeat both workloads with the same benchmark code
on each core, reversing order on even pairs.

Median cost per block across eight pairs on CPU 2 follows.

| Pending | Ownership | Instructions before | After | Cycles before | After |
|---|---|---:|---:|---:|---:|
| none | retain | 216.5 | 216.5 | 45.79 | 45.69 |
| none | borrow | 188.5 | 188.5 | 41.02 | 41.63 |
| masked | retain | 268.5 | 260.5 | 61.95 | 56.98 |
| masked | borrow | 240.5 | 232.5 | 60.78 | 54.16 |

For the firmware comparison on CPU 0, use matching warm caches
with 3,129 identical ELF payloads each. All four alternating pairs
produced identical traces (262,796 words) and PCM (133,509 frames)
without compilation. Median offline throughput went from 1.280 to
1.294 times real time. Median per-run p99 for 64 frames at 44.1 kHz
went from 1.725 to 1.705 ms, above the 1.451 ms budget. Median
simulated misses went from 66 to 74. The masked case saves eight
instructions, but the pattern shows no reliable real-time gain.

### Dispatch after a successful lookup

Compare `fac045b` with dispatch that enters the selected span in
the same iteration. A successful lookup previously carried the span
through another check of progress and the instruction budget. Lookup
cannot retire instructions. Keep the yield check after installing the
image and the interrupt poll at native entry. Check instruction
exhaustion on a branch, a deadline crossed by the same branch, and
resumption under both ownership modes.

Build both cores with the same transfer benchmark on the i5-1135G7.
Time five million blocks per ownership mode on CPU 2 and reverse
the order on even pairs. The interior case enters at the second
halfword of each independent image. An extra increment at the first
halfword must never execute. The prefix case retains eight increments
and a jump per block. Report medians of eight runs per build.

| Transfer | Ownership | Host instructions before | After | Host cycles before | After |
|---|---|---:|---:|---:|---:|
| Short | Retain | 216.5 | 200.5 | 47.20 | 42.66 |
| Short | Borrow | 188.5 | 172.5 | 42.42 | 38.07 |
| Masked IVG10 | Retain | 260.5 | 242.5 | 59.66 | 56.03 |
| Masked IVG10 | Borrow | 232.5 | 214.5 | 57.72 | 51.70 |
| Interior | Retain | 265.5 | 245.5 | 59.46 | 52.12 |
| Interior | Borrow | 237.5 | 217.5 | 53.74 | 45.88 |
| Eight increments | Retain | 295.5 | 279.5 | 66.33 | 62.25 |
| Eight increments | Borrow | 267.5 | 251.5 | 59.37 | 54.22 |

Use SR-18 consumer `a46f87b`, firmware 1.02 and the three-note
diagnostic ROM `0cbf1b9b` for the pattern comparison. Match the
3,145 cached native object payloads across builds. Pin to CPU 0
and run four pairs in alternating order. Compare the full timestamped
SPORT stream and stereo float output byte for byte against the
control after each timed run.

All eight runs compiled zero blocks and matched 262,796 SPORT words
and 133,509 stereo frames. Median host instructions fell from 14.623
to 14.246 billion and median host cycles from 5.596 to 5.479 billion.
Throughput increased from 1.272 to 1.305 times real time. Median
simulated misses decreased from 56.5 to 43. The median of the four
per-run 99th percentiles increased from 1.775 to 1.903 ms. Individual
p99 values ranged from 1.492 to 2.149 ms before and 1.546 to 1.970 ms
after. The lower instruction count did not establish a latency gain.

For a separate integration check, use the consumer's `d4081faf`
sound bank and a 120-byte drum rehearsal with 3,408 matching cached
objects. Run the emulator on CPU 1 against a dummy JACK server on CPU 2
at 44,100 Hz and 64 frames. The probe on CPU 6 measures from the MIDI
frame to the first stereo magnitude of at least 0.0001. Each run had a
memory lock warning, 28 MIDI events, zero drops, 12 detected attacks and
zero preparation periods during live playback.

| Build in run order | Render p99 (ms) | Missing periods | XRuns | Attack p99 (ms) |
|---|---:|---:|---:|---:|
| Before | 1.853 | 456 | 9 | 10.7154 |
| After | 1.765 | 362 | 9 | 26.3909 |
| After | 1.545 | 274 | 6 | 4.7619 |
| Before | 1.892 | 521 | 11 | 25.9077 |

Both revised runs missed fewer periods, but all four exceeded the
1.451 ms render budget at p99. One revised run met the 5 ms onset
target. Neither met the zero-XRun requirement. Hardware qualification
remains open.

### Inline storage for the first span

Compare against `86292a6` on the i5-1135G7. A native variant keeps
its lowest-address span beside the variant ID. Only additional spans
need a vector allocation. The lookup checks the full range before
the inline span, then searches the sorted remainder. A gap before
the second span still returns a miss. The compiled and reloaded
sparse-image test covers four reverse-ordered spans with an adjacent
pair, internal gaps and an entry near the end of the address space.

Build the same transfer benchmark for each core. Pin it to CPU 2,
use five million blocks per ownership mode and reverse the build
order on even pairs. The table reports median host cycles per block
over eight pairs. A separate native compilation ran on CPU 3.

| Transfer | Retain before | Retain after | Borrow before | Borrow after |
|---|---:|---:|---:|---:|
| Short | 38.45 | 36.60 | 33.93 | 32.09 |
| Masked IVG10 | 53.74 | 52.39 | 49.25 | 49.87 |
| Interior | 52.61 | 49.24 | 47.19 | 44.46 |
| Prefix | 60.20 | 58.52 | 52.97 | 54.20 |

Interior entry retires four fewer host instructions per block under
both ownership modes. The other instruction counts are unchanged.
The borrowed masked and prefix cases took more cycles in this series.

Build a separate SR-18 diagnostic image from the
[401 stereo refit](https://github.com/Weichwolf/sr18-emu/pull/409)
with the three-strike benchmark pattern. Its SHA-256 is
`988c03c49caf07bf3a60531b32ecc7e212f68bb2bcf1effd8da3f9daf5eedeee`.
Run firmware 1.02 on CPU 0 with the same host build settings and
a warm compiler-specific cache. Alternate the builds in four pairs,
reversing the order in the middle two. Each prepared pass matched
the demand run and the independent original-core reference for
262,796 cycle-stamped SPORT0 words and 133,509 stereo float frames.

| Median per run | Before | After |
|---|---:|---:|
| Host instructions (billions) | 13.44320 | 13.44247 |
| Host cycles (billions) | 5.363 | 5.198 |
| Playback speed relative to real time | 1.3255 | 1.3695 |
| Render p99 (ms) | 1.8545 | 1.5305 |
| Simulated missed periods | 148.5 | 30.5 |

The four revised runs missed 34, 27, 43 and 3 simulated periods.
The CPU cycle reduction is about 3.1% in this series. The timing
measurements vary across runs and still exceed the 1.451 ms
budget at the median p99. This benchmark cannot certify a live host.

### Masked interrupt polling

Compare `0250e8e` with the mask check at dispatch, retirement and
grouped memory operations. Run `blackfin-transfers` on CPU 2 eight times
per build and case, reversing the order each pair. Each ownership mode
runs five million blocks. Report median retired host instructions per
block. Static analysis ran concurrently, so instruction counts are
more useful than elapsed time here.

| Case | Retain before | Retain after | Borrow before | Borrow after |
|---|---:|---:|---:|---:|
| Short | 184.5 | 186.5 | 156.5 | 158.5 |
| Masked IVG10 | 226.5 | 186.5 | 198.5 | 158.5 |
| Interior | 240.5 | 242.5 | 212.5 | 214.5 |
| Prefix | 268.5 | 270.5 | 240.5 | 242.5 |

The masked case saves 40 instructions per block. The other cases pay
two additional instructions. With the extra mask check Clang initially
left `PreparedBlock::run_entered` out of line, costing 177.5 instructions
for a borrowed short block. Inlining that internal helper recovers 19.

In a separate firmware 1.02 replay, the masked timer stayed latched
from frame 430208. Over 161 groups of 100 subsequent 64-frame periods,
the median retired host instruction count fell from 1.431 to 1.052
billion. The median before that transition rose from 1.044 to 1.052
billion. The stereo reference and sampled guest counters, PC and event
registers were identical between builds. See the
[replay protocol](https://github.com/Weichwolf/sr18-emu/issues/412).

### Primary variant storage and secondary transfers

Compare `4e4766d` with a trial that moves the first prepared variant
into the image header and stores the remaining variants separately.
This saves one allocation in the single-variant case. The trial favors
the first variant ID and the first instruction of the primary span.
Keep both compiler hints in the trial. Without them the short borrowed
case takes 159.5 retired instructions per block.

Use logical CPU 2, eight pairs with alternating order and five million
blocks per mode. Use the existing transfer workloads and add
[`--secondary`](../test/bench/README.md#native-transfers) to exercise
a successful lookup past a different first variant. Each pair uses
the same benchmark source. The table reports median host counts per
block for borrowed images.

| Case | Original instructions | Trial instructions | Original cycles | Trial cycles |
|---|---:|---:|---:|---:|
| Short | 158.5 | 157.5 | 32.02 | 30.80 |
| Masked IVG10 | 158.5 | 157.5 | 32.28 | 31.95 |
| Interior | 214.5 | 225.5 | 44.07 | 47.35 |
| Prefix | 242.5 | 241.5 | 51.98 | 52.92 |
| Secondary variant | 167.5 | 166.5 | 33.74 | 33.90 |

With ownership retained at each transfer the instruction deltas are
identical. Secondary lookup in that mode changed from 195.5 to 194.5
instructions and from 38.78 to 38.31 cycles.

For the consumer test use [SR-18 PR 419](https://github.com/Weichwolf/sr18-emu/pull/419),
firmware 1.02, the second packet sweep at origin 192128, and warm
compiler-specific caches. Pin the reference process to CPU 1. Replay
in original, trial, trial, original order. Exclude boot from the
per-period wall times. All 23,052 guest observations match in frame,
cycles, instructions, PC and the three event registers. Every run has
zero compilations and identical PCM over 1,475,264 stereo frames,
SHA-256 `e607625f0824d982bce83e0f2d23a6b08eda25563b0084516b44e68edcd8231f`.

| Run | Render seconds | Render p99 (ms) | Periods over 64/44100 s |
|---|---:|---:|---:|
| Original 1 | 24.9544 | 1.772 | 534 |
| Trial 1 | 24.7597 | 1.800 | 639 |
| Trial 2 | 24.7648 | 1.583 | 419 |
| Original 2 | 24.7734 | 1.630 | 484 |

Discard the layout trial. Its mean render time decreased by 0.41%,
but it added eleven instructions to interior transfers and showed
no consistent reduction in deadline misses. These are offline render
durations. The test does not measure JACK XRuns.

### Mapped stack register transfers

The packed push and pop instructions access contiguous words. For
an aligned set within one mapped window, resolve the host address
once and emit the loads or stores at constant offsets. Preserve
the per-word path for faults, cross-window accesses and writes
that can trigger a mapped notification.

On the i5-1135G7, compare the same benchmark and release flags
against main in A B B A order on CPU 3. Four million laps take
0.155–0.157 seconds with the original code and 0.060–0.070
seconds with grouped access. The direct path retires 209 host
instructions per lap, down from 536. With all stack writes
watched, the respective wall times are 0.285–0.296 and
0.250–0.258 seconds. The watched pushes take the per-word path
while the corresponding pops use the grouped read path. Both
runs deliver all 56,000,000 notifications in the same order.

The SR-18's ten-second Rock01 trial matches every SPORT word.
In a separate eight-second, 64-frame dense playback comparison
with background jobs paused, all four runs match guest progress,
interrupt state and PCM. The control medians are 1.887–1.912 ms
per period and the grouped access medians are 1.807–1.811 ms.
The dense test still exceeds the 1.451 ms period budget.

## Unobserved RAM writes

The stack benchmark also binds an overlapping watch to a RAM
region with `notify_writes` disabled. Each mode checks the same
register saves and restores. The opted-out region delivers zero
notifications. The observed case delivers each word after it is
written and in guest order.

Two Release runs of four million laps on logical CPU 1 used
212.001 host instructions per lap outside the watch,
202.000 with notifications disabled and 767.000 inside the watch.
The preceding register-set implementation used 209.001 outside
the watch and 722.000 inside it. The observed paths pay for the new
region check. These comparisons use retired instruction counts.

Compare the merged register-set path on dense Rock01 with the
same path explicitly opting out for the SR-18 scratchpad and L1
data SRAM. Keep the SDRAM watch enabled. Two alternating pairs
on logical CPU 1 use 5,512 periods each and compile zero new
blocks. All PCM and guest progress match. Median render time
falls from 1.868–1.871 ms to 1.685–1.696 ms. The 99th percentile
ranges overlap at 2.894–3.228 ms and 2.693–3.074 ms respectively.
The candidate still exceeds the 1.451 ms budget in most periods.

## Longer hardware loop grants

The four-stage K2 biquad uses a 50-instruction hardware loop. The test
build increased the limit from 32 to 64 eligible instructions per
straight-line turn with the existing instruction, cycle, interrupt and
RAM checks. A test fixture exercised a 35-instruction turn, a deadline
that stopped before its load and a later load fault with both RAM lookup
modes.

Compare Release builds against `9018f4c` on logical CPU 3 with the same
host and compiler as above. Use two alternating pairs and report the
mean of both three-execution medians for each build.

| K2 biquads | Before | With longer grants |
| --- | ---: | ---: |
| Execution time | 35.54 ms | 28.75 ms |
| Host instructions per guest instruction | 11.879 | 8.473 |
| Native text | 40,480 bytes | 46,720 bytes |

K1 and K3–K6 have identical native sizes and retired host instruction
counts. Full runs preserve the output and nominal progress of all six
kernels with the cycle counter off and on, including all 13,209 K6
interrupts. The earlier CPU12 and DSP56300 K2 results on this host were
130.75 and 12.54 ms, respectively, with the numeric formats and settings
listed in the shared comparison.

Replay SR-18 firmware 1.02 from the same dense 2,413-message MIDI capture
at 44.1 kHz in 64-frame periods. Each build preloads its own artifacts and
uses the same five linked regions. All four measured runs match 494,208
stereo frames bit for bit and preserve all 7,722 guest state samples.
No blocks compile during the measured interval. The two control render
p99 timings are 2.123 and 2.385 ms. The two revised timings are 2.391 and
2.467 ms. In a separate pair with matching inventories of 4,062 cached
artifacts, total render time is 9.956 s before and 9.752 s after. The
same pair gives 2.362 and 1.997 ms at p99. The timing varies across
the series and remains above the 1.451 ms period budget.

In two live pairs with the matched cache inventories, the control uses
1.937–1.942 ms at p99 and misses 1,444–1,608 periods. The revised build
uses 2.066–2.141 ms at p99 and misses 2,232–2,569 periods. Both builds
have JACK XRuns and one capture per build receives fewer than the 2,413
sent MIDI messages. Keep the 32-instruction limit because the longer
grants cause more missed periods in both live comparisons.

## Linked native span lookup

Replay the same dense 2,413-message SR-18 firmware 1.02 capture twice per
build in alternating order on logical CPU 3. Prepare the same 12 linked
regions and reuse the same warmed artifact inventory for this prototype
comparison. All 494,208 stereo frames match after aligning the 20- and
28-frame presentation leads, and all 7,722 guest state samples match
exactly. No blocks compile during the measured interval.

| Measurement | Sorted lookup | Indexed lookup |
| --- | ---: | ---: |
| Total render time | 9.328–9.363 s | 9.009–9.196 s |
| Render p99 | 2.096–2.331 ms | 1.925–1.942 ms |
| Host instructions per run | 211.744 billion | 209.736 billion |

Repeat at 44.1 kHz and 64 frames with the JACK MIDI source and stereo
capture. Match the artifact inventory, renderer priority and CPU placement
across all four runs. The host period budget is 1.451 ms.

| Live measurement | Sorted lookup | Indexed lookup |
| --- | ---: | ---: |
| Renders over budget | 916–923 | 527–752 |
| Missing audio periods | 956–1,064 | 454–1,039 |
| Render p99 | 2.031–2.101 ms | 1.943–2.191 ms |
| JACK XRuns | 37–79 | 26–33 |

Both indexed runs finish fewer renders over budget. The live p99 ranges
overlap, and every run has XRuns. One indexed capture receives all 2,413
MIDI events without loss, while the other receives 2,409. A second
prototype that also encoded entry validity in the span table preserved
all PCM and guest state but retired 2.0% more host instructions than the
span-only index with essentially the same total render time.

Rebuild with the source-generated compiler identity and a fresh AOT
inventory. The first and second dense offline runs both match the
reference PCM and all 7,722 state samples, with no native compilation
during measurement. The second run uses 9.188 s of render time and a
2.151 ms render p99. At real-time priority 1, the rebuilt JACK renderer
receives all 61 events in the two-kit replay and records 38 XRuns, 472
missing periods and a 1.947 ms render p99. The dense live replay receives
2,410 of 2,413 events and records 49 XRuns, 905 missing periods and a
2.096 ms render p99. Neither live replay compiles while JACK is active.

## Zero-length circular address trial on Apple A18 Pro

An AArch64 candidate skipped the circular address calculation when the
live DAG length register was zero. Compare with `352c574` using two
alternating A/B/B/A Release sets of the SR-18 six-second dense MIDI replay,
with original firmware and sample bank, 48-frame renders, a warm AOT cache,
and twelve linked native regions. The values below are process CPU seconds
followed by render p99 in milliseconds. Other workloads shared the host.

| Set | Control A1 | Candidate B1 | Candidate B2 | Control A2 |
| --- | ---: | ---: | ---: | ---: |
| 1 | 3.564 / 1.507 | 5.399 / 2.423 | 3.911 / 1.079 | 3.528 / 0.991 |
| 2 | 3.625 / 1.124 | 3.424 / 0.782 | 3.633 / 1.425 | 6.685 / 2.354 |

All eight replays reproduce 288,000 stereo PCM frames, 520,834 timestamped
SPORT words and 6,000 guest state samples byte for byte from the same
reference. All complete without new native compilation. The candidate
shows no repeatable speedup across the two sets. The production compiler
keeps the existing DAG calculation.

## Global value numbering trial on Apple A18 Pro

Run LLVM global value numbering after local common subexpression
elimination and instruction combining, with partial redundancy insertion
disabled. The full K1–K6 checks preserve output, guest instructions,
cycles and interrupt delivery with the architectural cycle counter on
and off. Two alternating kernel pairs raise mean preparation time by
43–57 percent across the six workloads. K5 improves from 23.19 to
21.43 ms, while K2 rises from 51.91 to 59.30 ms on the shared host.

Use the same twelve linked regions and the six-second dense SR-18 MIDI
score after loading each compiler's warm cache. Two alternating sets
match all stereo PCM, SPORT timestamps, full core checkpoints and
final board RAM and flash byte for byte. Values below are process CPU
seconds followed by render p99 in milliseconds.

| Set | Control A1 | Candidate B1 | Candidate B2 | Control A2 |
| --- | ---: | ---: | ---: | ---: |
| 1 | 3.824 / 0.942 | 3.615 / 0.833 | 3.648 / 1.242 | 4.128 / 1.132 |
| 2 | 3.645 / 0.930 | 3.548 / 1.255 | 3.725 / 0.846 | 3.666 / 1.267 |

Mean CPU time falls by 8.7 and 0.5 percent in the two sets. The 48-frame
CoreAudio candidate delivers all 1,054 MIDI packets with zero drops,
five underruns, and 0.804 ms render p99. Keep the current pass pipeline
for the general core given the preparation cost and inconsistent gains.

## Scoped RAM alias metadata trial on Apple A18 Pro

Keep memory windows overlapping architectural State on the scalar bus.
Annotate validated native RAM loads and stores as disjoint from direct
accesses to State. MMIO views and runtime calls remain observable. The
memory regression maps RAM onto a guest register and compares the read
and write order with both native window selection modes. All 34 Release
checks in the SR-18 consumer build pass.

Two alternating kernel pairs lower K3 from 7.24 to 6.48 ms and K5 from
16.51 to 11.72 ms. The other four kernels change by less than 4 percent.
Three alternating dense SR-18 sets preserve all six benchmark artifacts
with twelve linked regions and zero warm compilations. The third set
requests interactive host QoS for both binaries to reduce placement
variation. Values are process CPU seconds and render p99 in milliseconds.

| Set | Control A1 | Candidate B1 | Candidate B2 | Control A2 |
| --- | ---: | ---: | ---: | ---: |
| 1 | 6.219 / 2.317 | 5.932 / 2.143 | 5.965 / 3.070 | 6.161 / 2.382 |
| 2 | 4.899 / 1.319 | 5.830 / 2.174 | 5.957 / 2.687 | 6.178 / 2.646 |
| 3 | 5.027 / 1.488 | 6.027 / 2.846 | 6.021 / 3.697 | 5.881 / 3.303 |

The 48-frame CoreAudio candidate delivers all 1,054 MIDI packets with zero
drops, one underrun and 0.933 ms render p99. Keep the existing lowering
for the dense replay given the mixed application results.

## Bounded hardware loops with a conditional exit

Compare with `bdb9a45` on Apple A18 Pro. A synthetic hardware loop reads
`CYCLES` and `CYCLES2` before testing its exit condition. In two alternating
pairs with three warm executions per run, the control medians are 398.73
and 412.56 ms. The candidate medians are 113.69 and 117.44 ms, giving
3.51× the control throughput for this loop. Each run retires 176,453,208
instructions and 180,000,000 cycles with the same register values, PC and
hardware loop counter.

The instruction tests compare the whole architectural state against
single stepping at each of forty deadlines. They cover both prediction
encodings, enabled and disabled cycle counting, counter overflow, an
early exit, count exhaustion, a mapped access fault and a host RAM
mapping that aliases the cycle counter.

On the original dense SR-18 firmware replay, the warm builds preserve
PCM, SPORT timestamps, full core snapshots, RAM and flash at the same
linked-region plan. These sets do not show a repeatable overall change
in render speed on the shared host. Values are mean process CPU seconds.

| Order | Control | Candidate |
| --- | ---: | ---: |
| A/B/B/A | 4.674 | 5.322 |
| B/A/A/B | 6.099 | 5.954 |
| A/B/B/A | 3.577 | 3.684 |

A separate diagnostic replay that samples at varying cycles within each
render boundary still matches the six comparison artifacts. The sampled
cycle-reading loop accounts for 62 of 6,000 guest PC samples. Its regular
render-boundary frequency overstates its share of guest execution.

All 34 Release tests in the consumer build pass. In a paired CoreAudio
replay at 48 kHz and 48 frames, both builds deliver all 1,054 MIDI
packets with zero drops or underruns. Render p99 is 0.776 ms for the
control and 0.754 ms for the candidate. A prior candidate run on the
busier host records eight underruns with all packets received.

## Deferred architectural cycle counter on Apple A18 Pro

The trial accumulates architectural cycle-counter increments in a native
local while updating nominal progress at each retirement. It publishes
the architectural counter before direct counter access, configuration
changes, callbacks and native exits. RAM mappings and register views
that alias architectural state use the scalar path. The instruction
checks cover aliased memory and register views and the counter observed
inside a mapped-write callback.

Eight warm runs of the six-second dense SR-18 score match reference
stereo PCM, SPORT timestamps, guest and core checkpoints, final RAM and
flash. All use twelve linked regions and do zero native compilations.
Times are means for each pair.

| Order | Control wall | Trial wall | Control CPU | Trial CPU | Control render p99 | Trial render p99 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| A/B/B/A | 3.471 s | 3.466 s | 3.469 s | 3.392 s | 0.957 ms | 1.190 ms |
| B/A/A/B | 3.695 s | 3.484 s | 3.692 s | 3.479 s | 1.260 ms | 1.220 ms |

Kernels K1, K2, K4 and K6 take 4–18 percent less time with counting
enabled. K3 takes 21 percent more and K5 takes 4 percent more. In the
paired CoreAudio replay at 48 kHz and 48 frames, both builds deliver
all 1,054 MIDI packets with zero drops. The control records 14 underruns
and 0.771 ms render p99. The trial records three underruns and 0.726 ms
render p99. Keep the existing retirement path given the kernel
regressions and the small gains in the full replay.

## Longer guarded instruction groups on Apple A18 Pro

The trial applies a sixteen-instruction limit uniformly to eligible runs.
It preserves entry at known branch targets, the hardware-loop boundary
checks, and scalar retries after the completed prefix of a memory group.
The candidate's rehearsal learns a different grouping of twelve regions.
For timing, both compilers use the control's plan and their own warm
artifacts so that region placement stays fixed.

All eight runs reproduce the same PCM, SPORT timestamps, guest and core
checkpoints, final RAM and flash with zero native compilations. Times
are means for each pair.

| Order | Control wall | Trial wall | Control CPU | Trial CPU | Control render p99 | Trial render p99 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| A/B/B/A | 2.488 s | 2.501 s | 2.486 s | 2.492 s | 0.578 ms | 0.603 ms |
| B/A/A/B | 3.122 s | 3.072 s | 3.065 s | 3.043 s | 0.910 ms | 0.949 ms |

The fastest individual run uses the production grouping, rendering six
seconds in 2.418 seconds (2.481× real time) with a 0.540 ms render p99.
All 34 Release tests in the consumer build pass with the trial.
The 48-frame CoreAudio trial delivers all 1,054 MIDI packets with zero
drops or underruns and a 0.716 ms render p99. Keep the existing group
limits given the similar throughput and higher mean render p99.

## Lowering adjacent linked spans on Apple A18 Pro

Split the cycle-counter hardware loop fixture at an instruction inside
the loop. Both builds link the two adjacent spans. Shared lowering now
sees the complete loop body and can grant multiple turns. The medians
over six executions fall from 415.04 to 77.05 ms, giving 5.39× the
control throughput for this fixture. Both builds retire 176,453,208
instructions and 180,000,000 cycles with the same tested register values.
The instruction suite compares the full core state at instruction and
cycle boundaries and checks both spans' entry maps and sizes.

The warm dense SR-18 reference uses the same twelve linked regions and
reproduces all six comparison artifacts in both alternating sets. There
are zero native compilations during timing. Times are means for each pair.

| Order | Control wall | Shared lowering wall | Control CPU | Shared lowering CPU | Control render p99 | Shared lowering render p99 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| A/B/B/A | 3.662 s | 3.777 s | 3.660 s | 3.774 s | 1.218 ms | 1.317 ms |
| B/A/A/B | 3.770 s | 3.767 s | 3.767 s | 3.764 s | 1.294 ms | 1.250 ms |

All 34 Release tests in the consumer build pass. At 48 kHz and 48 frames,
CoreAudio delivers all 1,054 MIDI packets with zero drops or underruns
and a 0.800 ms render p99.

## Native grants for backward conditional loops

The trial batches complete turns of a backward conditional branch.
It follows forward skips within the body and retires the exact prefix
before taking an unexpected path or retrying a RAM access. Instruction
tests compare whole core state with single stepping across 256 cycle
deadlines and cover counter overflow, a forward skip's fallthrough,
normal loop exit and an access beyond mapped RAM.

In a synthetic read-only loop with two conditional branches, the
medians over six executions are 71.77 ms for the control and 50.41 ms
for the trial, yielding 1.42× the control throughput. Both retire
60,000,000 instructions and 180,000,000 cycles with the same registers.

All eight warm dense SR-18 runs reproduce the same PCM, SPORT timestamps,
guest and core checkpoints, final RAM and flash. Both compilers use the
same twelve linked regions and do zero native compilations during timing.
Times are means for each pair on the shared host.

| Order | Control wall | Trial wall | Control CPU | Trial CPU | Control render p99 | Trial render p99 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| A/B/B/A | 3.560 s | 3.708 s | 3.559 s | 3.705 s | 1.213 ms | 1.277 ms |
| B/A/A/B | 3.799 s | 3.673 s | 3.794 s | 3.671 s | 1.339 ms | 1.242 ms |

All 34 Release tests in the consumer build pass. CoreAudio at 48 kHz
and 48 frames delivers all 1,054 MIDI packets with zero drops or underruns
and a 0.736 ms render p99. Keep the existing lowering given the mixed
results over the complete reference replay.

## Deriving the native cycle counter from nominal progress

Derive increments from the last publication cycle instead of maintaining
a second count at every retirement. The instruction tests cover counter
reads and wrap, State-aliasing RAM and register views, and a mapped-write
observer that advances nominal progress. All 34 Release tests in the
consumer build pass.

Kernels K1, K2, K3, K4 and K6 with counting enabled take 4–17 percent
less time in an alternating comparison. K5 takes 6 percent more. The
three warm dense SR-18 sets preserve all six reference artifacts using
the same twelve linked regions and zero warm compilations. Times are
means for each pair on the shared host.

| Order | Control wall | Trial wall | Control CPU | Trial CPU | Control render p99 | Trial render p99 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| A/B/B/A | 3.544 s | 3.329 s | 3.543 s | 3.321 s | 1.036 ms | 1.004 ms |
| B/A/A/B | 3.507 s | 3.305 s | 3.499 s | 3.301 s | 1.149 ms | 0.920 ms |
| A/B/B/A | 3.705 s | 3.566 s | 3.689 s | 3.557 s | 1.206 ms | 1.002 ms |

At 48 kHz and 48 frames, every paired CoreAudio run delivers all 1,054
MIDI packets with zero drops. The control runs record zero underruns and
0.729 and 0.632 ms render p99. The trial records two underruns with
0.688 ms render p99 in one run and zero underruns with 0.649 ms render
p99 in the other. An earlier trial on the busier host records 25 underruns
and a 1.082 ms render p99.

## Keeping native data registers in SSA

The trial keeps eight data registers in native SSA and publishes them at
callbacks and native exits. It reloads them after callbacks can update
architectural state. Instruction tests cover a read callback observing a
prior register update and changing another register before execution
resumes. A mapped-write notification also changes a data register.

The CCEN kernels K2–K5 take 10–29 percent less time. K1 and K6 take about
2 percent more time. The eight dense SR-18 reference runs reproduce all
six artifacts with the same twelve linked regions and zero warm
compilations. Times are means for each pair.

| Order | Control wall | Trial wall | Control CPU | Trial CPU | Control render p99 | Trial render p99 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| A/B/B/A | 3.469 s | 3.946 s | 3.457 s | 3.940 s | 1.042 ms | 1.118 ms |
| B/A/A/B | 3.304 s | 3.846 s | 3.298 s | 3.828 s | 0.894 ms | 1.165 ms |

At 48 kHz and 48 frames the trial delivers all 1,054 MIDI packets with
zero drops, 11 underruns and a 0.778 ms render p99. Keep the existing
lowering given the higher wall time in both full-score comparisons.

## Native publication of guest PC and cycle progress

The native function publishes PC and nominal cycles with the architectural
counter before callbacks and exits. The regression checks that a mapped
write observes the exact guest instruction PC and cycle. It also checks
that changes to nominal progress inside that callback do not change the
architectural counter. All 34 Release tests in the consumer build pass.

In the timed CCEN kernel comparison, K1–K6 take 0.9–10.2 percent less
time. All paired warm SR-18 reference runs reproduce the same PCM, SPORT
timestamps, guest and core checkpoints, final RAM and flash with zero
native compilations and the same twelve linked regions. Times are means
for each pair.

| Order | Control wall | Trial wall | Control CPU | Trial CPU | Control render p99 | Trial render p99 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| A/B/B/A | 3.120 s | 3.176 s | 3.116 s | 3.174 s | 0.772 ms | 0.728 ms |
| B/A/A/B | 3.688 s | 3.356 s | 3.674 s | 3.352 s | 1.239 ms | 0.943 ms |
| A/B/B/A | 3.119 s | 3.099 s | 3.074 s | 3.097 s | 0.989 ms | 0.670 ms |
| A/B with interactive host QoS | 3.613 s | 3.556 s | 3.611 s | 3.554 s | 1.246 ms | 1.225 ms |

The candidate's 48-frame CoreAudio run delivers all 1,054 MIDI packets
with zero drops or underruns and a 0.683 ms render p99.

## Retaining event deadlines inside native execution

The trial retains the timer deadline, pending unmasked interrupt state
and combined group budget between native callbacks. The instruction
checks cover timer expiry, unmasking a pending interrupt and an interrupt
latched by a memory read callback.

With counting enabled, K1–K3 and K6 take 6–9 percent less time. K4 and
K5 take about 3 percent more time. All eight dense SR-18 reference runs
match all six reference artifacts using the same twelve linked regions
and zero compilations during timing. Times are means for each pair.

| Order | Control wall | Trial wall | Control CPU | Trial CPU | Control render p99 | Trial render p99 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| A/B/B/A | 3.476 s | 3.725 s | 3.475 s | 3.721 s | 1.213 ms | 1.327 ms |
| B/A/A/B | 3.576 s | 3.658 s | 3.573 s | 3.656 s | 1.226 ms | 1.285 ms |

At 48 kHz and 48 frames the trial delivers all 1,054 MIDI packets with
zero drops, four underruns and a 0.737 ms render p99. All 34 Release tests
pass in the consumer build. Keep the existing
lowering given the wall-time increase in both dense comparisons.

## Keeping arithmetic status in native SSA on Apple A18 Pro

The trial represents ASTAT as an LLVM SSA value and publishes it
with the PC and cycle counter at callbacks and exits. A mapped write
callback observes the guest condition flag and sets a new ASTAT value
that remains visible on return. All 34 consumer Release tests pass.

In the timed CCEN kernel comparison, K1–K6 take 2–36 percent less time.
Eight warm runs of the six-second dense SR-18 replay reproduce the same
stereo PCM, SPORT timestamps, guest and core checkpoints, final RAM and
flash. Each uses the same twelve linked regions and compiles no code
during timing. Times are means of the two runs per build in each order.

| Order | Control wall | Trial wall | Control CPU | Trial CPU | Control render p99 | Trial render p99 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| A/B/B/A | 4.081 s | 3.882 s | 4.032 s | 3.867 s | 1.345 ms | 1.435 ms |
| B/A/A/B | 3.750 s | 3.774 s | 3.745 s | 3.765 s | 1.312 ms | 1.342 ms |

At 48 kHz and 48 frames the trial delivers all 1,054 MIDI packets with
zero drops or underruns, one device-clock discontinuity and a 0.855 ms
render p99. Keep the existing lowering because render p99 rose in both
orders and the throughput gain varied with run order.

## Aggressive LLVM machine code generation on Apple A18 Pro

Set LLVM 19's machine code optimization level to `Aggressive` while
keeping the existing IR passes. In the timed CCEN kernel comparison,
K1–K3 take 5–13 percent less time and K4–K6 take 2–12 percent more time.
The compiled kernel objects are 2.8–4.6 percent larger.

The eight warm dense SR-18 replays preserve all six reference artifacts
with the same twelve linked regions and zero compilations during timing.
All 34 consumer Release tests pass. Other workloads were active on the
Mac. Times are means of the two runs per build in each order.

| Order | Control wall | Trial wall | Control CPU | Trial CPU | Control render p99 | Trial render p99 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| A/B/B/A | 6.308 s | 6.709 s | 6.065 s | 5.885 s | 2.443 ms | 3.896 ms |
| B/A/A/B | 7.045 s | 8.886 s | 6.179 s | 6.636 s | 4.271 ms | 7.862 ms |

At 48 kHz and 48 frames the trial delivers all 1,054 MIDI packets with
zero drops, 28 underruns and a 1.086 ms render p99. Keep the existing
machine code optimization level given the higher wall time and render
p99 in both orders.

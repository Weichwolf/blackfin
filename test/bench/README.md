# BF531 benchmark kernels

```sh
cmake --preset release
cmake --build --preset release --target blackfin-kernels
build/release/test/bench/blackfin-kernels
```

Select `K1` through `K6`, or use `all` for the complete suite. `--full-check`
executes the full workloads once and verifies their results. `--check`
uses smaller workloads for CTest. Full workloads retire at least ten million
Blackfin instructions. They use the public [core](../../include/blackfin/core.hpp)
and [memory](../../include/blackfin/memory.hpp) interfaces.

Pass `--ccen` with any workload to enable the guest cycle counter before
execution. This starts CYCLES at `0xfffffff0` to exercise the carry into
the live high word even in the short tests. The default uses the reset
configuration with counting disabled. Both modes verify the counter and
the unchanged CYCLES2 read latch against each kernel's expected cycle
count outside the timed interval. K6 includes cycles spent in the handler.
Keep the two CSV outputs separate when comparing the modes.

```sh
build/release/test/bench/blackfin-kernels --ccen --full-check
build/release/test/bench/blackfin-kernels all --ccen
```

| Kernel | Workload | Verified results |
| --- | --- | --- |
| K1 | 64-tap causal FIR over 256 blocks of 1,024 samples | All Q1.15 samples and the contract SHA-256 |
| K2 | Four transposed direct-form-II biquads over the same input | All Q1.15 outputs, eight final delays and both contract hashes |
| K3 | 512 radix-2 256-point complex FFTs | All packed output words from every transform |
| K4 | 1,048,576 transitions through an eight-entry call table with nested subroutines | Checksum, final state, last handler and return stack |
| K5 | Copy 4,096 32-bit words with a running checksum over 1,024 passes | Complete destination and wrapping checksum |
| K6 | K1 with a run deadline every 256 cycles and IVG10 every 4,096 cycles | K1 output and hash, exact interrupt count and retired progress |

All kernels check RAM and nominal instructions and cycles. K1 and K2 keep
filter history across every block boundary. Their independently computed
Q1.15 results are checked against the same digests as CPU12, DSP56300, ARMv5 and
SHARC. K3 uses the ARMv5 twiddle and scaling convention. The BF531 walks a
bit-reversal table and a precomputed butterfly schedule, using 16-bit MACs
and zero-overhead hardware loops. Its C++ reference computes the bit reversal
and butterfly indices independently. K4 uses 32-bit wrapping arithmetic.
The portable reference and twiddles are adapted from the ARMv5 benchmark
suite. [CPU12 benchmark contract](https://github.com/Weichwolf/cpu12/blob/5f909df4df6e07c5948b248183ae6653af613802/doc/core-contract.md#8-common-benchmarks) · [ARMv5 reference](https://github.com/Weichwolf/armv5/tree/d876416/test/bench)

The release CSV reports the median of three warm executions, guest instruction
throughput, the ratio to the separately compiled Clang O3 C++ reference,
compilation and native-artifact reload times, and native code and artifact
sizes. Preparation, memory initialization and result validation are outside
execution timing. K6 includes the owner's deadline calls and interrupt
requests. Linux hardware counters cover the execution owner's user thread
and scale by the enabled/running ratio when multiplexed. Fields show `NA`
when hardware counts are unavailable. Pin to one CPU for comparisons where
supported. Firmware replay and JACK deadline measurements belong to the
consumer.

The authored [assembly](kernels.s) is checked in alongside its generated
[byte fixture](program.hpp). To regenerate with GNU Binutils 2.42 and Clang 19:

```sh
python3 test/bench/encode.py bfin-elf-as bfin-elf-objcopy clang-format-19
```

## Native transfers

```sh
cmake --build --preset release --target blackfin-transfers
build/release/test/bench/blackfin-transfers
```

Run five million two-instruction blocks alternating between two
separately prepared images. The first image is installed before timing.
Every subsequent transfer goes through the public lookup callback.
The CSV reports elapsed seconds and host counters per executed block
for retaining each image and borrowing the images until return. Empty
counter fields indicate that hardware counters were unavailable.
Preparation and result checks are outside the timed interval.

Both runs must reach the cycle deadline at the first PC with the expected
R0 and retired instruction count. CTest uses `--check` to run 1,000
blocks in each mode. See the [transfer measurements](../../doc/benchmarks.md#direct-entry-after-a-native-transfer)
for the instruction bytes and comparison against direct entry.

Use `blackfin-transfers --prefix` for a full eight-instruction prefix
before each jump. The two blocks begin at 0x1000 and 0x1020. Each
executes eight increments of R0 and one short jump, retiring nine
instructions in thirteen guest cycles. The check covers both image
ownership modes and expects 40,000,000 increments in the full run.

Use `blackfin-transfers --masked` to latch IVG10 with the reset
interrupt mask before timing. Neither image enables it. Check that
the bit is still latched at the end, in addition to the normal PC,
register and progress checks. The option combines with `--prefix`
and `--check`. Compare the same executable without `--masked` to
measure transfers without a pending event.

Use `blackfin-transfers --interior` to exercise lookup at a decoded
instruction inside a span. Each image starts two bytes before the
jump destination with an extra `R0 += 1`. Neither that instruction
nor its cycle may retire. The same PC, R0 and progress checks apply
in both ownership modes. Combine with `--prefix` or `--masked` to
measure interior transfers under those conditions.

Use `blackfin-transfers --secondary` to place the requested variant
(ID 0) second in each image. The first variant (ID 1) contains only
an increment. It cannot reach the other image. This isolates the
cost of lookup beyond the first variant and checks the same cycle
deadline, PC and instruction count in both ownership modes. Combine
with `--interior`, `--prefix` or `--masked` to exercise those paths.

## Stack register sets

```sh
cmake --build --preset release --target blackfin-stack
build/release/test/bench/blackfin-stack
```

Save and restore R7:R0 and P5:P0 in one guest instruction per
direction. Increment R0 once per lap and execute four million laps.
Run the same program with a disjoint watch range and with the
entire stack watched. The CSV reports host instructions and
cycles per lap. Verify the stack pointer, register values, stack
words and notification counts after both runs. CTest uses 1,000
laps, checks notification order and checks partial writes when
a push crosses a mapped window boundary. Pass `--paged` to measure
the same workload with the RAM page table enabled.

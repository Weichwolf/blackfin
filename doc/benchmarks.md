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

```sh
cmake --preset release
cmake --build --preset release --target blackfin-kernels
taskset -c 0 build/release/test/bench/blackfin-kernels all
build/release/test/bench/blackfin-kernels --full-check
```

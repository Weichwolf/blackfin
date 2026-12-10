# Decoder coverage

| Family | Supported forms |
| --- | --- |
| Program control | Exact `NOP` and `RTS` encodings. |
| Short immediate loads | Sign-extended 7-bit assignments to data and pointer registers, including SP and FP. |
| Long immediate loads | 16-bit signed or zero-extended assignments and low or high halfword writes to data, pointer and DAG registers. |

The decoder consumes one supported instruction from the start of a byte span.
Parallel issue groups, arithmetic, branches, memory operations and execution
are pending. The authored [assembler fixture](../test/isa/encodings.s) and the
C++ test exercise the supported forms without firmware or toolchain dependencies
at test time.

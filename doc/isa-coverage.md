# Instruction coverage

| Family | Supported forms |
| --- | --- |
| Program control | Exact `NOP`, `CSYNC` and `RTS` encodings. Native execution includes `NOP` and `CSYNC`. |
| Short immediate loads | Sign-extended 7-bit assignments to data and pointer registers, including SP and FP. |
| Long immediate loads | 16-bit signed or zero-extended assignments and low or high halfword writes to data, pointer and DAG registers. |
| Register moves | Data, pointer and DAG registers, with loop counter transfers to or from data and pointer registers. |
| Pointer arithmetic | Signed 7-bit immediate addition. |
| Memory stores | Low and high halfword through a pointer with no update, and a word through a DAG index with no update. |

The decoder consumes one supported instruction from the start of a byte span.
Hardware loops, branches, parallel issue groups and further memory and arithmetic
forms are pending. The [encoding fixture](../test/isa/encodings.s),
[startup fixture](../test/isa/startup.s) and C++ tests exercise the supported
forms without a guest firmware image or guest toolchain at test time.

# Instruction coverage

| Family | Supported forms |
| --- | --- |
| Program control | `NOP`, `CSYNC`, `SSYNC`, `IDLE`, `RTS`, `RTI`, `CLI`, `STI`, `RAISE` for events 6–15, short and long PC-relative jumps, long calls, and direct pointer-indirect calls and jumps. |
| Conditional control | Scalar data and pointer comparisons against a register or immediate, and branches on `CC` or `!CC`. The prediction bit is decoded. |
| Hardware loops | Both loop units and all three `LSETUP` count forms. A call at a shared loop bottom takes its return address from the active loop unit. |
| Short immediate loads | Sign-extended 7-bit assignments to data and pointer registers, including SP and FP. |
| Long immediate loads | 16-bit signed or zero-extended assignments and low or high halfword writes to data, pointer and DAG registers. |
| Register moves | Data, pointer and DAG registers. Data and pointer registers can also transfer to and from loop registers, `RETS`, `ASTAT`, `USP`, `SYSCFG` and `RETI`. |
| Scalar arithmetic | Signed 7-bit immediate addition to a data or pointer register and scaled pointer sums. Data addition updates `ASTAT`. |
| Logical arithmetic | Immediate `BITSET` and logical left shift with their `ASTAT` effects. |
| Scalar memory | Byte, halfword and word transfers through a pointer with optional post-increment or post-decrement. Immediate pointer and frame offsets, narrow load extension, low and high halfword stores, and word stores through a DAG index. |
| Stack | `LINK`, `UNLINK`, pushes of a single supported register including `RETI`, and pushes or pops of data and pointer ranges. |

The decoder consumes one supported instruction from the start of a byte span.
Exception dispatch, parallel issue groups and further
memory and arithmetic forms are pending. The C++ tests exercise the supported
forms with independently assembled fixtures. [Encodings](../test/isa/encodings.s) · [Startup](../test/isa/startup.s) · [Control flow](../test/isa/flow.s) · [Core events](../test/isa/events.s) · [Scalar memory](../test/isa/memory.s)

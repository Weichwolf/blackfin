# Instruction coverage

| Family | Supported forms |
| --- | --- |
| Program control | `NOP`, `CSYNC`, `RTS`, `RTI`, `CLI`, `STI`, `RAISE` for events 6–15, PC-relative long call and jump, and direct pointer-indirect call and jump. |
| Hardware loops | Both loop units and all three `LSETUP` count forms. A call at a shared loop bottom takes its return address from the active loop unit. |
| Short immediate loads | Sign-extended 7-bit assignments to data and pointer registers, including SP and FP. |
| Long immediate loads | 16-bit signed or zero-extended assignments and low or high halfword writes to data, pointer and DAG registers. |
| Register moves | Data, pointer and DAG registers. Data and pointer registers can also transfer to and from loop registers, `RETS`, `ASTAT`, `USP`, `SYSCFG` and `RETI`. |
| Pointer arithmetic | Signed 7-bit immediate addition. |
| Logical arithmetic | Immediate `BITSET` and logical left shift with their `ASTAT` effects. |
| Memory stores | Words through a pointer with optional post-increment or post-decrement, low and high halfwords through a pointer, and words through a DAG index. |
| Stack stores | Predecrement pushes of a single supported register, including the interrupt return address. |

The decoder consumes one supported instruction from the start of a byte span.
Conditional branches, exception dispatch, parallel issue groups and further
memory and arithmetic forms are pending. The C++ tests exercise the supported
forms with independently assembled fixtures. [Encodings](../test/isa/encodings.s) · [Startup](../test/isa/startup.s) · [Control flow](../test/isa/flow.s) · [Core events](../test/isa/events.s)

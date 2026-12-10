# Instruction coverage

| Family | Supported forms |
| --- | --- |
| Program control | `NOP`, `CSYNC`, `RTS`, PC-relative long call and jump, and direct pointer-indirect call and jump. |
| Hardware loops | Both loop units and all three `LSETUP` count forms. A call at a shared loop bottom takes its return address from the active loop unit. |
| Short immediate loads | Sign-extended 7-bit assignments to data and pointer registers, including SP and FP. |
| Long immediate loads | 16-bit signed or zero-extended assignments and low or high halfword writes to data, pointer and DAG registers. |
| Register moves | Data, pointer and DAG registers. Data and pointer registers can also transfer to and from loop registers and `RETS`. |
| Pointer arithmetic | Signed 7-bit immediate addition. |
| Memory stores | Words through a pointer with optional post-increment or post-decrement, low and high halfwords through a pointer, and words through a DAG index. |

The decoder consumes one supported instruction from the start of a byte span.
Conditional branches, interrupt control, parallel issue groups and further memory
and arithmetic forms are pending. The [encoding fixture](../test/isa/encodings.s),
[startup fixture](../test/isa/startup.s), [control-flow fixture](../test/isa/flow.s)
and C++ tests exercise the supported forms without a guest firmware image or
guest toolchain at test time.

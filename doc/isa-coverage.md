# Instruction coverage

| Family | Supported forms |
| --- | --- |
| Program control | `NOP`, `CSYNC`, `SSYNC`, `IDLE`, `RTS`, `RTI`, `CLI`, `STI`, `RAISE` for events 6–15, short and long PC-relative jumps, long calls, and indirect calls and jumps through absolute or PC-relative pointer-register targets. |
| Conditional control | Scalar data and pointer comparisons against a register or immediate, and branches on `CC` or `!CC` with prediction-dependent nominal cycle costs. |
| Hardware loops | Both loop units and all three `LSETUP` count forms. A call at a shared loop bottom takes its return address from the active loop unit. |
| Short immediate loads | Sign-extended 7-bit assignments to data and pointer registers, including SP and FP. |
| Long immediate loads | 16-bit signed or zero-extended assignments and low or high halfword writes to data, pointer and DAG registers. |
| Register moves | Data, pointer and DAG registers. Data and pointer registers can also transfer to and from loop registers, `RETS`, `ASTAT`, `USP`, `SYSCFG`, `RETI`, `CYCLES` and `CYCLES2`. |
| Scalar arithmetic | Signed 7-bit immediate addition, scaled pointer sums and data-register addition followed by a left shift of one or two bits. Data addition updates `ASTAT`. `DIVS` initializes iterative division and `DIVQ` advances the partial remainder and quotient. Both update `ASTAT.AQ`. |
| Logical arithmetic | Immediate bit test, set, clear and toggle. Scalar logical left, logical right and arithmetic right shifts with immediate or full 32-bit register magnitudes and their `ASTAT` effects. DSP32 `DEPOSIT` and `EXTRACT` support optional sign extension and parallel memory slots. `ALIGN8`, `ALIGN16` and `ALIGN24` select a byte-aligned word from two data registers and preserve `ASTAT` in scalar and parallel issue. |
| Scalar memory | Byte, halfword and word transfers through a pointer with optional post-increment or post-decrement. Word and halfword transfers also accept pointer-register post-modifiers. Immediate pointer and frame offsets, narrow load extension, and low and high halfword stores. DAG index transfers support words and register halves, with fixed or M-register post-modification and circular buffers. Standalone addition of an M register uses the same circular addressing. |
| Stack | `LINK`, `UNLINK`, single-register pushes, single-register pops for supported DAG and special registers including `RETI`, and pushes or pops of data and pointer ranges. |
| DSP arithmetic | Word, halfword and packed 16-bit addition and subtraction with optional signed saturation, packed result exchange, immediate word and halfword shifts with optional signed saturation, immediate packed logical shifts, word shifts by signed register count with optional signed saturation, and immediate and register-count word rotation through `CC`. Scalar signed minimum, maximum, scalar and packed saturating absolute value, and DSP32 negate, and PACK of selected register halves. `ONES` counts set bits and `SIGNBITS` counts redundant sign bits from a word, either halfword, or either 40-bit accumulator. Both write the destination's low half and preserve `ASTAT`. |
| DSP multiplication | Signed and unsigned `(FU)` fractional and signed integer `(IS)` multiplication into halfwords or full words with saturation and overflow flags. Fractional halfword results support rounding, signed truncation `(T)` and unsigned truncation `(TFU)`. The high lane supports mixed operands for `(TFU)` and integer modes. |
| Accumulators and MAC | Clear either or both 40-bit accumulators. Read and write the word and extension components, set either word half or assign a sign-extended word. An extension can be sign-extended into a data register or its low half. Signed and unsigned fractional and signed integer MAC support both lanes, assignment, addition and subtraction, with optional halfword or fullword extraction where the instruction mode allows it. The A1 lane supports mixed signed and unsigned products `(M)` in the signed modes and in `(TFU)`. Immediate logical and arithmetic accumulator shifts and `A0 += A1` with optional fullword extraction are supported. |
| Status bit transfer | Copy, AND, OR and XOR between `CC` and `ASTAT` bits. Read `CC` into a data register, write `CC` from a zero or nonzero data register, and invert `CC`. |
| Parallel issue | A supported DSP arithmetic or shift instruction or `MNOP`, followed by a supported memory transfer or `NOP` in each slot. Group 2 accepts DAG memory transfers or `NOP`. |

The decoder consumes one supported instruction from the start of a byte span.
The C++ tests exercise the supported forms with independently assembled
fixtures. [Encodings](../test/isa/encodings.s) · [Startup](../test/isa/startup.s) · [Control flow](../test/isa/flow.s) · [Core events](../test/isa/events.s) · [Scalar memory](../test/isa/memory.s) · [Parallel issue](../test/isa/bundle.s)

An indirect PC-relative transfer adds the full pointer-register value to
the address of the transfer instruction. A call saves the normal next
address, including hardware loop sequencing, in `RETS`.
[Blackfin programming reference, program sequencer](https://www.analog.com/media/en/dsp-documentation/processor-manuals/Blackfin_pgr_rev2.2.pdf#page=147)

The byte-align fixtures cover all three offsets, either source as the
destination, and a parallel load that replaces a source register after the
DSP operation has read it. The opcode layout follows table C-20 of the
programming reference. [Byte alignment](https://www.manualslib.com/manual/797979/Analog-Devices-Adsp-Bf53x-Blackfin.html?page=644) · [Opcode layout](https://www.manualslib.com/manual/797979/Analog-Devices-Adsp-Bf53x-Blackfin.html?page=902)

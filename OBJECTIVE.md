# Objective

Implement an independently verified native Blackfin core, beginning with the
ADSP-BF531 architectural profile. Consumers declare executable regions, entry
addresses and memory or I/O mappings. The core prepares native code through
LLVM 19 and preserves guest register, arithmetic, memory, exception and interrupt
semantics. Unsupported forms report a diagnostic with the guest instruction
address and bytes.

- Inventory the legal scalar, DSP and parallel encodings for the target profile.
- Verify decoding and guest semantics with authored tests and an independent
  assembler or simulator, including boundary operands and reserved encodings.
- Verify prepared execution, interrupt continuations and memory ordering through
  the public interface on Linux x86-64 and macOS ARM64.
- Use device integration to qualify an actual workload. Device timing, board
  peripherals, firmware containers and samples live in the consumer repository.

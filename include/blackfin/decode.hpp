// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <variant>

namespace blackfin {

enum class Register : std::uint8_t {
  r0,
  r1,
  r2,
  r3,
  r4,
  r5,
  r6,
  r7,
  p0,
  p1,
  p2,
  p3,
  p4,
  p5,
  sp,
  fp,
  i0,
  i1,
  i2,
  i3,
  m0,
  m1,
  m2,
  m3,
  b0,
  b1,
  b2,
  b3,
  l0,
  l1,
  l2,
  l3,
  lc0,
  lc1,
  lt0,
  lt1,
  lb0,
  lb1,
  rets,
  astat,
  usp,
  syscfg,
  reti,
};

enum class Control : std::uint8_t {
  nop,
  return_subroutine,
  core_sync,
  return_interrupt,
  system_sync,
  idle,
};

enum class ImmediateWrite : std::uint8_t {
  low_half = 0,
  sign_extended = 1,
  high_half = 2,
  zero_extended = 4,
};

struct ImmediateLoad {
  Register destination;
  std::uint16_t immediate;
  ImmediateWrite write;

  bool operator==(const ImmediateLoad &) const = default;
};

struct RegisterMove {
  Register destination;
  Register source;
  bool operator==(const RegisterMove &) const = default;
};

struct PointerAdd {
  Register destination;
  std::int32_t displacement;
  bool operator==(const PointerAdd &) const = default;
};

struct DataAdd {
  Register destination;
  std::int32_t immediate;
  bool operator==(const DataAdd &) const = default;
};

struct PointerSum {
  Register destination;
  Register left;
  Register right;
  std::uint8_t shift;
  bool operator==(const PointerSum &) const = default;
};

enum class LogicalOperation : std::uint8_t { set_bit, shift_left };

struct LogicalImmediate {
  Register destination;
  LogicalOperation operation;
  std::uint8_t immediate;
  bool operator==(const LogicalImmediate &) const = default;
};

enum class InterruptOperation : std::uint8_t { disable, enable, raise };

struct InterruptControl {
  InterruptOperation operation;
  // CLI/STI use a data register index. RAISE uses an event number.
  std::uint8_t operand;
  bool operator==(const InterruptControl &) const = default;
};

struct StackPush {
  Register source;
  bool operator==(const StackPush &) const = default;
};

struct StackRegisters {
  // Empty ranges begin at 8 for data registers or 6 for pointers.
  std::uint8_t first_data;
  std::uint8_t first_pointer;
  bool push;
  bool operator==(const StackRegisters &) const = default;
};

struct StackFrame {
  std::uint32_t size;
  bool link;
  bool operator==(const StackFrame &) const = default;
};

enum class MemoryWidth : std::uint8_t { byte = 1, halfword = 2, word = 4 };
enum class StorePart : std::uint8_t { word, low_half, high_half, low_byte };
enum class PointerUpdate : std::uint8_t { none, increment, decrement };

struct Store {
  Register address;
  Register source;
  StorePart part;
  PointerUpdate update{PointerUpdate::none};
  std::int32_t displacement{};
  bool operator==(const Store &) const = default;
};

struct Load {
  Register address;
  Register destination;
  MemoryWidth width;
  bool sign_extend{};
  PointerUpdate update{PointerUpdate::none};
  std::int32_t displacement{};
  bool operator==(const Load &) const = default;
};

enum class Comparison : std::uint8_t {
  equal,
  signed_less,
  signed_at_most,
  unsigned_less,
  unsigned_at_most
};

struct Compare {
  Register left;
  std::variant<Register, std::int32_t> right;
  Comparison operation;
  bool operator==(const Compare &) const = default;
};

enum class LoopCount : std::uint8_t { keep, pointer, half_pointer };

struct LoopSetup {
  std::uint16_t top_offset;
  std::uint16_t bottom_offset;
  Register count_source;
  LoopCount count;
  std::uint8_t index;
  bool operator==(const LoopSetup &) const = default;
};

struct Branch {
  // A displacement is relative to the address of the branch instruction.
  std::variant<std::int32_t, Register> target;
  bool link;
  bool operator==(const Branch &) const = default;
};

struct ConditionalBranch {
  std::int32_t displacement;
  bool when_set;
  bool predict_taken;
  bool operator==(const ConditionalBranch &) const = default;
};

struct Instruction {
  std::size_t size_bytes;
  std::variant<Control,
               ImmediateLoad,
               RegisterMove,
               PointerAdd,
               DataAdd,
               PointerSum,
               Store,
               Load,
               LoopSetup,
               Branch,
               ConditionalBranch,
               Compare,
               LogicalImmediate,
               InterruptControl,
               StackPush,
               StackRegisters,
               StackFrame>
      operation;

  bool operator==(const Instruction &) const = default;
};

enum class DecodeError : std::uint8_t { truncated, invalid_encoding, unsupported };

// Decode a single instruction at the start of a byte stream. The immediate in
// a seven-bit load is sign-extended to 16 bits, so both signed load sizes use
// the same operand representation.
[[nodiscard]] std::expected<Instruction, DecodeError>
decode(std::span<const std::byte> bytes) noexcept;

}

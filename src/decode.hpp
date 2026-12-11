// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "blackfin/core.hpp"
#include "blackfin/memory.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <variant>

namespace blackfin {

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

enum class MoveCondition : std::uint8_t { always, if_clear, if_set };

struct RegisterMove {
  Register destination;
  Register source;
  MoveCondition condition{MoveCondition::always};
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

struct DataAddShift {
  Register destination;
  Register source;
  std::uint8_t shift;
  bool operator==(const DataAddShift &) const = default;
};

struct DivisionStep {
  Register dividend;
  Register divisor;
  bool initialize;
  bool operator==(const DivisionStep &) const = default;
};

struct PointerSum {
  Register destination;
  Register left;
  Register right;
  std::uint8_t shift;
  bool operator==(const PointerSum &) const = default;
};

enum class BinaryOperation : std::uint8_t {
  add,
  subtract,
  and_bits,
  or_bits,
  xor_bits,
  multiply,
  minimum,
  maximum
};

struct DataBinary {
  Register destination;
  Register left;
  Register right;
  BinaryOperation operation;
  bool saturate{};
  bool operator==(const DataBinary &) const = default;
};

enum class UnaryOperation : std::uint8_t {
  signed_half = 10,
  unsigned_half,
  signed_byte,
  unsigned_byte,
  negate,
  invert,
  absolute,
  ones,
  move_low_half,
  dsp_negate,
  dsp_saturating_negate,
  vector_negate,
  vector_absolute,
};

struct DataUnary {
  Register destination;
  Register source;
  UnaryOperation operation;
  bool operator==(const DataUnary &) const = default;
};

enum class SignBitsInput : std::uint8_t { word, low_half, high_half, accumulator };

struct SignBits {
  Register destination;
  Register source;
  SignBitsInput input;
  bool operator==(const SignBits &) const = default;
};

enum class PointerOperation : std::uint8_t {
  subtract = 0,
  left_two = 1,
  right_two = 3,
  right_one = 4,
  reverse_carry_add = 5,
  sum_left_one = 6,
  sum_left_two = 7
};

struct PointerCompute {
  Register destination;
  Register source;
  PointerOperation operation;
  bool operator==(const PointerCompute &) const = default;
};

struct PackHalves {
  Register destination;
  Register high_source;
  Register low_source;
  bool select_high_from_high;
  bool select_high_from_low;
  bool operator==(const PackHalves &) const = default;
};

struct ByteAlign {
  Register destination;
  Register high_source;
  Register low_source;
  unsigned shift;
  bool operator==(const ByteAlign &) const = default;
};

struct BitField {
  Register destination;
  Register source;
  Register pattern;
  bool deposit;
  bool sign_extend;
  bool operator==(const BitField &) const = default;
};

enum class DagArithmetic : std::uint8_t { add, subtract, reverse_carry_add };

struct DagModify {
  Register index;
  std::variant<Register, std::uint32_t> operand;
  DagArithmetic arithmetic;
  bool operator==(const DagModify &) const = default;
};

struct HalfwordArithmetic {
  Register destination;
  Register left;
  Register right;
  bool destination_high;
  bool left_high;
  bool right_high;
  bool subtract;
  bool saturate;
  bool operator==(const HalfwordArithmetic &) const = default;
};

struct PackedArithmetic {
  Register destination;
  Register left;
  Register right;
  bool subtract_high;
  bool subtract_low;
  bool saturate;
  bool cross;
  bool operator==(const PackedArithmetic &) const = default;
};

enum class PackedScale : std::uint8_t { none = 0, right = 2, left = 3 };

struct QuadArithmetic {
  Register sum_destination;
  Register difference_destination;
  Register left;
  Register right;
  PackedScale scale;
  bool mixed;
  bool saturate;
  bool cross;
  bool operator==(const QuadArithmetic &) const = default;
};

struct AccumulatorClear {
  std::uint8_t mask;
  bool operator==(const AccumulatorClear &) const = default;
};

enum class AccumulatorPart : std::uint8_t { low_half, high_half, extension, sign_extended_word };

struct AccumulatorLoad {
  Register source;
  unsigned index;
  AccumulatorPart part;
  bool operator==(const AccumulatorLoad &) const = default;
};

struct AccumulatorShift {
  unsigned index;
  int amount;
  bool signed_right;
  bool operator==(const AccumulatorShift &) const = default;
};

struct AccumulatorAdd {
  std::optional<Register> destination;
  bool operator==(const AccumulatorAdd &) const = default;
};

enum class MacOperation : std::uint8_t { assign, add, subtract, read };

enum class MultiplyMode : std::uint8_t {
  signed_fractional = 0,
  truncated_fractional = 2,
  unsigned_fractional = 4,
  truncated_unsigned_fractional = 6,
  signed_integer = 8,
  unsigned_integer = 12,
};

struct MacLane {
  MacOperation operation;
  MultiplyMode mode;
  bool left_high;
  bool right_high;
  bool writeback;
  bool mixed{};
  bool operator==(const MacLane &) const = default;
};

struct DspMac {
  Register destination;
  Register left;
  Register right;
  std::array<MacLane, 2> lanes;
  bool fullword;

  [[nodiscard]] Register result_register(unsigned index) const noexcept {
    return static_cast<Register>(static_cast<unsigned>(destination) + (fullword ? index : 0));
  }

  bool operator==(const DspMac &) const = default;
};

struct HalfwordProductLane {
  bool left_high;
  bool right_high;
  bool enabled;
  bool operator==(const HalfwordProductLane &) const = default;
};

struct DspMultiply {
  Register destination;
  Register left;
  Register right;
  std::array<HalfwordProductLane, 2> lanes;
  bool fullword;
  MultiplyMode mode;
  bool mixed_high;

  [[nodiscard]] Register result_register(unsigned index) const noexcept {
    return static_cast<Register>(static_cast<unsigned>(destination) + (fullword ? index : 0));
  }

  bool operator==(const DspMultiply &) const = default;
};

struct Rotate {
  Register destination;
  Register source;
  std::variant<std::int32_t, Register> amount;
  bool operator==(const Rotate &) const = default;
};

enum class FlagOperation : std::uint8_t { copy, or_bit, and_bit, xor_bit };

struct StatusBit {
  std::uint8_t index;
  FlagOperation operation;
  bool write_status;
  bool operator==(const StatusBit &) const = default;
};

enum class ConditionMode : std::uint8_t { to_data = 0, from_data = 1, invert = 3 };

struct ConditionTransfer {
  Register data;
  ConditionMode mode;
  bool operator==(const ConditionTransfer &) const = default;
};

struct DataShift {
  Register destination;
  Register source;
  // Positive amounts shift left and negative amounts shift right.
  std::int32_t amount;
  bool arithmetic_right;
  bool check_overflow;
  bool operator==(const DataShift &) const = default;
};

enum class RegisterShiftMode : std::uint8_t { arithmetic_right, logical_right, logical_left };

struct RegisterShift {
  Register destination;
  Register magnitude;
  RegisterShiftMode mode;
  bool operator==(const RegisterShift &) const = default;
};

enum class DspWordShiftMode : std::uint8_t { arithmetic, saturating_arithmetic, logical };

struct DspWordShift {
  Register destination;
  Register source;
  std::variant<std::int32_t, Register> count;
  DspWordShiftMode mode;
  bool operator==(const DspWordShift &) const = default;
};

struct HalfwordShift {
  Register destination;
  Register source;
  std::int32_t amount;
  bool destination_high;
  bool source_high;
  bool arithmetic;
  bool saturate;
  bool operator==(const HalfwordShift &) const = default;
};

struct PackedLogicalShift {
  Register destination;
  Register source;
  std::int32_t amount;
  bool operator==(const PackedLogicalShift &) const = default;
};

enum class LogicalOperation : std::uint8_t {
  test_clear,
  test_set,
  set_bit,
  toggle_bit,
  clear_bit,
  arithmetic_right,
  logical_right,
  shift_left
};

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

struct StackRegister {
  Register reg;
  bool push;
  bool operator==(const StackRegister &) const = default;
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

enum class StorePart : std::uint8_t { word, low_half, high_half, low_byte };
enum class LoadPart : std::uint8_t { word, low_half, high_half };
enum class PointerUpdate : std::uint8_t { none, increment, decrement, modifier };

struct Store {
  Register address;
  Register source;
  StorePart part;
  PointerUpdate update{PointerUpdate::none};
  Register modifier{Register::m0};
  std::int32_t displacement{};
  bool operator==(const Store &) const = default;
};

struct Load {
  Register address;
  Register destination;
  MemoryWidth width;
  bool sign_extend{};
  LoadPart part{LoadPart::word};
  PointerUpdate update{PointerUpdate::none};
  Register modifier{Register::m0};
  std::int32_t displacement{};
  bool operator==(const Load &) const = default;
};

using MemorySlot = std::variant<std::monostate, Load, Store, DagModify>;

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
  bool register_relative_to_pc{};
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
               DataAddShift,
               DivisionStep,
               PointerSum,
               DataBinary,
               DataUnary,
               SignBits,
               PointerCompute,
               PackHalves,
               ByteAlign,
               BitField,
               DagModify,
               HalfwordArithmetic,
               PackedArithmetic,
               QuadArithmetic,
               AccumulatorClear,
               AccumulatorLoad,
               AccumulatorShift,
               AccumulatorAdd,
               DspMac,
               DspMultiply,
               Rotate,
               StatusBit,
               ConditionTransfer,
               DataShift,
               RegisterShift,
               DspWordShift,
               HalfwordShift,
               PackedLogicalShift,
               Store,
               Load,
               LoopSetup,
               Branch,
               ConditionalBranch,
               Compare,
               LogicalImmediate,
               InterruptControl,
               StackRegister,
               StackRegisters,
               StackFrame>
      operation;
  std::optional<std::array<MemorySlot, 2>> memory_slots = std::nullopt;

  bool operator==(const Instruction &) const = default;
};

enum class DecodeError : std::uint8_t { truncated, invalid_encoding, unsupported };

// Decode a single instruction at the start of a byte stream. The immediate in
// a seven-bit load is sign-extended to 16 bits, so both signed load sizes use
// the same operand representation.
[[nodiscard]] std::expected<Instruction, DecodeError>
decode(std::span<const std::byte> bytes) noexcept;

}

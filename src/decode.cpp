// SPDX-License-Identifier: GPL-3.0-only
#include "decode.hpp"

#include "blackfin/core.hpp"
#include "blackfin/memory.hpp"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <variant>

namespace blackfin {
namespace {

constexpr std::size_t halfword_bytes = 2;
constexpr std::size_t word_bytes = 4;

std::uint16_t read_halfword(std::span<const std::byte, halfword_bytes> bytes) noexcept {
  return static_cast<std::uint16_t>(std::to_integer<unsigned>(bytes[0]) |
                                    (std::to_integer<unsigned>(bytes[1]) << 8U));
}

constexpr auto data_register_mask = 0x7U;

Register bank_register(Register first, unsigned index) noexcept {
  return static_cast<Register>(static_cast<unsigned>(first) + index);
}

std::optional<Register> move_register(unsigned group, unsigned index) noexcept {
  constexpr auto dag_group_count = 4U;
  constexpr auto system_group = 6U;
  constexpr std::array system_registers{Register::lc0,
                                        Register::lt0,
                                        Register::lb0,
                                        Register::lc1,
                                        Register::lt1,
                                        Register::lb1,
                                        Register::cycles,
                                        Register::cycles2};
  if (group < dag_group_count) { return static_cast<Register>((group * 8U) + index); }
  if (group == system_group) { return system_registers[index]; }
  if (group == 4) {
    switch (index) {
      case 0: return Register::a0x;
      case 1: return Register::a0w;
      case 2: return Register::a1x;
      case 3: return Register::a1w;
      case 6: return Register::astat;
      case 7: return Register::rets;
      default: break;
    }
  }
  if (group == 7) {
    switch (index) {
      case 0: return Register::usp;
      case 2: return Register::syscfg;
      case 3: return Register::reti;
      default: break;
    }
  }
  return std::nullopt;
}

std::expected<Instruction, DecodeError> decode_register_move(std::uint16_t prefix) noexcept {
  const auto source_group = (prefix >> 6U) & data_register_mask;
  const auto destination_group = (prefix >> 9U) & data_register_mask;
  const auto source = move_register(source_group, prefix & data_register_mask);
  const auto destination = move_register(destination_group, (prefix >> 3U) & data_register_mask);
  if (!source || !destination ||
      (source_group >= 2U && destination_group >= 2U &&
       (source_group >= 4U || destination_group >= 4U))) {
    return std::unexpected(DecodeError::unsupported);
  }
  return Instruction{.size_bytes = halfword_bytes,
                     .operation = RegisterMove{.destination = *destination, .source = *source}};
}

std::expected<Instruction, DecodeError> decode_loop_setup(std::uint16_t prefix,
                                                          std::uint16_t suffix) noexcept {
  const auto mode = (prefix >> 5U) & 3U;
  const auto counter_pointer = suffix >> 12U;
  if (mode == 2 || counter_pointer > 7) { return std::unexpected(DecodeError::invalid_encoding); }
  constexpr auto half_pointer_mode = 3U;
  constexpr auto top_mask = 0xfU;
  constexpr auto bottom_mask = 0x3ffU;
  const auto count =
      mode == half_pointer_mode ? LoopCount::half_pointer : static_cast<LoopCount>(mode);
  return Instruction{
      .size_bytes = word_bytes,
      .operation = LoopSetup{
          .top_offset = static_cast<std::uint16_t>((prefix & top_mask) * 2U),
          .bottom_offset = static_cast<std::uint16_t>((suffix & bottom_mask) * 2U),
          .count_source = bank_register(Register::p0, static_cast<unsigned>(counter_pointer)),
          .count = count,
          .index = static_cast<std::uint8_t>((prefix >> 4U) & 1U)}};
}

Instruction decode_long_branch(std::uint16_t prefix, std::uint16_t suffix) noexcept {
  constexpr auto high_bits = 0xffU;
  constexpr auto offset_sign = 0x800000U;
  constexpr auto link_bit = 0x0100U;
  const auto bits = ((prefix & high_bits) << 16U) | suffix;
  const auto words =
      static_cast<std::int32_t>(bits ^ offset_sign) - static_cast<std::int32_t>(offset_sign);
  return Instruction{.size_bytes = word_bytes,
                     .operation = Branch{.target = words * 2, .link = (prefix & link_bit) != 0}};
}

constexpr std::array memory_widths{MemoryWidth::word, MemoryWidth::halfword, MemoryWidth::byte};

std::int32_t signed_field(unsigned bits, unsigned sign_bit) noexcept {
  return static_cast<std::int32_t>(bits ^ sign_bit) - static_cast<std::int32_t>(sign_bit);
}

Register data_register(unsigned bits) noexcept {
  return bank_register(Register::r0, bits & data_register_mask);
}

std::expected<Instruction, DecodeError>
decode_accumulator_alu(unsigned opcode, bool high, std::uint16_t suffix) noexcept {
  constexpr auto clear_opcode = 8U;
  constexpr auto cross_bit = 0x1000U;
  constexpr auto saturate_bit = 0x2000U;
  const auto mode = static_cast<unsigned>(suffix >> 14U);
  const bool saturate = (suffix & saturate_bit) != 0;
  if ((suffix & cross_bit) != 0) { return std::unexpected(DecodeError::unsupported); }
  if (opcode == 11U) {
    if ((mode != 0 && mode != 2) || high || saturate) {
      return std::unexpected(DecodeError::unsupported);
    }
    const auto destination = mode == 0 ? std::optional{data_register(suffix >> 9U)} : std::nullopt;
    return Instruction{.size_bytes = word_bytes,
                       .operation = AccumulatorAdd{.destination = destination}};
  }
  if (opcode == clear_opcode) {
    if (high || saturate || mode == 3) { return std::unexpected(DecodeError::unsupported); }
    const auto mask = static_cast<std::uint8_t>(mode == 2 ? 3U : 1U << mode);
    return Instruction{.size_bytes = word_bytes, .operation = AccumulatorClear{.mask = mask}};
  }
  const bool extension = (mode & 1U) != 0;
  if ((extension && (saturate || high)) || (saturate && high)) {
    return std::unexpected(DecodeError::unsupported);
  }
  auto part = high ? AccumulatorPart::high_half : AccumulatorPart::low_half;
  if (saturate) { part = AccumulatorPart::sign_extended_word; }
  if (extension) { part = AccumulatorPart::extension; }
  return Instruction{.size_bytes = word_bytes,
                     .operation = AccumulatorLoad{
                         .source = data_register(suffix >> 3U), .index = mode >> 1U, .part = part}};
}

std::expected<Instruction, DecodeError> decode_dsp_unary_or_extrema(std::uint16_t suffix) noexcept {
  const auto mode = suffix >> 14U;
  constexpr auto saturate_bit = 0x2000U;
  const bool saturate = (suffix & saturate_bit) != 0;
  const auto destination = data_register(suffix >> 9U);
  const auto source = data_register(suffix >> 3U);
  if (mode == 3) {
    const auto operation =
        saturate ? UnaryOperation::dsp_saturating_negate : UnaryOperation::dsp_negate;
    return Instruction{.size_bytes = word_bytes,
                       .operation = DataUnary{
                           .destination = destination, .source = source, .operation = operation}};
  }
  if (saturate) { return std::unexpected(DecodeError::unsupported); }
  if (mode == 2) {
    return Instruction{.size_bytes = word_bytes,
                       .operation = DataUnary{.destination = destination,
                                              .source = source,
                                              .operation = UnaryOperation::absolute}};
  }
  return Instruction{.size_bytes = word_bytes,
                     .operation = DataBinary{.destination = destination,
                                             .left = source,
                                             .right = data_register(suffix),
                                             .operation = mode == 1 ? BinaryOperation::minimum
                                                                    : BinaryOperation::maximum}};
}

std::expected<Instruction, DecodeError>
decode_dsp_vector_unary(unsigned opcode, bool high, std::uint16_t suffix) noexcept {
  constexpr auto unsupported_modifiers = 0x3000U;
  if (high || (suffix & unsupported_modifiers) != 0) {
    return std::unexpected(DecodeError::unsupported);
  }
  const auto mode = suffix >> 14U;
  const auto destination = data_register(suffix >> 9U);
  const auto source = data_register(suffix >> 3U);
  if (opcode == 6U && mode == 2U) {
    return Instruction{.size_bytes = word_bytes,
                       .operation = DataUnary{.destination = destination,
                                              .source = source,
                                              .operation = UnaryOperation::vector_absolute}};
  }
  if (opcode != 15U || mode != 3U) { return std::unexpected(DecodeError::unsupported); }
  constexpr auto reserved = 0x01c7U;
  if ((suffix & reserved) != 0) { return std::unexpected(DecodeError::invalid_encoding); }
  return Instruction{.size_bytes = word_bytes,
                     .operation = DataUnary{.destination = destination,
                                            .source = source,
                                            .operation = UnaryOperation::vector_negate}};
}

Instruction decode_pack_halves(std::uint16_t suffix) noexcept {
  constexpr auto high_source_high_half = 0x8000U;
  constexpr auto low_source_high_half = 0x4000U;
  return Instruction{.size_bytes = word_bytes,
                     .operation =
                         PackHalves{.destination = data_register(suffix >> 9U),
                                    .high_source = data_register(suffix),
                                    .low_source = data_register(suffix >> 3U),
                                    .select_high_from_high = (suffix & high_source_high_half) != 0,
                                    .select_high_from_low = (suffix & low_source_high_half) != 0}};
}

std::expected<Instruction, DecodeError>
decode_dsp_arithmetic(unsigned opcode, bool high, std::uint16_t suffix) noexcept {
  const auto destination = data_register(suffix >> 9U);
  const auto left = data_register(suffix >> 3U);
  const auto right = data_register(suffix);
  const bool saturate = (suffix & 0x2000U) != 0;
  const bool cross = (suffix & 0x1000U) != 0;
  const auto mode = suffix >> 14U;
  if (opcode == 0 && !high) {
    return Instruction{.size_bytes = word_bytes,
                       .operation = PackedArithmetic{.destination = destination,
                                                     .left = left,
                                                     .right = right,
                                                     .subtract_high = (mode & 2) != 0,
                                                     .subtract_low = (mode & 1) != 0,
                                                     .saturate = saturate,
                                                     .cross = cross}};
  }
  if (opcode == 1U && mode != 1U) {
    const auto sum_destination = data_register(suffix >> 6U);
    if (sum_destination == destination) { return std::unexpected(DecodeError::invalid_encoding); }
    return Instruction{.size_bytes = word_bytes,
                       .operation = QuadArithmetic{.sum_destination = sum_destination,
                                                   .difference_destination = destination,
                                                   .left = left,
                                                   .right = right,
                                                   .scale = static_cast<PackedScale>(mode),
                                                   .mixed = high,
                                                   .saturate = saturate,
                                                   .cross = cross}};
  }
  if ((opcode == 2U || opcode == 3U) && !cross) {
    return Instruction{.size_bytes = word_bytes,
                       .operation = HalfwordArithmetic{.destination = destination,
                                                       .left = left,
                                                       .right = right,
                                                       .destination_high = high,
                                                       .left_high = (mode & 2) != 0,
                                                       .right_high = (mode & 1) != 0,
                                                       .subtract = opcode == 3U,
                                                       .saturate = saturate}};
  }
  if (opcode == 4U && !high && !cross && mode <= 1) {
    return Instruction{.size_bytes = word_bytes,
                       .operation = DataBinary{.destination = destination,
                                               .left = left,
                                               .right = right,
                                               .operation = mode == 0 ? BinaryOperation::add
                                                                      : BinaryOperation::subtract,
                                               .saturate = saturate}};
  }
  if (opcode == 6U || opcode == 15U) { return decode_dsp_vector_unary(opcode, high, suffix); }
  if (opcode == 7U && !high && !cross) { return decode_dsp_unary_or_extrema(suffix); }
  if (opcode == 8U || opcode == 9U || opcode == 11U) {
    return decode_accumulator_alu(opcode, high, suffix);
  }
  if (opcode == 10U && mode <= 1 && !high && !cross && !saturate) {
    return Instruction{.size_bytes = word_bytes,
                       .operation = DataUnary{.destination = destination,
                                              .source = mode == 0 ? Register::a0x : Register::a1x,
                                              .operation = UnaryOperation::move_low_half}};
  }
  return std::unexpected(DecodeError::unsupported);
}

constexpr auto mixed_bit = 0x0010U;

MultiplyMode multiply_mode(std::uint16_t prefix) noexcept {
  constexpr auto mode_mask = 0xfU;
  constexpr auto mode_shift = 5U;
  return static_cast<MultiplyMode>((prefix >> mode_shift) & mode_mask);
}

std::expected<Instruction, DecodeError> decode_mac(std::uint16_t prefix,
                                                   std::uint16_t suffix) noexcept {
  const auto mode = multiply_mode(prefix);
  const bool mixed = (prefix & mixed_bit) != 0;
  if (mixed && mode == MultiplyMode::unsigned_fractional) {
    return std::unexpected(DecodeError::unsupported);
  }
  const bool fullword = (prefix & 8U) != 0;
  const auto destination = (suffix >> 6U) & data_register_mask;
  const std::array lanes{
      MacLane{.operation = static_cast<MacOperation>((suffix >> 11U) & 3U),
              .mode = mode,
              .left_high = (suffix & (1U << 10U)) != 0,
              .right_high = (suffix & (1U << 9U)) != 0,
              .writeback = (suffix & (1U << 13U)) != 0},
      MacLane{.operation = static_cast<MacOperation>(prefix & 3U),
              .mode = mode,
              .left_high = (suffix & (1U << 15U)) != 0,
              .right_high = (suffix & (1U << 14U)) != 0,
              .writeback = (prefix & 4U) != 0,
              .mixed = mixed},
  };
  if ((fullword &&
       ((destination & 1U) != 0 || mode == MultiplyMode::truncated_unsigned_fractional)) ||
      (lanes[0].operation == MacOperation::read && !lanes[0].writeback &&
       lanes[1].operation == MacOperation::read && !lanes[1].writeback)) {
    return std::unexpected(DecodeError::invalid_encoding);
  }
  return Instruction{.size_bytes = word_bytes,
                     .operation = DspMac{.destination = data_register(destination),
                                         .left = data_register(suffix >> 3U),
                                         .right = data_register(suffix),
                                         .lanes = lanes,
                                         .fullword = fullword}};
}

std::expected<Instruction, DecodeError> decode_multiply(std::uint16_t prefix,
                                                        std::uint16_t suffix) noexcept {
  constexpr auto high_operation = 3U;
  const auto mode = multiply_mode(prefix);
  const bool mixed = (prefix & mixed_bit) != 0;
  if (mixed && mode != MultiplyMode::signed_integer && mode != MultiplyMode::unsigned_integer &&
      mode != MultiplyMode::truncated_unsigned_fractional) {
    return std::unexpected(DecodeError::unsupported);
  }
  const bool fullword = (prefix & 8U) != 0;
  const auto destination = (suffix >> 6U) & data_register_mask;
  constexpr auto low_operation = 0x1800U;
  if ((prefix & high_operation) != 0 || (suffix & low_operation) != 0 ||
      (fullword && (mode == MultiplyMode::truncated_fractional ||
                    mode == MultiplyMode::truncated_unsigned_fractional ||
                    mode == MultiplyMode::unsigned_integer || (destination & 1U) != 0))) {
    return std::unexpected(DecodeError::invalid_encoding);
  }
  const std::array lanes{
      HalfwordProductLane{.left_high = (suffix & (1U << 10U)) != 0,
                          .right_high = (suffix & (1U << 9U)) != 0,
                          .enabled = (suffix & (1U << 13U)) != 0},
      HalfwordProductLane{.left_high = (suffix & (1U << 15U)) != 0,
                          .right_high = (suffix & (1U << 14U)) != 0,
                          .enabled = (prefix & 4U) != 0},
  };
  if (!lanes[0].enabled && !lanes[1].enabled) {
    return std::unexpected(DecodeError::invalid_encoding);
  }
  return Instruction{.size_bytes = word_bytes,
                     .operation = DspMultiply{.destination = data_register(destination),
                                              .left = data_register(suffix >> 3U),
                                              .right = data_register(suffix),
                                              .lanes = lanes,
                                              .fullword = fullword,
                                              .mode = mode,
                                              .mixed_high = mixed}};
}

std::expected<Instruction, DecodeError> decode_accumulator_shift(std::uint16_t suffix) noexcept {
  const auto mode = suffix >> 14U;
  const auto index = (suffix >> 12U) & 3U;
  if (mode > 1 || index > 1U) { return std::unexpected(DecodeError::unsupported); }
  constexpr auto right_bit = 0x0100U;
  constexpr auto amount_mask = 0x1fU;
  const auto amount = static_cast<int>((suffix >> 3U) & amount_mask);
  const bool right = mode == 1 || (suffix & right_bit) != 0;
  const auto right_amount = (-amount) & static_cast<int>(amount_mask);
  return Instruction{.size_bytes = word_bytes,
                     .operation = AccumulatorShift{.index = index,
                                                   .amount = right ? -right_amount : amount,
                                                   .signed_right = right && mode == 0}};
}

std::expected<Instruction, DecodeError> decode_dsp_shift(std::uint16_t suffix) noexcept {
  const auto mode = suffix >> 14U;
  constexpr auto half_selection = 0x3000U;
  if ((suffix & half_selection) != 0) { return std::unexpected(DecodeError::unsupported); }
  const auto destination = data_register(suffix >> 9U);
  const auto source = data_register(suffix);
  const auto amount = (suffix >> 3U) & 0x3fU;
  if (mode == 1) {
    return Instruction{.size_bytes = word_bytes,
                       .operation = DspWordShift{.destination = destination,
                                                 .source = source,
                                                 .count = signed_field(amount, 0x20U),
                                                 .mode = DspWordShiftMode::saturating_arithmetic}};
  }
  if (mode == 3) {
    return Instruction{.size_bytes = word_bytes,
                       .operation = Rotate{.destination = destination,
                                           .source = source,
                                           .amount = signed_field(amount, 0x20U)}};
  }
  const auto right = signed_field((0U - amount) & 0x3fU, 0x20U);
  return Instruction{.size_bytes = word_bytes,
                     .operation = DataShift{.destination = destination,
                                            .source = source,
                                            .amount = -right,
                                            .arithmetic_right = mode == 0,
                                            .check_overflow = true}};
}

Instruction decode_dsp_word_register_shift(std::uint16_t suffix) noexcept {
  const auto destination = data_register(suffix >> 9U);
  const auto source = data_register(suffix);
  const auto count = data_register(suffix >> 3U);
  const auto mode = suffix >> 14U;
  if (mode == 3) {
    return Instruction{.size_bytes = word_bytes,
                       .operation =
                           Rotate{.destination = destination, .source = source, .amount = count}};
  }
  return Instruction{.size_bytes = word_bytes,
                     .operation = DspWordShift{.destination = destination,
                                               .source = source,
                                               .count = count,
                                               .mode = static_cast<DspWordShiftMode>(mode)}};
}

std::expected<Instruction, DecodeError> decode_dsp_half_shift(std::uint16_t suffix) noexcept {
  const auto mode = suffix >> 14U;
  if (mode == 3) { return std::unexpected(DecodeError::invalid_encoding); }
  constexpr auto shift_amount_mask = 0x3fU;
  constexpr auto shift_direction_bit = 0x20U;
  constexpr auto destination_high_bit = 0x2000U;
  constexpr auto source_high_bit = 0x1000U;
  return Instruction{.size_bytes = word_bytes,
                     .operation =
                         HalfwordShift{.destination = data_register(suffix >> 9U),
                                       .source = data_register(suffix),
                                       .amount = signed_field((suffix >> 3U) & shift_amount_mask,
                                                              shift_direction_bit),
                                       .destination_high = (suffix & destination_high_bit) != 0,
                                       .source_high = (suffix & source_high_bit) != 0,
                                       .arithmetic = mode < 2,
                                       .saturate = mode == 1}};
}

std::expected<Instruction, DecodeError> decode_packed_logical_shift(std::uint16_t suffix) noexcept {
  constexpr auto logical_mode = 2U;
  if ((suffix >> 14U) != logical_mode) { return std::unexpected(DecodeError::unsupported); }
  constexpr auto reserved = 0x3000U;
  constexpr auto amount_mask = 0x3fU;
  constexpr auto sign = 0x20U;
  constexpr auto limit = 15;
  const auto amount = signed_field((suffix >> 3U) & amount_mask, sign);
  if ((suffix & reserved) != 0 || amount < -limit || amount > limit) {
    return std::unexpected(DecodeError::invalid_encoding);
  }
  return Instruction{.size_bytes = word_bytes,
                     .operation = PackedLogicalShift{.destination = data_register(suffix >> 9U),
                                                     .source = data_register(suffix),
                                                     .amount = amount}};
}

std::expected<Instruction, DecodeError> decode_bit_count(std::uint16_t suffix,
                                                         bool accumulator_form) noexcept {
  constexpr auto reserved_mask = 0x01c0U;
  if ((suffix & reserved_mask) != 0) { return std::unexpected(DecodeError::unsupported); }
  const auto mode = suffix >> 14U;
  const auto destination = data_register(suffix >> 9U);
  const auto data_source = data_register(suffix);
  if (accumulator_form && mode == 3) {
    return Instruction{.size_bytes = word_bytes,
                       .operation = DataUnary{.destination = destination,
                                              .source = data_source,
                                              .operation = UnaryOperation::ones}};
  }
  if (mode > (accumulator_form ? 1 : 2)) { return std::unexpected(DecodeError::unsupported); }
  const auto accumulator_source = mode == 0 ? Register::a0w : Register::a1w;
  const auto source = accumulator_form ? accumulator_source : data_source;
  const auto input =
      accumulator_form ? SignBitsInput::accumulator : static_cast<SignBitsInput>(mode);
  return Instruction{.size_bytes = word_bytes,
                     .operation =
                         SignBits{.destination = destination, .source = source, .input = input}};
}

Instruction decode_bit_field(std::uint16_t suffix) noexcept {
  constexpr auto deposit_bit = 0x8000U;
  constexpr auto sign_extend_bit = 0x4000U;
  return Instruction{.size_bytes = word_bytes,
                     .operation = BitField{.destination = data_register(suffix >> 9U),
                                           .source = data_register(suffix),
                                           .pattern = data_register(suffix >> 3U),
                                           .deposit = (suffix & deposit_bit) != 0,
                                           .sign_extend = (suffix & sign_extend_bit) != 0}};
}

std::expected<Instruction, DecodeError> decode_byte_align(std::uint16_t suffix) noexcept {
  const auto mode = static_cast<unsigned>(suffix) >> 14U;
  constexpr auto reserved_zero_bits = 0x3000U;
  if (mode == 3 || (suffix & reserved_zero_bits) != 0) {
    return std::unexpected(DecodeError::invalid_encoding);
  }
  return Instruction{.size_bytes = word_bytes,
                     .operation = ByteAlign{.destination = data_register(suffix >> 9U),
                                            .high_source = data_register(suffix),
                                            .low_source = data_register(suffix >> 3U),
                                            .shift = (mode + 1U) * 8U}};
}

std::expected<Instruction, DecodeError> decode_dsp_scalar(std::span<const std::byte> bytes,
                                                          std::uint16_t prefix) noexcept {
  constexpr auto arithmetic_mask = 0xffc0U;
  constexpr auto arithmetic_form = 0xc400U;
  constexpr auto shift_mask = 0xff9fU;
  constexpr auto register_word_shift = 0xc602U;
  constexpr auto immediate_word_shift = 0xc682U;
  constexpr auto immediate_accumulator_shift = 0xc683U;
  constexpr auto immediate_half_shift = 0xc680U;
  constexpr auto immediate_packed_shift = 0xc681U;
  constexpr auto pack_halves = 0xc604U;
  constexpr auto data_signbits = 0xc605U;
  constexpr auto accumulator_signbits_ones = 0xc606U;
  constexpr auto bit_field = 0xc60aU;
  constexpr auto byte_align = 0xc60dU;
  constexpr auto multiply_family_mask = 0xfe00U;
  constexpr auto mac_family = 0xc000U;
  constexpr auto multiply_family = 0xc200U;
  constexpr auto multi_nop = 0xc003U;
  const bool arithmetic = (prefix & arithmetic_mask) == arithmetic_form;
  const auto family = prefix & multiply_family_mask;
  const auto mode = multiply_mode(prefix);
  const bool shared_mode =
      mode == MultiplyMode::signed_fractional || mode == MultiplyMode::unsigned_fractional ||
      mode == MultiplyMode::truncated_unsigned_fractional || mode == MultiplyMode::signed_integer ||
      mode == MultiplyMode::unsigned_integer;
  const bool mac = family == mac_family && shared_mode;
  const bool multiply =
      family == multiply_family && (shared_mode || mode == MultiplyMode::truncated_fractional);
  const auto shift_form = prefix & shift_mask;
  if (!arithmetic && !mac && !multiply && shift_form != immediate_word_shift &&
      shift_form != immediate_half_shift && shift_form != immediate_packed_shift &&
      shift_form != immediate_accumulator_shift && prefix != data_signbits &&
      prefix != accumulator_signbits_ones && shift_form != register_word_shift &&
      prefix != pack_halves && prefix != bit_field && shift_form != byte_align) {
    return std::unexpected(DecodeError::unsupported);
  }
  if (bytes.size() < word_bytes) { return std::unexpected(DecodeError::truncated); }
  const auto suffix = read_halfword(bytes.subspan<halfword_bytes, halfword_bytes>());
  constexpr auto arithmetic_opcode_mask = 0x1fU;
  constexpr auto arithmetic_high_bit = 0x20U;
  if (arithmetic) {
    return decode_dsp_arithmetic(
        prefix & arithmetic_opcode_mask, (prefix & arithmetic_high_bit) != 0, suffix);
  }
  constexpr auto nop_mask = 0xfe00U;
  constexpr auto nop_form = 0x1800U;
  if (prefix == multi_nop && (suffix & nop_mask) == nop_form) {
    return Instruction{.size_bytes = word_bytes, .operation = Control::nop};
  }
  if (mac) { return decode_mac(prefix, suffix); }
  if (multiply) { return decode_multiply(prefix, suffix); }
  if (shift_form == register_word_shift) { return decode_dsp_word_register_shift(suffix); }
  if (shift_form == immediate_word_shift) { return decode_dsp_shift(suffix); }
  if (shift_form == immediate_half_shift) { return decode_dsp_half_shift(suffix); }
  if (shift_form == immediate_packed_shift) { return decode_packed_logical_shift(suffix); }
  if (shift_form == immediate_accumulator_shift) { return decode_accumulator_shift(suffix); }
  if (prefix == pack_halves) { return decode_pack_halves(suffix); }
  if (prefix == bit_field) { return decode_bit_field(suffix); }
  if (shift_form == byte_align) { return decode_byte_align(suffix); }
  return decode_bit_count(suffix, prefix == accumulator_signbits_ones);
}

constexpr auto multi_issue_bit = 0x0800U;
constexpr auto multi_issue_bytes = 8U;

std::expected<MemorySlot, DecodeError> decode_slot(std::span<const std::byte, halfword_bytes> bytes,
                                                   bool second) noexcept {
  const auto prefix = read_halfword(bytes);
  if (prefix == 0) { return MemorySlot{}; }
  constexpr auto memory_mask = 0xc000U;
  constexpr auto memory_form = 0x8000U;
  constexpr auto dag_mask = 0xfc00U;
  constexpr auto dag_form = 0x9c00U;
  if (second ? (prefix & dag_mask) != dag_form : (prefix & memory_mask) != memory_form) {
    return std::unexpected(DecodeError::invalid_encoding);
  }
  const auto decoded = decode(bytes);
  if (!decoded) { return std::unexpected(decoded.error()); }
  if (const auto *load = std::get_if<Load>(&decoded->operation)) { return *load; }
  if (const auto *store = std::get_if<Store>(&decoded->operation)) { return *store; }
  if (const auto *dag = std::get_if<DagModify>(&decoded->operation)) {
    if (second) { return std::unexpected(DecodeError::invalid_encoding); }
    return *dag;
  }
  return std::unexpected(DecodeError::unsupported);
}

std::uint64_t register_bit(Register reg) noexcept {
  return std::uint64_t{1} << static_cast<unsigned>(reg);
}

template <typename Transfer> std::uint64_t address_write(const Transfer &transfer) noexcept {
  return transfer.update == PointerUpdate::none ? 0 : register_bit(transfer.address);
}

std::uint64_t slot_writes(const MemorySlot &operation) noexcept {
  if (const auto *load = std::get_if<Load>(&operation)) {
    return register_bit(load->destination) | address_write(*load);
  }
  if (const auto *store = std::get_if<Store>(&operation)) { return address_write(*store); }
  if (const auto *dag = std::get_if<DagModify>(&operation)) { return register_bit(dag->index); }
  return 0;
}

std::uint64_t dsp_data_writes(const Instruction &dsp, std::uint16_t suffix) noexcept {
  if (const auto *quad = std::get_if<QuadArithmetic>(&dsp.operation)) {
    return register_bit(quad->sum_destination) | register_bit(quad->difference_destination);
  }
  if (const auto *mac = std::get_if<DspMac>(&dsp.operation)) {
    return (mac->lanes[0].writeback ? register_bit(mac->result_register(0)) : 0) |
           (mac->lanes[1].writeback ? register_bit(mac->result_register(1)) : 0);
  }
  if (const auto *multiply = std::get_if<DspMultiply>(&dsp.operation)) {
    return (multiply->lanes[0].enabled ? register_bit(multiply->result_register(0)) : 0) |
           (multiply->lanes[1].enabled ? register_bit(multiply->result_register(1)) : 0);
  }
  if (const auto *add = std::get_if<AccumulatorAdd>(&dsp.operation)) {
    return add->destination ? register_bit(*add->destination) : 0;
  }
  if (std::holds_alternative<Control>(dsp.operation) ||
      std::holds_alternative<AccumulatorShift>(dsp.operation) ||
      std::holds_alternative<AccumulatorClear>(dsp.operation) ||
      std::holds_alternative<AccumulatorLoad>(dsp.operation)) {
    return 0;
  }
  return register_bit(data_register(suffix >> 9U));
}

std::expected<Instruction, DecodeError> decode_parallel(std::span<const std::byte> bytes,
                                                        std::uint16_t prefix) noexcept {
  if (bytes.size() < multi_issue_bytes) { return std::unexpected(DecodeError::truncated); }
  const auto dsp = decode_dsp_scalar(bytes, static_cast<std::uint16_t>(prefix & ~multi_issue_bit));
  if (!dsp) { return std::unexpected(dsp.error()); }
  const auto first = decode_slot(bytes.subspan<word_bytes, halfword_bytes>(), false);
  if (!first) { return std::unexpected(first.error()); }
  const auto second =
      decode_slot(bytes.subspan<word_bytes + halfword_bytes, halfword_bytes>(), true);
  if (!second) { return std::unexpected(second.error()); }

  const auto suffix = read_halfword(bytes.subspan<halfword_bytes, halfword_bytes>());
  const auto dsp_writes = dsp_data_writes(*dsp, suffix);
  const auto first_writes = slot_writes(*first);
  const auto second_writes = slot_writes(*second);
  if ((std::holds_alternative<Store>(*first) && std::holds_alternative<Store>(*second)) ||
      ((dsp_writes | first_writes) & second_writes) != 0 || (dsp_writes & first_writes) != 0) {
    return std::unexpected(DecodeError::invalid_encoding);
  }
  return Instruction{.size_bytes = multi_issue_bytes,
                     .operation = dsp->operation,
                     .memory_slots = std::array{*first, *second}};
}

std::expected<Instruction, DecodeError> decode_status(std::uint16_t prefix) noexcept {
  const auto status = prefix & 0x1fU;
  if (status == 5U) { return std::unexpected(DecodeError::invalid_encoding); }
  return Instruction{.size_bytes = halfword_bytes,
                     .operation =
                         StatusBit{.index = static_cast<std::uint8_t>(status),
                                   .operation = static_cast<FlagOperation>((prefix >> 5U) & 3U),
                                   .write_status = (prefix & 0x80U) != 0}};
}

std::expected<Instruction, DecodeError> decode_condition_transfer(std::uint16_t prefix) noexcept {
  constexpr auto data_transfer_mask = 0xffe0U;
  constexpr auto data_transfer = 0x0200U;
  constexpr auto status_transfer_bit = 0x0100U;
  if ((prefix & status_transfer_bit) != 0) { return decode_status(prefix); }
  if ((prefix & data_transfer_mask) != data_transfer) {
    return std::unexpected(DecodeError::unsupported);
  }

  const auto mode = static_cast<ConditionMode>((prefix >> 3U) & 3U);
  const auto data = data_register(prefix);
  if (mode > ConditionMode::from_data && (mode != ConditionMode::invert || data != Register::r0)) {
    return std::unexpected(DecodeError::invalid_encoding);
  }
  return Instruction{.size_bytes = halfword_bytes,
                     .operation = ConditionTransfer{.data = data, .mode = mode}};
}

std::expected<Instruction, DecodeError> decode_dsp(std::span<const std::byte> bytes,
                                                   std::uint16_t prefix) noexcept {
  if ((prefix & multi_issue_bit) != 0) { return decode_parallel(bytes, prefix); }
  return decode_dsp_scalar(bytes, prefix);
}

Instruction decode_compute(std::uint16_t prefix) noexcept {
  const auto opcode = (prefix >> 9U) & 7U;
  const auto dst = (prefix >> 6U) & data_register_mask;
  const auto left = prefix & data_register_mask;
  const auto right = (prefix >> 3U) & data_register_mask;
  if (opcode < 5U) {
    return Instruction{.size_bytes = halfword_bytes,
                       .operation = DataBinary{.destination = data_register(dst),
                                               .left = data_register(left),
                                               .right = data_register(right),
                                               .operation = static_cast<BinaryOperation>(opcode)}};
  }
  return Instruction{.size_bytes = halfword_bytes,
                     .operation = PointerSum{.destination = bank_register(Register::p0, dst),
                                             .left = bank_register(Register::p0, left),
                                             .right = bank_register(Register::p0, right),
                                             .shift = static_cast<std::uint8_t>(opcode - 5U)}};
}

std::expected<Instruction, DecodeError> decode_register_alu(std::uint16_t prefix) noexcept {
  const auto destination = data_register(prefix);
  const auto source = data_register(prefix >> 3U);
  const auto opcode = (prefix >> 6U) & 0xfU;
  constexpr auto data_mask = 0xfc00U;
  constexpr auto data_form = 0x4000U;
  if ((prefix & data_mask) == data_form) {
    if (opcode <= static_cast<unsigned>(RegisterShiftMode::logical_left)) {
      return Instruction{.size_bytes = halfword_bytes,
                         .operation =
                             RegisterShift{.destination = destination,
                                           .magnitude = source,
                                           .mode = static_cast<RegisterShiftMode>(opcode)}};
    }
    if (opcode == 3U) {
      return Instruction{.size_bytes = halfword_bytes,
                         .operation = DataBinary{.destination = destination,
                                                 .left = destination,
                                                 .right = source,
                                                 .operation = BinaryOperation::multiply}};
    }
    if (opcode == 4U || opcode == 5U) {
      return Instruction{.size_bytes = halfword_bytes,
                         .operation =
                             DataAddShift{.destination = destination,
                                          .source = source,
                                          .shift = static_cast<std::uint8_t>(opcode - 3U)}};
    }
    if (opcode == 8U || opcode == 9U) {
      return Instruction{
          .size_bytes = halfword_bytes,
          .operation =
              DivisionStep{.dividend = destination, .divisor = source, .initialize = opcode == 9U}};
    }
    if (opcode < 10U) { return std::unexpected(DecodeError::unsupported); }
    return Instruction{.size_bytes = halfword_bytes,
                       .operation = DataUnary{.destination = destination,
                                              .source = source,
                                              .operation = static_cast<UnaryOperation>(opcode)}};
  }
  const auto pointer_op = opcode & 7U;
  if (pointer_op == 2U) { return std::unexpected(DecodeError::invalid_encoding); }
  return Instruction{.size_bytes = halfword_bytes,
                     .operation = PointerCompute{
                         .destination = bank_register(Register::p0, prefix & data_register_mask),
                         .source = bank_register(Register::p0, (prefix >> 3U) & data_register_mask),
                         .operation = static_cast<PointerOperation>(pointer_op)}};
}

Instruction decode_conditional_move(std::uint16_t prefix) noexcept {
  const auto destination = (prefix & 0x80U) == 0 ? Register::r0 : Register::p0;
  const auto source = (prefix & 0x40U) == 0 ? Register::r0 : Register::p0;
  return Instruction{
      .size_bytes = halfword_bytes,
      .operation = RegisterMove{
          .destination = bank_register(destination, (prefix >> 3U) & data_register_mask),
          .source = bank_register(source, prefix & data_register_mask),
          .condition = (prefix & 0x100U) != 0 ? MoveCondition::if_set : MoveCondition::if_clear}};
}

Instruction memory_transfer(Load load, bool write, std::size_t size) noexcept {
  if (!write) { return Instruction{.size_bytes = size, .operation = load}; }
  constexpr std::array parts{StorePart::low_byte, StorePart::low_half, StorePart::word};
  const auto index = load.width == MemoryWidth::word ? 2U : static_cast<unsigned>(load.width) - 1U;
  const auto part = load.part == LoadPart::high_half ? StorePart::high_half : parts[index];
  return Instruction{.size_bytes = size,
                     .operation = Store{.address = load.address,
                                        .source = load.destination,
                                        .part = part,
                                        .update = load.update,
                                        .modifier = load.modifier,
                                        .displacement = load.displacement}};
}

std::expected<Instruction, DecodeError> decode_dag_memory(std::uint16_t prefix) noexcept {
  constexpr auto modify_register_mask = 0xff60U;
  constexpr auto modify_register = 0x9e60U;
  constexpr auto modify_immediate_mask = 0xfff0U;
  constexpr auto modify_immediate = 0x9f60U;
  const auto index = bank_register(Register::i0, prefix & 3U);
  if ((prefix & modify_register_mask) == modify_register) {
    const bool subtract = (prefix & 0x0010U) != 0;
    const bool reverse = (prefix & 0x0080U) != 0;
    if (subtract && reverse) { return std::unexpected(DecodeError::invalid_encoding); }
    auto arithmetic = subtract ? DagArithmetic::subtract : DagArithmetic::add;
    if (reverse) { arithmetic = DagArithmetic::reverse_carry_add; }
    return Instruction{.size_bytes = halfword_bytes,
                       .operation =
                           DagModify{.index = index,
                                     .operand = bank_register(Register::m0, (prefix >> 2U) & 3U),
                                     .arithmetic = arithmetic}};
  }
  if ((prefix & modify_immediate_mask) == modify_immediate) {
    const auto magnitude = (prefix & 0x0008U) != 0 ? 4U : 2U;
    const auto arithmetic = (prefix & 0x0004U) != 0 ? DagArithmetic::subtract : DagArithmetic::add;
    return Instruction{
        .size_bytes = halfword_bytes,
        .operation = DagModify{.index = index, .operand = magnitude, .arithmetic = arithmetic}};
  }
  constexpr std::array updates{PointerUpdate::increment,
                               PointerUpdate::decrement,
                               PointerUpdate::none,
                               PointerUpdate::modifier};
  constexpr auto store_bit = 0x0200U;
  const auto update = updates[(prefix >> 7U) & 3U];
  const auto field = (prefix >> 5U) & 3U;
  const bool uses_modifier = update == PointerUpdate::modifier;
  if (!uses_modifier && field == 3U) { return std::unexpected(DecodeError::invalid_encoding); }
  const auto part = uses_modifier ? LoadPart::word : static_cast<LoadPart>(field);
  return memory_transfer(
      Load{.address = bank_register(Register::i0, (prefix >> 3U) & 3U),
           .destination = data_register(prefix),
           .width = part == LoadPart::word ? MemoryWidth::word : MemoryWidth::halfword,
           .part = part,
           .update = update,
           .modifier = bank_register(Register::m0, uses_modifier ? field : 0U)},
      (prefix & store_bit) != 0,
      halfword_bytes);
}

std::expected<Instruction, DecodeError> decode_indexed_memory(std::uint32_t encoding) noexcept {
  const auto prefix = encoding >> 16U;
  const auto suffix = static_cast<std::uint16_t>(encoding);
  const auto size = (prefix >> 6U) & 3U;
  const bool write = (prefix & 0x0200U) != 0;
  const bool alternate = (prefix & 0x0100U) != 0;
  if (size >= memory_widths.size() || (size != 0 && write && alternate)) {
    return std::unexpected(DecodeError::invalid_encoding);
  }
  const auto width = memory_widths[size];
  const auto bank = size == 0 && alternate ? Register::p0 : Register::r0;
  const auto offset = static_cast<std::int32_t>(std::bit_cast<std::int16_t>(suffix));
  return memory_transfer(
      Load{.address = bank_register(Register::p0, (prefix >> 3U) & data_register_mask),
           .destination = bank_register(bank, prefix & data_register_mask),
           .width = width,
           .sign_extend = size != 0 && alternate,
           .displacement = offset * static_cast<std::int32_t>(width)},
      write,
      word_bytes);
}

std::expected<Instruction, DecodeError> decode_extended(std::span<const std::byte> bytes,
                                                        std::uint16_t prefix) noexcept {
  constexpr auto loop_mask = 0xff80U;
  constexpr auto loop_setup = 0xe080U;
  constexpr auto long_branch_mask = 0xfe00U;
  constexpr auto long_branch = 0xe200U;
  constexpr auto long_load_mask = 0xff00U;
  constexpr auto long_load = 0xe100U;
  constexpr auto indexed_memory_mask = 0xfc00U;
  constexpr auto indexed_memory = 0xe400U;
  constexpr auto stack_frame_mask = 0xfffeU;
  constexpr auto stack_frame = 0xe800U;
  const bool is_indexed = (prefix & indexed_memory_mask) == indexed_memory;
  const bool is_frame = (prefix & stack_frame_mask) == stack_frame;
  const bool is_loop = (prefix & loop_mask) == loop_setup;
  const bool is_branch = (prefix & long_branch_mask) == long_branch;
  if (!is_loop && !is_branch && !is_indexed && !is_frame &&
      (prefix & long_load_mask) != long_load) {
    return std::unexpected(DecodeError::unsupported);
  }
  if (bytes.size() < word_bytes) { return std::unexpected(DecodeError::truncated); }
  const auto suffix = read_halfword(bytes.subspan<halfword_bytes, halfword_bytes>());
  if (is_loop) { return decode_loop_setup(prefix, suffix); }
  if (is_branch) { return decode_long_branch(prefix, suffix); }
  if (is_indexed) {
    return decode_indexed_memory((static_cast<std::uint32_t>(prefix) << 16U) | suffix);
  }
  if (is_frame) {
    const bool link = (prefix & 1U) == 0;
    if (!link && suffix != 0) { return std::unexpected(DecodeError::invalid_encoding); }
    return Instruction{
        .size_bytes = word_bytes,
        .operation = StackFrame{.size = static_cast<std::uint32_t>(suffix) * 4U, .link = link}};
  }

  constexpr auto register_mask = 0x001fU;
  constexpr auto mode_mask = 0x0007U;
  const auto destination = static_cast<Register>(prefix & register_mask);
  const auto mode = static_cast<ImmediateWrite>((prefix >> 5U) & mode_mask);
  switch (mode) {
    case ImmediateWrite::low_half:
    case ImmediateWrite::sign_extended:
    case ImmediateWrite::high_half:
    case ImmediateWrite::zero_extended:
      return Instruction{.size_bytes = word_bytes,
                         .operation = ImmediateLoad{
                             .destination = destination, .immediate = suffix, .write = mode}};
  }
  return std::unexpected(DecodeError::invalid_encoding);
}

Instruction decode_pointer_modified(std::uint16_t prefix) noexcept {
  const auto pointer = prefix & data_register_mask;
  const auto modifier = (prefix >> 3U) & data_register_mask;
  const auto operation = (prefix >> 9U) & 3U;
  constexpr auto write_bit = 0x0800U;
  const bool write = (prefix & write_bit) != 0;
  constexpr auto extending_load = 3U;
  constexpr std::array parts{
      LoadPart::word, LoadPart::low_half, LoadPart::high_half, LoadPart::word};
  return memory_transfer(
      Load{.address = bank_register(Register::p0, pointer),
           .destination = data_register(prefix >> 6U),
           .width = operation == 0 ? MemoryWidth::word : MemoryWidth::halfword,
           .sign_extend = operation == extending_load && write,
           .part = parts[operation],
           .update = pointer == modifier ? PointerUpdate::none : PointerUpdate::modifier,
           .modifier = bank_register(Register::p0, modifier)},
      operation != extending_load && write,
      halfword_bytes);
}

std::expected<Instruction, DecodeError> decode_pointer_memory(std::uint16_t prefix) noexcept {
  const auto size = (prefix >> 10U) & 3U;
  const auto update = (prefix >> 7U) & 3U;
  const bool alternate = (prefix & 0x0040U) != 0;
  const bool write = (prefix & 0x0200U) != 0;
  if (size >= memory_widths.size() || update == 3U || (size != 0 && write && alternate)) {
    return std::unexpected(DecodeError::invalid_encoding);
  }
  constexpr std::array updates{
      PointerUpdate::increment, PointerUpdate::decrement, PointerUpdate::none};
  const auto pointer = (prefix >> 3U) & data_register_mask;
  const auto data = prefix & data_register_mask;
  const auto bank = size == 0 && alternate ? Register::p0 : Register::r0;
  if (!write && bank == Register::p0 && pointer == data && updates[update] != PointerUpdate::none) {
    return std::unexpected(DecodeError::invalid_encoding);
  }
  return memory_transfer(Load{.address = bank_register(Register::p0, pointer),
                              .destination = bank_register(bank, data),
                              .width = memory_widths[size],
                              .sign_extend = size != 0 && alternate,
                              .update = updates[update]},
                         write,
                         halfword_bytes);
}

std::expected<Instruction, DecodeError> decode_offset_memory(std::uint16_t prefix) noexcept {
  constexpr auto frame_form = 0xb800U;
  constexpr auto frame_mask = 0xfc00U;
  constexpr auto frame_offset_mask = 0x1fU;
  const auto data = prefix & data_register_mask;
  if ((prefix & frame_mask) == frame_form) {
    constexpr auto slots = 32;
    const auto offset = static_cast<std::int32_t>((prefix >> 4U) & frame_offset_mask) - slots;
    const auto bank = (prefix & 8U) == 0 ? Register::r0 : Register::p0;
    return memory_transfer(Load{.address = Register::fp,
                                .destination = bank_register(bank, data),
                                .width = MemoryWidth::word,
                                .displacement = offset * 4},
                           (prefix & 0x0200U) != 0,
                           halfword_bytes);
  }
  const auto operation = (prefix >> 10U) & 3U;
  const bool write = (prefix & 0x1000U) != 0;
  const bool sign = operation == 2;
  if (sign && write) { return std::unexpected(DecodeError::invalid_encoding); }
  constexpr std::array widths{
      MemoryWidth::word, MemoryWidth::halfword, MemoryWidth::halfword, MemoryWidth::word};
  const auto width = widths[operation];
  const auto bank = operation == 3 ? Register::p0 : Register::r0;
  const auto offset = static_cast<std::int32_t>((prefix >> 6U) & 0xfU);
  return memory_transfer(
      Load{.address = bank_register(Register::p0, (prefix >> 3U) & data_register_mask),
           .destination = bank_register(bank, data),
           .width = width,
           .sign_extend = sign,
           .displacement = offset * static_cast<std::int32_t>(width)},
      write,
      halfword_bytes);
}

std::expected<Instruction, DecodeError> decode_compare(std::uint16_t prefix) noexcept {
  constexpr auto last_scalar_comparison = static_cast<unsigned>(Comparison::unsigned_at_most);
  const auto operation = (prefix >> 7U) & data_register_mask;
  if (operation > last_scalar_comparison) { return std::unexpected(DecodeError::unsupported); }
  const auto bank = (prefix & 0x0040U) == 0 ? Register::r0 : Register::p0;
  const auto left = bank_register(bank, prefix & data_register_mask);
  const auto operand = (prefix >> 3U) & data_register_mask;
  std::variant<Register, std::int32_t> right = bank_register(bank, operand);
  if ((prefix & 0x0400U) != 0) {
    const auto value = static_cast<std::int32_t>(operand);
    right = operation < static_cast<unsigned>(Comparison::unsigned_less) ? signed_field(operand, 4)
                                                                         : value;
  }
  return Instruction{
      .size_bytes = halfword_bytes,
      .operation =
          Compare{.left = left, .right = right, .operation = static_cast<Comparison>(operation)}};
}

std::expected<Instruction, DecodeError> decode_stack_register(std::uint16_t prefix) noexcept {
  const auto group = (prefix >> 3U) & data_register_mask;
  const bool push = (prefix & 0x0040U) != 0;
  if (!push && group < 2U) { return std::unexpected(DecodeError::invalid_encoding); }
  const auto reg = move_register(group, prefix & data_register_mask);
  if (!reg) { return std::unexpected(DecodeError::unsupported); }
  return Instruction{.size_bytes = halfword_bytes,
                     .operation = StackRegister{.reg = *reg, .push = push}};
}

std::expected<Instruction, DecodeError> decode_stack_registers(std::uint16_t prefix) noexcept {
  constexpr auto data_enable = 0x0100U;
  constexpr auto pointer_enable = 0x0080U;
  const bool data = (prefix & data_enable) != 0;
  const bool pointers = (prefix & pointer_enable) != 0;
  const auto first_data = static_cast<std::uint8_t>((prefix >> 3U) & data_register_mask);
  const auto first_pointer = static_cast<std::uint8_t>(prefix & data_register_mask);
  if ((!data && !pointers) || (!data && first_data != 0) || (!pointers && first_pointer != 0) ||
      first_pointer > 5) {
    return std::unexpected(DecodeError::invalid_encoding);
  }
  return Instruction{.size_bytes = halfword_bytes,
                     .operation =
                         StackRegisters{.first_data = data ? first_data : std::uint8_t{8},
                                        .first_pointer = pointers ? first_pointer : std::uint8_t{6},
                                        .push = (prefix & 0x0040U) != 0}};
}

std::expected<Instruction, DecodeError> decode_control(std::uint16_t prefix) noexcept {
  constexpr auto nop = 0x0000U;
  constexpr auto rts = 0x0010U;
  constexpr auto rti = 0x0011U;
  constexpr auto idle = 0x0020U;
  constexpr auto csync = 0x0023U;
  constexpr auto ssync = 0x0024U;
  switch (prefix) {
    case idle: return Instruction{.size_bytes = halfword_bytes, .operation = Control::idle};
    case ssync: return Instruction{.size_bytes = halfword_bytes, .operation = Control::system_sync};
    case nop: return Instruction{.size_bytes = halfword_bytes, .operation = Control::nop};
    case rts:
      return Instruction{.size_bytes = halfword_bytes, .operation = Control::return_subroutine};
    case rti:
      return Instruction{.size_bytes = halfword_bytes, .operation = Control::return_interrupt};
    case csync: return Instruction{.size_bytes = halfword_bytes, .operation = Control::core_sync};
    default: break;
  }

  constexpr auto function_mask = 0xfff0U;
  constexpr auto cli = 0x0030U;
  constexpr auto sti = 0x0040U;
  constexpr auto raise = 0x0090U;
  const auto function = prefix & function_mask;
  const auto operand = static_cast<std::uint8_t>(prefix & 0xfU);
  if (function == cli || function == sti) {
    if (operand > 7) { return std::unexpected(DecodeError::invalid_encoding); }
    const auto operation =
        function == cli ? InterruptOperation::disable : InterruptOperation::enable;
    return Instruction{.size_bytes = halfword_bytes,
                       .operation = InterruptControl{.operation = operation, .operand = operand}};
  }
  if (function == raise) {
    if (operand < 6) { return std::unexpected(DecodeError::unsupported); }
    return Instruction{
        .size_bytes = halfword_bytes,
        .operation = InterruptControl{.operation = InterruptOperation::raise, .operand = operand}};
  }

  constexpr auto indirect_mask = 0xfff8U;
  constexpr auto indirect_jump = 0x0050U;
  constexpr auto indirect_call = 0x0060U;
  constexpr auto relative_call = 0x0070U;
  constexpr auto relative_jump = 0x0080U;
  const auto indirect = prefix & indirect_mask;
  const auto relative = indirect == relative_call || indirect == relative_jump;
  if (indirect == indirect_jump || indirect == indirect_call || relative) {
    return Instruction{
        .size_bytes = halfword_bytes,
        .operation = Branch{.target = bank_register(Register::p0, prefix & data_register_mask),
                            .link = indirect == indirect_call || indirect == relative_call,
                            .register_relative_to_pc = relative}};
  }
  return std::unexpected(DecodeError::unsupported);
}

std::expected<Instruction, DecodeError> decode_scalar(std::uint16_t prefix) noexcept {
  constexpr auto compare_mask = 0xf800U;
  constexpr auto scalar_compare = 0x0800U;
  constexpr auto stack_registers = 0x0400U;
  constexpr auto stack_register_mask = 0xfe00U;
  if ((prefix & compare_mask) == scalar_compare) { return decode_compare(prefix); }
  if ((prefix & stack_register_mask) == stack_registers) { return decode_stack_registers(prefix); }

  constexpr auto branch_mask = 0xf000U;
  constexpr auto conditional_branch = 0x1000U;
  constexpr auto short_jump = 0x2000U;
  if ((prefix & branch_mask) == conditional_branch) {
    constexpr auto displacement_mask = 0x03ffU;
    return Instruction{.size_bytes = halfword_bytes,
                       .operation = ConditionalBranch{
                           .displacement = signed_field(prefix & displacement_mask, 0x0200U) * 2,
                           .when_set = (prefix & 0x0800U) != 0,
                           .predict_taken = (prefix & 0x0400U) != 0}};
  }
  if ((prefix & branch_mask) == short_jump) {
    constexpr auto displacement_mask = 0x0fffU;
    return Instruction{
        .size_bytes = halfword_bytes,
        .operation =
            Branch{.target = signed_field(prefix & displacement_mask, 0x0800U) * 2, .link = false}};
  }
  constexpr auto compute_three_operands = 0x5000U;
  if ((prefix & branch_mask) == compute_three_operands) { return decode_compute(prefix); }
  constexpr auto short_load_mask = 0xf400U;
  constexpr auto short_load = 0x6000U;
  constexpr auto add_mask = 0xf400U;
  constexpr auto add_form = 0x6400U;
  if ((prefix & short_load_mask) == short_load || (prefix & add_mask) == add_form) {
    constexpr auto pointer_form = 0x0800U;
    constexpr auto immediate_mask = 0x007fU;
    constexpr auto immediate_sign = 0x0040U;
    const auto bank = (prefix & pointer_form) != 0 ? Register::p0 : Register::r0;
    const auto destination = bank_register(bank, prefix & data_register_mask);
    const auto immediate = (prefix >> 3U) & immediate_mask;
    if ((prefix & add_mask) == add_form) {
      const auto displacement = static_cast<std::int32_t>(immediate ^ immediate_sign) -
                                static_cast<std::int32_t>(immediate_sign);
      if (bank == Register::p0) {
        return Instruction{
            .size_bytes = halfword_bytes,
            .operation = PointerAdd{.destination = destination, .displacement = displacement}};
      }
      return Instruction{.size_bytes = halfword_bytes,
                         .operation =
                             DataAdd{.destination = destination, .immediate = displacement}};
    }
    const auto extended = static_cast<std::uint16_t>((immediate ^ immediate_sign) - immediate_sign);
    return Instruction{.size_bytes = halfword_bytes,
                       .operation = ImmediateLoad{.destination = destination,
                                                  .immediate = extended,
                                                  .write = ImmediateWrite::sign_extended}};
  }

  return std::unexpected(DecodeError::unsupported);
}

}

std::expected<Instruction, DecodeError> decode(std::span<const std::byte> bytes) noexcept {
  if (bytes.size() < halfword_bytes) { return std::unexpected(DecodeError::truncated); }
  const auto prefix = read_halfword(bytes.first<halfword_bytes>());
  constexpr auto program_control_mask = 0xff00U;
  if ((prefix & program_control_mask) == 0) { return decode_control(prefix); }
  constexpr auto condition_transfer_mask = 0xfe00U;
  constexpr auto condition_transfer = 0x0200U;
  if ((prefix & condition_transfer_mask) == condition_transfer) {
    return decode_condition_transfer(prefix);
  }

  constexpr auto register_move_mask = 0xf000U;
  constexpr auto register_move = 0x3000U;
  if ((prefix & register_move_mask) == register_move) { return decode_register_move(prefix); }

  constexpr auto stack_register_mask = 0xff80U;
  constexpr auto stack_register = 0x0100U;
  if ((prefix & stack_register_mask) == stack_register) { return decode_stack_register(prefix); }

  constexpr auto conditional_move_mask = 0xfe00U;
  constexpr auto conditional_move = 0x0600U;
  constexpr auto short_alu_mask = 0xf800U;
  constexpr auto logical_immediate = 0x4800U;
  constexpr auto register_alu = 0x4000U;
  if ((prefix & conditional_move_mask) == conditional_move) {
    return decode_conditional_move(prefix);
  }
  if ((prefix & short_alu_mask) == logical_immediate) {
    constexpr auto immediate_mask = 0x1fU;
    return Instruction{
        .size_bytes = halfword_bytes,
        .operation = LogicalImmediate{
            .destination = data_register(prefix),
            .operation = static_cast<LogicalOperation>((prefix >> 8U) & 7U),
            .immediate = static_cast<std::uint8_t>((prefix >> 3U) & immediate_mask)}};
  }
  if ((prefix & short_alu_mask) == register_alu) { return decode_register_alu(prefix); }

  constexpr auto pointer_modified_mask = 0xf000U;
  constexpr auto pointer_modified = 0x8000U;
  if ((prefix & pointer_modified_mask) == pointer_modified) {
    return decode_pointer_modified(prefix);
  }

  constexpr auto dag_mask = 0xfc00U;
  constexpr auto pointer_memory = 0x9000U;
  constexpr auto dag_memory = 0x9c00U;
  if ((prefix & dag_mask) == dag_memory) { return decode_dag_memory(prefix); }
  if (prefix >= pointer_memory && prefix < dag_memory) { return decode_pointer_memory(prefix); }
  if ((prefix >> 13U) == 5U) { return decode_offset_memory(prefix); }
  if (const auto scalar = decode_scalar(prefix);
      scalar || scalar.error() != DecodeError::unsupported) {
    return scalar;
  }

  constexpr auto dsp_scalar = 0xc000U;
  if ((prefix & register_move_mask) == dsp_scalar) { return decode_dsp(bytes, prefix); }
  return decode_extended(bytes, prefix);
}

}

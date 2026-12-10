// SPDX-License-Identifier: GPL-3.0-only
#include "blackfin/decode.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>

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
  constexpr std::array loop_registers{
      Register::lc0, Register::lt0, Register::lb0, Register::lc1, Register::lt1, Register::lb1};
  if (group < dag_group_count) { return static_cast<Register>((group * 8U) + index); }
  if (group == system_group && index < loop_registers.size()) { return loop_registers[index]; }
  if (group == 4 && index == 6) { return Register::astat; }
  if (group == 4 && index == 7) { return Register::rets; }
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

std::expected<Instruction, DecodeError> decode_extended(std::span<const std::byte> bytes,
                                                        std::uint16_t prefix) noexcept {
  constexpr auto loop_mask = 0xff80U;
  constexpr auto loop_setup = 0xe080U;
  constexpr auto long_branch_mask = 0xfe00U;
  constexpr auto long_branch = 0xe200U;
  constexpr auto long_load_mask = 0xff00U;
  constexpr auto long_load = 0xe100U;
  const bool is_loop = (prefix & loop_mask) == loop_setup;
  const bool is_branch = (prefix & long_branch_mask) == long_branch;
  if (!is_loop && !is_branch && (prefix & long_load_mask) != long_load) {
    return std::unexpected(DecodeError::unsupported);
  }
  if (bytes.size() < word_bytes) { return std::unexpected(DecodeError::truncated); }
  const auto suffix = read_halfword(bytes.subspan<halfword_bytes, halfword_bytes>());
  if (is_loop) { return decode_loop_setup(prefix, suffix); }
  if (is_branch) { return decode_long_branch(prefix, suffix); }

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

std::expected<Instruction, DecodeError> decode_pointer_word_store(std::uint16_t prefix) noexcept {
  const auto update = (prefix >> 7U) & 3U;
  if (update == 3U) { return std::unexpected(DecodeError::invalid_encoding); }
  constexpr std::array updates{
      PointerUpdate::increment, PointerUpdate::decrement, PointerUpdate::none};
  constexpr auto pointer_source = 0x40U;
  const auto source_bank = (prefix & pointer_source) == 0 ? Register::r0 : Register::p0;
  return Instruction{
      .size_bytes = halfword_bytes,
      .operation =
          Store{.address = bank_register(Register::p0, (prefix >> 3U) & data_register_mask),
                .source = bank_register(source_bank, prefix & data_register_mask),
                .part = StorePart::word,
                .update = updates[update]}};
}

std::expected<Instruction, DecodeError> decode_control(std::uint16_t prefix) noexcept {
  constexpr auto nop = 0x0000U;
  constexpr auto rts = 0x0010U;
  constexpr auto rti = 0x0011U;
  constexpr auto csync = 0x0023U;
  switch (prefix) {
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
  const auto indirect = prefix & indirect_mask;
  if (indirect == indirect_jump || indirect == indirect_call) {
    return Instruction{
        .size_bytes = halfword_bytes,
        .operation = Branch{.target = bank_register(Register::p0, prefix & data_register_mask),
                            .link = indirect == indirect_call}};
  }
  return std::unexpected(DecodeError::unsupported);
}

}

std::expected<Instruction, DecodeError> decode(std::span<const std::byte> bytes) noexcept {
  if (bytes.size() < halfword_bytes) { return std::unexpected(DecodeError::truncated); }
  const auto prefix = read_halfword(bytes.first<halfword_bytes>());
  constexpr auto program_control_mask = 0xff00U;
  if ((prefix & program_control_mask) == 0) { return decode_control(prefix); }

  constexpr auto register_move_mask = 0xf000U;
  constexpr auto register_move = 0x3000U;
  if ((prefix & register_move_mask) == register_move) { return decode_register_move(prefix); }

  constexpr auto push_mask = 0xffc0U;
  constexpr auto stack_push = 0x0140U;
  if ((prefix & push_mask) == stack_push) {
    const auto source = move_register((prefix >> 3U) & 7U, prefix & 7U);
    if (!source) { return std::unexpected(DecodeError::unsupported); }
    return Instruction{.size_bytes = halfword_bytes, .operation = StackPush{.source = *source}};
  }

  constexpr auto logical_mask = 0xff00U;
  constexpr auto bitset_immediate = 0x4a00U;
  constexpr auto shift_left_immediate = 0x4f00U;
  constexpr auto logical_immediate_mask = 0x1fU;
  const auto logical = prefix & logical_mask;
  if (logical == bitset_immediate || logical == shift_left_immediate) {
    const auto operation =
        logical == bitset_immediate ? LogicalOperation::set_bit : LogicalOperation::shift_left;
    return Instruction{
        .size_bytes = halfword_bytes,
        .operation = LogicalImmediate{
            .destination = bank_register(Register::r0, prefix & 7U),
            .operation = operation,
            .immediate = static_cast<std::uint8_t>((prefix >> 3U) & logical_immediate_mask)}};
  }

  constexpr auto pointer_half_store_mask = 0xfe00U;
  constexpr auto pointer_low_store = 0x8a00U;
  constexpr auto pointer_high_store = 0x8c00U;
  const auto pointer_transfer = prefix & pointer_half_store_mask;
  if (pointer_transfer == pointer_low_store || pointer_transfer == pointer_high_store) {
    const auto pointer = prefix & data_register_mask;
    const auto modifier = (prefix >> 3U) & data_register_mask;
    if (pointer != modifier) { return std::unexpected(DecodeError::unsupported); }
    const auto source = bank_register(Register::r0, (prefix >> 6U) & data_register_mask);
    const auto part =
        pointer_transfer == pointer_low_store ? StorePart::low_half : StorePart::high_half;
    return Instruction{
        .size_bytes = halfword_bytes,
        .operation =
            Store{.address = bank_register(Register::p0, pointer), .source = source, .part = part}};
  }

  constexpr auto dag_store_mask = 0xffe0U;
  constexpr auto dag_store = 0x9f00U;
  if ((prefix & dag_store_mask) == dag_store) {
    const auto index = (prefix >> 3U) & 3U;
    return Instruction{.size_bytes = halfword_bytes,
                       .operation =
                           Store{.address = bank_register(Register::i0, index),
                                 .source = bank_register(Register::r0, prefix & data_register_mask),
                                 .part = StorePart::word}};
  }
  constexpr auto pointer_word_store_mask = 0xfe00U;
  constexpr auto pointer_word_store = 0x9200U;
  if ((prefix & pointer_word_store_mask) == pointer_word_store) {
    return decode_pointer_word_store(prefix);
  }

  constexpr auto short_load_mask = 0xf400U;
  constexpr auto short_load = 0x6000U;
  constexpr auto pointer_add_mask = 0xfc00U;
  constexpr auto pointer_add = 0x6c00U;
  if ((prefix & short_load_mask) == short_load || (prefix & pointer_add_mask) == pointer_add) {
    constexpr auto pointer_form = 0x0800U;
    constexpr auto immediate_mask = 0x007fU;
    constexpr auto immediate_sign = 0x0040U;
    const auto bank = (prefix & pointer_form) != 0 ? Register::p0 : Register::r0;
    const auto destination = bank_register(bank, prefix & data_register_mask);
    const auto immediate = (prefix >> 3U) & immediate_mask;
    if ((prefix & pointer_add_mask) == pointer_add) {
      const auto displacement = static_cast<std::int32_t>(immediate ^ immediate_sign) -
                                static_cast<std::int32_t>(immediate_sign);
      return Instruction{.size_bytes = halfword_bytes,
                         .operation =
                             PointerAdd{.destination = destination, .displacement = displacement}};
    }
    const auto extended = static_cast<std::uint16_t>((immediate ^ immediate_sign) - immediate_sign);
    return Instruction{.size_bytes = halfword_bytes,
                       .operation = ImmediateLoad{.destination = destination,
                                                  .immediate = extended,
                                                  .write = ImmediateWrite::sign_extended}};
  }

  return decode_extended(bytes, prefix);
}

}

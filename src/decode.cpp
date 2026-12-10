// SPDX-License-Identifier: GPL-3.0-only
#include "blackfin/decode.hpp"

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
  if (group < dag_group_count) { return static_cast<Register>((group * 8U) + index); }
  if (group == system_group && index == 0) { return Register::lc0; }
  if (group == system_group && index == 3) { return Register::lc1; }
  return std::nullopt;
}

std::expected<Instruction, DecodeError> decode_register_move(std::uint16_t prefix) noexcept {
  const auto source_group = (prefix >> 6U) & data_register_mask;
  const auto destination_group = (prefix >> 9U) & data_register_mask;
  const auto source = move_register(source_group, prefix & data_register_mask);
  const auto destination = move_register(destination_group, (prefix >> 3U) & data_register_mask);
  if (!source || !destination ||
      ((source_group == 6U || destination_group == 6U) && source_group >= 2U &&
       destination_group >= 2U)) {
    return std::unexpected(DecodeError::unsupported);
  }
  return Instruction{.size_bytes = halfword_bytes,
                     .operation = RegisterMove{.destination = *destination, .source = *source}};
}

}

std::expected<Instruction, DecodeError> decode(std::span<const std::byte> bytes) noexcept {
  if (bytes.size() < halfword_bytes) { return std::unexpected(DecodeError::truncated); }
  const auto prefix = read_halfword(bytes.first<halfword_bytes>());
  constexpr auto nop = 0x0000U;
  constexpr auto rts = 0x0010U;
  constexpr auto csync = 0x0023U;
  if (prefix == nop) {
    return Instruction{.size_bytes = halfword_bytes, .operation = Control::nop};
  }
  if (prefix == rts) {
    return Instruction{.size_bytes = halfword_bytes, .operation = Control::return_subroutine};
  }
  if (prefix == csync) {
    return Instruction{.size_bytes = halfword_bytes, .operation = Control::core_sync};
  }

  constexpr auto register_move_mask = 0xf000U;
  constexpr auto register_move = 0x3000U;
  if ((prefix & register_move_mask) == register_move) { return decode_register_move(prefix); }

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

  constexpr auto long_load_mask = 0xff00U;
  constexpr auto long_load = 0xe100U;
  if ((prefix & long_load_mask) != long_load) { return std::unexpected(DecodeError::unsupported); }
  if (bytes.size() < word_bytes) { return std::unexpected(DecodeError::truncated); }
  constexpr auto register_mask = 0x001fU;
  constexpr auto mode_mask = 0x0007U;
  const auto destination = static_cast<Register>(prefix & register_mask);
  const auto mode = static_cast<ImmediateWrite>((prefix >> 5U) & mode_mask);
  switch (mode) {
    case ImmediateWrite::low_half:
    case ImmediateWrite::sign_extended:
    case ImmediateWrite::high_half:
    case ImmediateWrite::zero_extended:
      const auto immediate = read_halfword(bytes.subspan<halfword_bytes, halfword_bytes>());
      return Instruction{.size_bytes = word_bytes,
                         .operation = ImmediateLoad{
                             .destination = destination, .immediate = immediate, .write = mode}};
  }
  return std::unexpected(DecodeError::invalid_encoding);
}

}

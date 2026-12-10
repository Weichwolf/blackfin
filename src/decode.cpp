// SPDX-License-Identifier: GPL-3.0-only
#include "blackfin/decode.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

namespace blackfin {
namespace {

constexpr std::size_t halfword_bytes = 2;
constexpr std::size_t word_bytes = 4;

std::uint16_t read_halfword(std::span<const std::byte, halfword_bytes> bytes) noexcept {
  return static_cast<std::uint16_t>(std::to_integer<unsigned>(bytes[0]) |
                                    (std::to_integer<unsigned>(bytes[1]) << 8U));
}

}

std::expected<Instruction, DecodeError> decode(std::span<const std::byte> bytes) noexcept {
  if (bytes.size() < halfword_bytes) { return std::unexpected(DecodeError::truncated); }
  const auto prefix = read_halfword(bytes.first<halfword_bytes>());
  constexpr auto nop = 0x0000U;
  constexpr auto rts = 0x0010U;
  if (prefix == nop) {
    return Instruction{.size_bytes = halfword_bytes, .operation = Control::nop};
  }
  if (prefix == rts) {
    return Instruction{.size_bytes = halfword_bytes, .operation = Control::return_subroutine};
  }

  constexpr auto short_load_mask = 0xf400U;
  constexpr auto short_load = 0x6000U;
  if ((prefix & short_load_mask) == short_load) {
    constexpr auto pointer_form = 0x0800U;
    constexpr auto register_index_mask = 0x0007U;
    constexpr auto immediate_mask = 0x007fU;
    constexpr auto immediate_sign = 0x0040U;
    const auto bank = (prefix & pointer_form) != 0 ? Register::p0 : Register::r0;
    const auto destination =
        static_cast<Register>(static_cast<unsigned>(bank) + (prefix & register_index_mask));
    const auto immediate = (prefix >> 3U) & immediate_mask;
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

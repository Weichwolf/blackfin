// SPDX-License-Identifier: GPL-3.0-only
#include "decode.hpp"

#include "blackfin/core.hpp"

#include <array>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <span>

namespace {

using blackfin::Control;
using blackfin::DecodeError;
using blackfin::ImmediateLoad;
using blackfin::ImmediateWrite;
using blackfin::Instruction;
using blackfin::Register;

struct Fixture {
  Instruction expected;
  std::array<std::byte, 4> bytes;
};

constexpr auto sign = ImmediateWrite::sign_extended;
constexpr auto zero = ImmediateWrite::zero_extended;
constexpr auto low = ImmediateWrite::low_half;
constexpr auto high = ImmediateWrite::high_half;

// Encodings generated from encodings.s by GNU as 2.42 with -mcpu=bf531.
constexpr std::array cases{
    Fixture{.expected = {.size_bytes = 2, .operation = Control::nop},
            .bytes = {std::byte{0x00}, std::byte{0x00}}},
    Fixture{.expected = {.size_bytes = 2, .operation = Control::return_subroutine},
            .bytes = {std::byte{0x10}, std::byte{0x00}}},
    Fixture{.expected = {.size_bytes = 2, .operation = Control::return_interrupt},
            .bytes = {std::byte{0x11}, std::byte{0x00}}},
    Fixture{.expected = {.size_bytes = 2,
                         .operation = ImmediateLoad{.destination = Register::r4,
                                                    .immediate = 0xffff,
                                                    .write = sign}},
            .bytes = {std::byte{0xfc}, std::byte{0x63}}},
    Fixture{.expected = {.size_bytes = 2,
                         .operation = ImmediateLoad{.destination = Register::r7,
                                                    .immediate = 63,
                                                    .write = sign}},
            .bytes = {std::byte{0xff}, std::byte{0x61}}},
    Fixture{.expected = {.size_bytes = 2,
                         .operation = ImmediateLoad{.destination = Register::p5,
                                                    .immediate = 0xffc0,
                                                    .write = sign}},
            .bytes = {std::byte{0x05}, std::byte{0x6a}}},
    Fixture{
        .expected = {.size_bytes = 2,
                     .operation =
                         ImmediateLoad{.destination = Register::sp, .immediate = 0, .write = sign}},
        .bytes = {std::byte{0x06}, std::byte{0x68}}},
    Fixture{.expected = {.size_bytes = 2,
                         .operation = ImmediateLoad{.destination = Register::fp,
                                                    .immediate = 63,
                                                    .write = sign}},
            .bytes = {std::byte{0xff}, std::byte{0x69}}},
    Fixture{.expected = {.size_bytes = 4,
                         .operation = ImmediateLoad{.destination = Register::r2,
                                                    .immediate = 0x8000,
                                                    .write = sign}},
            .bytes = {std::byte{0x22}, std::byte{0xe1}, std::byte{0x00}, std::byte{0x80}}},
    Fixture{.expected = {.size_bytes = 4,
                         .operation = ImmediateLoad{.destination = Register::p3,
                                                    .immediate = 0xff80,
                                                    .write = zero}},
            .bytes = {std::byte{0x8b}, std::byte{0xe1}, std::byte{0x80}, std::byte{0xff}}},
    Fixture{.expected = {.size_bytes = 4,
                         .operation = ImmediateLoad{.destination = Register::i2,
                                                    .immediate = 0x1234,
                                                    .write = low}},
            .bytes = {std::byte{0x12}, std::byte{0xe1}, std::byte{0x34}, std::byte{0x12}}},
    Fixture{.expected = {.size_bytes = 4,
                         .operation = ImmediateLoad{.destination = Register::l1,
                                                    .immediate = 0xabcd,
                                                    .write = high}},
            .bytes = {std::byte{0x5d}, std::byte{0xe1}, std::byte{0xcd}, std::byte{0xab}}},
    Fixture{.expected = {.size_bytes = 4,
                         .operation = ImmediateLoad{.destination = Register::m3,
                                                    .immediate = 0xfe01,
                                                    .write = high}},
            .bytes = {std::byte{0x57}, std::byte{0xe1}, std::byte{0x01}, std::byte{0xfe}}},
    Fixture{.expected = {.size_bytes = 4,
                         .operation = ImmediateLoad{.destination = Register::b1,
                                                    .immediate = 0x8080,
                                                    .write = low}},
            .bytes = {std::byte{0x19}, std::byte{0xe1}, std::byte{0x80}, std::byte{0x80}}},
};

bool rejects(std::span<const std::byte> bytes, DecodeError expected) {
  const auto result = blackfin::decode(bytes);
  return !result && result.error() == expected;
}

}

int main() try {
  for (std::size_t index = 0; index < cases.size(); ++index) {
    const auto &fixture = cases[index];
    const auto bytes = std::span(fixture.bytes).first(fixture.expected.size_bytes);
    if (blackfin::decode(bytes) != fixture.expected ||
        blackfin::decode(fixture.bytes) != fixture.expected) {
      std::cerr << "Instruction fixture " << index << " did not decode as expected\n";
      return EXIT_FAILURE;
    }
    for (std::size_t size = 0; size < bytes.size(); ++size) {
      if (!rejects(bytes.first(size), DecodeError::truncated)) {
        std::cerr << "Truncated instruction fixture " << index << " was accepted\n";
        return EXIT_FAILURE;
      }
    }
  }
  constexpr std::array reserved{std::byte{0x60}, std::byte{0xe1}, std::byte{0}, std::byte{0}};
  constexpr std::array unsupported{std::byte{0x20}, std::byte{0xc1}}; // DSP32MAC (ISS2).
  constexpr std::array truncated_integer_mac{std::byte{0x00}, std::byte{0xc1}};
  constexpr std::array truncated_signed_mac{std::byte{0x00}, std::byte{0xc0}};
  // The IU MAC can write a full word, but the DSP32 standalone multiply cannot.
  constexpr std::array fullword_iu_multiply{
      std::byte{0x88}, std::byte{0xc3}, std::byte{0x0a}, std::byte{0x20}};
  constexpr std::array reserved_vector_negate{
      std::byte{0x0f}, std::byte{0xc4}, std::byte{0x49}, std::byte{0xc0}};
  constexpr std::array sti_reserved{std::byte{0x48}, std::byte{0x00}};
  constexpr std::array aliased_post_load{std::byte{0x40}, std::byte{0x90}};
  constexpr std::array signed_store{std::byte{0x40}, std::byte{0x96}};
  constexpr std::array truncated_indexed_load{std::byte{0x42}, std::byte{0xe5}};
  constexpr std::array reserved_condition_operation{std::byte{0x10}, std::byte{0x02}};
  constexpr std::array reserved_condition_invert_operand{std::byte{0x19}, std::byte{0x02}};
  if (!rejects(reserved, DecodeError::invalid_encoding) ||
      !rejects(unsupported, DecodeError::unsupported) ||
      !rejects(truncated_integer_mac, DecodeError::truncated) ||
      !rejects(truncated_signed_mac, DecodeError::truncated) ||
      !rejects(fullword_iu_multiply, DecodeError::invalid_encoding) ||
      !rejects(reserved_vector_negate, DecodeError::invalid_encoding) ||
      !rejects(sti_reserved, DecodeError::invalid_encoding) ||
      !rejects(aliased_post_load, DecodeError::invalid_encoding) ||
      !rejects(signed_store, DecodeError::invalid_encoding) ||
      !rejects(reserved_condition_operation, DecodeError::invalid_encoding) ||
      !rejects(reserved_condition_invert_operand, DecodeError::invalid_encoding) ||
      !rejects(truncated_indexed_load, DecodeError::truncated)) {
    std::cerr << "Reserved or unsupported instruction did not report its expected error\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
} catch (...) { return EXIT_FAILURE; }

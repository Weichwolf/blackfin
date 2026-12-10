// SPDX-License-Identifier: GPL-3.0-only
#include "blackfin/core.hpp"
#include "blackfin/memory.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <span>

namespace {

using blackfin::ExecutionState;
using blackfin::Register;
using blackfin::Registers;

constexpr auto entry = 0x1000U;
constexpr auto dual_entry = 0x1100U;
constexpr auto round_entry = 0x1200U;
constexpr auto parts_entry = 0x1300U;
constexpr auto saturate_entry = 0x1400U;
constexpr auto bundle_entry = 0x1500U;
constexpr auto memory_address = 0x3f0400U;
constexpr auto memory_word = 0x12345678U;
constexpr std::array memory_bytes{
    std::byte{0x78}, std::byte{0x56}, std::byte{0x34}, std::byte{0x12}};
constexpr auto max_word = 0xffffffffU;
constexpr auto max_extension = 0xffU;
constexpr auto overflow_with_sticky = 0x03000008U;

// GNU as 2.42, -mcpu=bf531, from accumulator.s, excluding the alignment NOP.
constexpr auto code = std::to_array<std::uint8_t>(
    {0x08, 0xe1, 0x00, 0x04, 0x48, 0xe1, 0x3f, 0x00, 0x06, 0x60, 0x36, 0x38, 0xff, 0x63,
     0x09, 0xc4, 0x38, 0x40, 0x08, 0xcc, 0x00, 0x00, 0x06, 0x91, 0x00, 0x00, 0x80, 0xe1,
     0xff, 0xff, 0x82, 0xe1, 0x90, 0x01, 0x81, 0x63, 0x09, 0x38, 0x8b, 0xc0, 0x02, 0x28,
     0x19, 0x31, 0x20, 0x31, 0x2e, 0x31, 0x08, 0xc4, 0x00, 0x00, 0x08, 0x60, 0x08, 0x38,
     0x8b, 0xc0, 0x02, 0x28, 0x19, 0x31, 0x20, 0x31, 0x2e, 0x31});
constexpr auto dual = std::to_array<std::uint8_t>({0x8c, 0xc0, 0x01, 0xe0, 0x81, 0xc0, 0x01, 0x10});
constexpr auto round = std::to_array<std::uint8_t>({0x85, 0xc0, 0x81, 0xe8});
constexpr auto parts = std::to_array<std::uint8_t>(
    {0x08, 0xc4, 0x3f, 0x80, 0x09, 0xc4, 0x00, 0xa0, 0x09, 0xc4, 0x00, 0x00, 0x29, 0xc4,
     0x08, 0x00, 0x09, 0xc4, 0x00, 0x40, 0x10, 0x31, 0x1a, 0x31, 0x21, 0x31, 0x2b, 0x31,
     0x0a, 0xc4, 0x3f, 0x00, 0x09, 0xc4, 0x08, 0xc0, 0x0a, 0xc4, 0x3f, 0x42});
constexpr auto saturate = std::to_array<std::uint8_t>({0x81, 0xc0, 0x01, 0xd0});
constexpr auto bundle =
    std::to_array<std::uint8_t>({0x8b, 0xc8, 0x13, 0x28, 0x00, 0x93, 0x00, 0x00});

std::uint32_t &reg(Registers &registers, Register name) noexcept {
  return registers.values[static_cast<std::size_t>(name)];
}

bool fullword_writeback(const blackfin::NativeImage &image) {
  auto data = memory_bytes;
  const std::array ram{blackfin::Ram{.first = memory_address, .bytes = data}};
  blackfin::Core core(blackfin::Memory::mapped(ram));
  static_cast<void>(core.install(image, 0));
  core.reset(entry);
  const auto first = core.run(15);
  auto state = core.registers();
  // GNU BF531 produces a 33-bit accumulator result with a saturated 32-bit copy.
  constexpr auto after_overflow = entry + 0x30;
  constexpr auto accumulator_word = 0x018ffe60U;
  if (first.execution != ExecutionState::yielded || state.pc != after_overflow ||
      reg(state, Register::r0) != max_word || reg(state, Register::r3) != accumulator_word ||
      reg(state, Register::r4) != 1 || reg(state, Register::r5) != overflow_with_sticky ||
      reg(state, Register::r6) != memory_word) {
    return false;
  }
  const auto next = core.run(10);
  state = core.registers();
  constexpr auto result = 401U;
  return next.execution == ExecutionState::transfer && state.pc == entry + code.size() &&
         reg(state, Register::r0) == result && reg(state, Register::r3) == result &&
         reg(state, Register::r4) == 0 && reg(state, Register::r5) == 0x02000000;
}

bool bundle_execution(const blackfin::NativeImage &image) {
  blackfin::Core faulting;
  static_cast<void>(faulting.install(image, 0));
  faulting.reset(entry);
  static_cast<void>(faulting.run(6));
  auto before = faulting.registers();
  const auto fault = faulting.run(1);
  constexpr auto clear_bundle = entry + 0x12;
  if (reg(before, Register::a0x) != max_extension || fault.progress.instructions != 0 ||
      fault.fault !=
          blackfin::Fault{.reason = blackfin::FaultReason::memory, .address = clear_bundle} ||
      faulting.registers() != before) {
    return false;
  }

  std::array<std::byte, 4> data{};
  const std::array ram{blackfin::Ram{.first = memory_address, .bytes = data}};
  blackfin::Core core(blackfin::Memory::mapped(ram));
  static_cast<void>(core.install(image, 0));
  core.reset(bundle_entry);
  auto initial = core.registers();
  reg(initial, Register::p0) = memory_address;
  reg(initial, Register::r0) = memory_word;
  reg(initial, Register::r2) = 2;
  reg(initial, Register::r3) = 3;
  reg(initial, Register::a0w) = 1;
  core.set_registers(initial);
  const auto done = core.run(2);
  auto state = core.registers();
  return done.execution == ExecutionState::transfer && done.progress.instructions == 1 &&
         reg(state, Register::r0) == 7 && reg(state, Register::a0w) == 7 && data == memory_bytes;
}

bool dual_and_limits(const blackfin::NativeImage &image) {
  blackfin::Core core;
  static_cast<void>(core.install(image, 0));
  core.reset(dual_entry);
  auto initial = core.registers();
  constexpr auto lhs = 0x00030002U;
  constexpr auto rhs = 0x00050004U;
  reg(initial, Register::r0) = lhs;
  reg(initial, Register::r1) = rhs;
  core.set_registers(initial);
  const auto dual_result = core.run(3);
  auto state = core.registers();
  constexpr auto accumulator_1_result = 135U;
  constexpr auto accumulator_0_overflow_with_sticky = 0x30000U;
  if (dual_result.execution != ExecutionState::transfer || reg(state, Register::r0) != 8 ||
      reg(state, Register::r1) != 15 || reg(state, Register::a0w) != 0 ||
      reg(state, Register::a1w) != accumulator_1_result ||
      reg(state, Register::astat) != accumulator_0_overflow_with_sticky) {
    return false;
  }
  initial.pc = saturate_entry;
  reg(initial, Register::a0w) = 1;
  reg(initial, Register::a1w) = max_word - 1;
  reg(initial, Register::a1x) = max_extension;
  reg(initial, Register::astat) = overflow_with_sticky;
  core.set_registers(initial);
  const auto saturate_result = core.run(2);
  state = core.registers();
  constexpr auto both_accumulators_and_dreg_overflow = 0x030f0008U;
  return saturate_result.execution == ExecutionState::transfer && reg(state, Register::a0w) == 0 &&
         reg(state, Register::a0x) == 0 && reg(state, Register::a1w) == max_word &&
         reg(state, Register::a1x) == max_extension &&
         reg(state, Register::astat) == both_accumulators_and_dreg_overflow;
}

bool parts_and_rounding(const blackfin::NativeImage &image) {
  blackfin::Core core;
  static_cast<void>(core.install(image, 0));
  core.reset(parts_entry);
  auto initial = core.registers();
  constexpr auto negative_input = 0x9abc1280U;
  reg(initial, Register::r0) = negative_input;
  reg(initial, Register::r1) = memory_word;
  reg(initial, Register::astat) = overflow_with_sticky;
  core.set_registers(initial);
  const auto parts_result = core.run(15);
  auto state = core.registers();
  constexpr auto extended_byte = 0xffffff80U;
  constexpr auto combined_halves = 0x12341280U;
  constexpr auto negative_extension_in_low_half = 0x9abcff80U;
  constexpr auto positive_extension_in_low_half = 0x12340078U;
  if (parts_result.execution != ExecutionState::transfer ||
      reg(state, Register::r0) != negative_extension_in_low_half ||
      reg(state, Register::r1) != positive_extension_in_low_half ||
      reg(state, Register::astat) != overflow_with_sticky ||
      reg(state, Register::r2) != extended_byte || reg(state, Register::r3) != max_word ||
      reg(state, Register::r4) != combined_halves || reg(state, Register::r5) != negative_input) {
    return false;
  }

  core.reset(round_entry);
  initial = core.registers();
  constexpr auto even_tie = 0x8000U;
  constexpr auto odd_tie = 0x18000U;
  reg(initial, Register::a0w) = even_tie;
  reg(initial, Register::a1w) = odd_tie;
  constexpr auto biased_rounding = 0x100U;
  for (const auto mode : {0U, biased_rounding}) {
    reg(initial, Register::astat) = mode;
    core.set_registers(initial);
    const auto result = core.run(2);
    state = core.registers();
    if (result.execution != ExecutionState::transfer || reg(state, Register::a0w) != even_tie ||
        reg(state, Register::a1w) != odd_tie || reg(state, Register::astat) != mode ||
        reg(state, Register::r2) != 0x20000 + (mode != 0 ? 1U : 0U)) {
      return false;
    }
  }
  return true;
}

}

int main() {
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(code))},
      blackfin::CodeSpan{.address = dual_entry, .bytes = std::as_bytes(std::span(dual))},
      blackfin::CodeSpan{.address = round_entry, .bytes = std::as_bytes(std::span(round))},
      blackfin::CodeSpan{.address = parts_entry, .bytes = std::as_bytes(std::span(parts))},
      blackfin::CodeSpan{.address = saturate_entry, .bytes = std::as_bytes(std::span(saturate))},
      blackfin::CodeSpan{.address = bundle_entry, .bytes = std::as_bytes(std::span(bundle))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "accumulator", .variants = variants});
  if (!image || !fullword_writeback(*image) || !bundle_execution(*image) ||
      !dual_and_limits(*image) || !parts_and_rounding(*image)) {
    std::cerr << "Blackfin accumulator test failed\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}

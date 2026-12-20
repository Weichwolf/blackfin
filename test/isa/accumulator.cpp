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
constexpr auto mixed_entry = 0x1600U;
constexpr auto add_only_entry = 0x1700U;
constexpr auto signbits_entry = 0x1800U;
constexpr auto integer_mac_entry = 0x1900U;
constexpr auto unsigned_integer_mac_entry = 0x1a00U;
constexpr auto unsigned_truncated_entry = 0x1b00U;
constexpr auto moves_entry = 0x1c00U;
constexpr auto memory_address = 0x3f0400U;
constexpr auto memory_word = 0x12345678U;
constexpr std::array memory_bytes{
    std::byte{0x78}, std::byte{0x56}, std::byte{0x34}, std::byte{0x12}};
constexpr auto max_word = 0xffffffffU;
constexpr auto max_extension = 0xffU;
constexpr auto overflow_with_sticky = 0x03000008U;
constexpr auto unsigned_truncated =
    std::to_array<std::uint8_t>({0xc4, 0xca, 0x01, 0xe0, 0x58, 0xb9, 0x00, 0x00, 0xd4, 0xc2,
                                 0x9c, 0x00, 0xc3, 0xc0, 0x5c, 0x29, 0xd5, 0xc0, 0x5c, 0xd9});

// GNU as 2.42, -mcpu=bf531, from accumulator.s, excluding the alignment NOP.
constexpr auto moves = std::to_array<std::uint8_t>({
    0x00,
    0x38,
    0x08,
    0x31, // A0.X = R0, R1 = A0.X
    0x19,
    0x38,
    0x13,
    0x31, // A1.W = R1, R2 = A1.W
    0x33,
    0x38,
    0x26,
    0x31, // ASTAT = R3, R4 = ASTAT
    0x3d,
    0x38,
    0x10,
    0x00, // RETS = R5, RTS
});
constexpr auto code = std::to_array<std::uint8_t>(
    {0x08, 0xe1, 0x00, 0x04, 0x48, 0xe1, 0x3f, 0x00, 0x06, 0x60, 0x36, 0x38, 0xff, 0x63,
     0x09, 0xc4, 0x38, 0x40, 0x08, 0xcc, 0x00, 0x00, 0x06, 0x91, 0x00, 0x00, 0x80, 0xe1,
     0xff, 0xff, 0x82, 0xe1, 0x90, 0x01, 0x81, 0x63, 0x09, 0x38, 0x8b, 0xc0, 0x02, 0x28,
     0x19, 0x31, 0x20, 0x31, 0x2e, 0x31, 0x08, 0xc4, 0x00, 0x00, 0x08, 0x60, 0x08, 0x38,
     0x8b, 0xc0, 0x02, 0x28, 0x19, 0x31, 0x20, 0x31, 0x2e, 0x31});
constexpr auto dual = std::to_array<std::uint8_t>({0x8c, 0xc0, 0x01, 0xe0, 0x81, 0xc0, 0x01, 0x10});
constexpr auto round_code = std::to_array<std::uint8_t>({0x85, 0xc0, 0x81, 0xe8});
constexpr auto parts = std::to_array<std::uint8_t>(
    {0x08, 0xc4, 0x3f, 0x80, 0x09, 0xc4, 0x00, 0xa0, 0x09, 0xc4, 0x00, 0x00, 0x29, 0xc4,
     0x08, 0x00, 0x09, 0xc4, 0x00, 0x40, 0x10, 0x31, 0x1a, 0x31, 0x21, 0x31, 0x2b, 0x31,
     0x0a, 0xc4, 0x3f, 0x00, 0x09, 0xc4, 0x08, 0xc0, 0x0a, 0xc4, 0x3f, 0x42});
constexpr auto saturate = std::to_array<std::uint8_t>({0x81, 0xc0, 0x01, 0xd0});
constexpr auto bundle =
    std::to_array<std::uint8_t>({0x8b, 0xc8, 0x13, 0x28, 0x00, 0x93, 0x00, 0x00});

constexpr auto mixed = std::to_array<std::uint8_t>(
    {0x10, 0xc0, 0x00, 0x86, 0x11, 0xc0, 0x00, 0x98, 0x83, 0xc6, 0x88, 0x11,
     0x0b, 0xc4, 0x3f, 0x02, 0x83, 0xc6, 0x80, 0x51, 0x83, 0xc6, 0xf0, 0x00,
     0x0b, 0xc4, 0x3f, 0x04, 0x0b, 0xc0, 0x0a, 0x20, 0x03, 0xc0, 0x80, 0x38});

constexpr auto add_only = std::to_array<std::uint8_t>({0x0b, 0xc4, 0x3f, 0x80});

constexpr auto signbits = std::to_array<std::uint8_t>(
    {0x05, 0xc6, 0x00, 0x04, 0x05, 0xc6, 0x01, 0x46, 0x05, 0xc6, 0x01, 0x88, 0x06, 0xc6,
     0x00, 0x0a, 0x06, 0xc6, 0x00, 0x4c, 0x05, 0xce, 0x01, 0x00, 0x01, 0x91, 0x00, 0x00});

constexpr auto integer_mac = std::to_array<std::uint8_t>(
    {0x0b, 0xc1, 0x11, 0x28, 0x10, 0xc1, 0x0a, 0xc0, 0x05, 0xc1, 0xca, 0xd8});
constexpr auto unsigned_integer_mac = std::to_array<std::uint8_t>({0x8b,
                                                                   0xc1,
                                                                   0x12,
                                                                   0x2e,
                                                                   0x8b,
                                                                   0xc1,
                                                                   0x0a,
                                                                   0x36,
                                                                   0x9d,
                                                                   0xc1,
                                                                   0x0a,
                                                                   0xd8,
                                                                   0x83,
                                                                   0xc1,
                                                                   0x0a,
                                                                   0x20});

std::uint32_t &reg(Registers &registers, Register name) noexcept {
  return registers.values[static_cast<std::size_t>(name)];
}

bool register_moves(const blackfin::NativeImage &image) {
  constexpr auto target = 0x2000U;
  constexpr auto negative = 0xffffff80U;
  constexpr auto writable_status = 0x030f316fU;
  constexpr auto count = 8U;
  constexpr auto cycles = 12U;
  constexpr auto instruction_bytes = 2U;
  constexpr auto return_pc = moves_entry + moves.size() - instruction_bytes;
  constexpr auto ccen = 2U;
  constexpr auto input = 0x12345680U;
  blackfin::Core core;
  core.install(image, 0);
  auto initial = Registers{.pc = moves_entry};
  reg(initial, Register::r0) = input;
  reg(initial, Register::syscfg) |= ccen;
  reg(initial, Register::r3) = max_word;
  reg(initial, Register::r5) = target;
  auto expected = initial;
  reg(expected, Register::a0x) = input & max_extension;
  reg(expected, Register::cycles) = cycles;
  reg(expected, Register::r1) = negative;
  reg(expected, Register::a1w) = negative;
  reg(expected, Register::r2) = negative;
  reg(expected, Register::astat) = writable_status;
  reg(expected, Register::r4) = writable_status;
  reg(expected, Register::rets) = target;
  expected.pc = target;
  // Compare the whole run with every possible scalar prefix.
  for (unsigned split = 0; split < count; ++split) {
    core.reset(moves_entry);
    core.set_registers(initial);
    if (core.run_until(split, count).progress !=
            blackfin::Progress{.instructions = split, .cycles = split} ||
        core.registers().pc != moves_entry + instruction_bytes * split) {
      return false;
    }
    const auto result = core.run(count - split);
    if (result.execution != ExecutionState::yielded || core.registers() != expected ||
        core.progress() != blackfin::Progress{.instructions = count, .cycles = cycles}) {
      return false;
    }
  }

  core.reset(moves_entry);
  reg(initial, Register::lt0) = moves_entry;
  reg(initial, Register::lb0) = moves_entry + 2U;
  reg(initial, Register::lc0) = 2;
  core.set_registers(initial);
  reg(expected, Register::lt0) = moves_entry;
  reg(expected, Register::lb0) = moves_entry + 2U;
  reg(expected, Register::cycles) = cycles + 2U;
  if (core.run(count + 2U).progress.cycles != cycles + 2U || core.registers() != expected) {
    return false;
  }

  // An odd RETS faults at RTS after all seven moves have retired.
  core.reset(moves_entry);
  reg(initial, Register::lc0) = 0;
  reg(initial, Register::r5) = target + 1U;
  core.set_registers(initial);
  reg(expected, Register::r5) = target + 1U;
  reg(expected, Register::rets) = target + 1U;
  reg(expected, Register::cycles) = count - 1U;
  expected.pc = return_pc;
  const auto fault = core.run(count);
  return fault.fault == blackfin::Fault{.reason = blackfin::FaultReason::misaligned_target,
                                        .address = return_pc} &&
         fault.progress == blackfin::Progress{.instructions = count - 1U, .cycles = count - 1U} &&
         core.registers() == expected;
}

bool fullword_writeback(const blackfin::NativeImage &image) {
  auto data = memory_bytes;
  const std::array ram{blackfin::Ram{.first = memory_address, .bytes = data}};
  blackfin::Core core(blackfin::Memory::mapped(ram));
  core.install(image, 0);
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
  faulting.install(image, 0);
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
  core.install(image, 0);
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
  core.install(image, 0);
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
  core.install(image, 0);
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

bool mixed_arithmetic(const blackfin::NativeImage &image) {
  blackfin::Core core;
  core.install(image, 0);
  constexpr auto initial_flags = 0x030f302fU;
  auto expected = Registers{.pc = mixed_entry};
  constexpr auto source = 0x80008000U;
  constexpr auto positive_product = 0x80000000U;
  constexpr auto mixed_negative = 0xc0000000U;
  reg(expected, Register::r0) = source;
  reg(expected, Register::astat) = initial_flags;
  core.set_registers(expected);

  const auto verify = [&] {
    constexpr auto instruction_bytes = 4U;
    const auto result = core.run(1);
    expected.pc += instruction_bytes;
    return result.execution == ExecutionState::yielded && core.registers() == expected;
  };
  constexpr auto after_products_flags = 0x030a302fU;
  constexpr auto after_shift_flags = 0x030a302eU;
  constexpr auto after_sum_flags = 0x020a3024U;
  constexpr auto shifted_negative = 0xffff0000U;
  reg(expected, Register::a0w) = positive_product;
  reg(expected, Register::a1w) = mixed_negative;
  reg(expected, Register::a1x) = max_extension;
  reg(expected, Register::astat) = after_products_flags;
  if (!verify()) { return false; }

  reg(expected, Register::a1w) = positive_product;
  if (!verify()) { return false; }

  reg(expected, Register::a1w) = shifted_negative;
  reg(expected, Register::astat) = after_shift_flags;
  if (!verify()) { return false; }

  constexpr auto sum = 0x7fff0000U;
  reg(expected, Register::a0w) = sum;
  reg(expected, Register::r1) = sum;
  reg(expected, Register::astat) = after_sum_flags;
  return verify();
}

bool grouped_mixed_arithmetic(const blackfin::NativeImage &image) {
  constexpr auto instruction_bytes = 4U;
  constexpr auto instructions = mixed.size() / instruction_bytes;
  constexpr auto sign_edge = 0x80008000U;
  constexpr auto unsigned_edge = 0xffffffffU;
  constexpr auto positive_extension = 0x7fU;
  constexpr auto negative_extension = 0x80U;
  constexpr auto accumulator_sticky = 0x000a0000U;
  blackfin::Core grouped;
  blackfin::Core stepped;
  grouped.install(image, 0);
  stepped.install(image, 0);
  for (const auto source : {0U, 0x7fff7fffU, sign_edge, unsigned_edge}) {
    for (std::size_t entry = 0; entry < instructions; ++entry) {
      for (std::size_t count = 1; count <= instructions - entry; ++count) {
        auto registers =
            Registers{.pc = mixed_entry + static_cast<std::uint32_t>(entry * instruction_bytes)};
        reg(registers, Register::r0) = source;
        // Interior entries can have arbitrary accumulators and sticky flags.
        reg(registers, Register::a0w) = max_word;
        reg(registers, Register::a0x) = positive_extension;
        reg(registers, Register::a1x) = negative_extension;
        reg(registers, Register::astat) = overflow_with_sticky | accumulator_sticky;
        stepped.reset(registers.pc);
        grouped.reset(registers.pc);
        stepped.set_registers(registers);
        grouped.set_registers(registers);
        for (std::size_t i = 0; i < count; ++i) { static_cast<void>(stepped.run(1)); }
        static_cast<void>(grouped.run(count));
        if (grouped.state() != stepped.state()) { return false; }
      }
    }
  }
  return true;
}

bool signed_accumulator_limits(const blackfin::NativeImage &image) {
  blackfin::Core core;
  core.install(image, 0);
  constexpr auto initial_flags = 0x030f302fU;
  constexpr auto add_entry = mixed_entry + 0x18;
  constexpr auto multiply_entry = mixed_entry + 0x1c;
  constexpr auto shift_entry = mixed_entry + 0x10;
  constexpr auto signed_word_max = 0x7fffffffU;
  constexpr auto signed_half_min = 0x8000U;
  constexpr auto signed_extension_max = 0x7fU;
  constexpr auto saturated_sum_flags = 0x030f2028U;
  constexpr auto saturated_product_flags = 0x030e302fU;
  constexpr auto rounded_zero_flags = 0x020f3025U;
  constexpr auto shifted_word = 0xc0000000U;
  constexpr auto shifted_flags = 0x030a302cU;
  auto state = Registers{.pc = add_entry};
  reg(state, Register::a0w) = max_word;
  reg(state, Register::a0x) = signed_extension_max;
  reg(state, Register::a1w) = 1;
  reg(state, Register::astat) = initial_flags;
  core.set_registers(state);
  static_cast<void>(core.run(1));
  state = core.registers();
  if (state.pc != multiply_entry || reg(state, Register::r2) != signed_word_max ||
      reg(state, Register::a0w) != max_word || reg(state, Register::a0x) != signed_extension_max ||
      reg(state, Register::a1w) != 1 || reg(state, Register::astat) != saturated_sum_flags) {
    return false;
  }

  reg(state, Register::r1) = signed_half_min;
  reg(state, Register::r2) = signed_half_min;
  reg(state, Register::astat) = initial_flags;
  core.set_registers(state);
  static_cast<void>(core.run(1));
  state = core.registers();
  if (reg(state, Register::r0) != signed_word_max || reg(state, Register::a0w) != 0x80000000 ||
      reg(state, Register::a0x) != 0 || reg(state, Register::astat) != saturated_product_flags) {
    return false;
  }

  constexpr auto negative_tie = 0xffff8000U;
  constexpr auto untouched_high_half = 0x12340000U;
  reg(state, Register::a0w) = negative_tie;
  reg(state, Register::a0x) = max_extension;
  reg(state, Register::r2) = untouched_high_half;
  reg(state, Register::astat) = initial_flags;
  core.set_registers(state);
  const auto rounded = core.run(2);
  state = core.registers();
  if (rounded.execution != ExecutionState::transfer ||
      reg(state, Register::r2) != untouched_high_half ||
      reg(state, Register::a0w) != negative_tie || reg(state, Register::a0x) != max_extension ||
      reg(state, Register::astat) != rounded_zero_flags) {
    return false;
  }

  state.pc = shift_entry;
  reg(state, Register::a0w) = 3;
  reg(state, Register::a1w) = 3;
  reg(state, Register::a0x) = 0x80;
  reg(state, Register::a1x) = 0x80;
  reg(state, Register::astat) = initial_flags;
  core.set_registers(state);
  const auto shifted = core.run(2);
  state = core.registers();
  return shifted.execution == ExecutionState::yielded && state.pc == add_entry &&
         reg(state, Register::a0w) == shifted_word && reg(state, Register::a0x) == 0 &&
         reg(state, Register::a1w) == 0x00800000 && reg(state, Register::a1x) == 0 &&
         reg(state, Register::astat) == shifted_flags;
}

bool add_without_extraction(const blackfin::NativeImage &image) {
  blackfin::Core core;
  core.install(image, 0);
  auto state = Registers{.pc = add_only_entry};
  constexpr auto signed_word_max = 0x7fffffffU;
  constexpr auto initial_flags = 0x030f302fU;
  constexpr auto expected_flags = 0x030e2028U;
  reg(state, Register::a0w) = signed_word_max;
  reg(state, Register::a1w) = 1;
  reg(state, Register::astat) = initial_flags;
  core.set_registers(state);
  const auto result = core.run(2);
  state.pc += add_only.size();
  reg(state, Register::a0w) = signed_word_max + 1;
  reg(state, Register::astat) = expected_flags;
  return result.execution == ExecutionState::transfer && core.registers() == state;
}

bool redundant_sign_bits(const blackfin::NativeImage &image) {
  auto data = memory_bytes;
  const std::array ram{blackfin::Ram{.first = memory_address, .bytes = data}};
  blackfin::Core core(blackfin::Memory::mapped(ram));
  core.install(image, 0);
  auto state = Registers{.pc = signbits_entry};
  constexpr auto halves = 0xffff0001U;
  constexpr auto initial_flags = 0x030f302fU;
  constexpr auto minimum_extension = 0x80U;
  reg(state, Register::r0) = max_word;
  reg(state, Register::r1) = halves;
  reg(state, Register::r2) = memory_word;
  reg(state, Register::r3) = memory_word;
  reg(state, Register::r4) = memory_word;
  reg(state, Register::r5) = memory_word;
  reg(state, Register::r6) = memory_word;
  reg(state, Register::p0) = memory_address;
  reg(state, Register::a0x) = minimum_extension;
  reg(state, Register::astat) = initial_flags;
  core.set_registers(state);
  const auto result = core.run(7);
  state.pc += signbits.size();
  // The packet counts the old R1 (16 leading ones) before replacing it from memory.
  constexpr auto packet_word_count = 0xffff000fU;
  constexpr auto maximum_word_count = 0x1234001fU;
  constexpr auto low_half_count = 0x1234000eU;
  constexpr auto high_half_count = 0x1234000fU;
  constexpr auto negative_accumulator_count = 0x1234fff8U;
  reg(state, Register::r0) = packet_word_count;
  reg(state, Register::r1) = memory_word;
  reg(state, Register::r2) = maximum_word_count;
  reg(state, Register::r3) = low_half_count;
  reg(state, Register::r4) = high_half_count;
  reg(state, Register::r5) = negative_accumulator_count;
  reg(state, Register::r6) = maximum_word_count;
  return result.execution == ExecutionState::transfer && core.registers() == state;
}

bool signed_integer_mac(const blackfin::NativeImage &image) {
  blackfin::Core core;
  core.install(image, 0);
  auto state = Registers{.pc = integer_mac_entry};
  constexpr auto lhs = 0xfffefffdU;
  constexpr auto rhs = 0xffff0002U;
  constexpr auto destination = 0xaabbccddU;
  constexpr auto initial_status = 0x0100302fU;
  reg(state, Register::r1) = lhs;
  reg(state, Register::r2) = rhs;
  reg(state, Register::r3) = destination;
  reg(state, Register::a0w) = 8;
  reg(state, Register::astat) = initial_status;
  core.set_registers(state);
  static_cast<void>(core.run(1));
  auto first = core.registers();
  if (reg(first, Register::r0) != 2 || reg(first, Register::a0w) != 2) { return false; }

  const auto result = core.run(3);
  constexpr auto signed_low_product = 0xfffffffaU;
  constexpr auto mixed_then_signed_high_sum = 0xfffe0004U;
  constexpr auto saturated_destination = 0x8000ccddU;
  constexpr auto saturated_status = 0x0300302fU;
  state.pc += integer_mac.size();
  reg(state, Register::r0) = 2;
  reg(state, Register::a0w) = signed_low_product;
  reg(state, Register::a0x) = max_extension;
  reg(state, Register::a1w) = mixed_then_signed_high_sum;
  reg(state, Register::a1x) = max_extension;
  reg(state, Register::r3) = saturated_destination;
  reg(state, Register::astat) = saturated_status;
  return result.execution == ExecutionState::transfer && core.registers() == state;
}

struct UnsignedMacTest {
  std::uint32_t offset;
  std::uint32_t right;
  std::uint32_t result;
  std::uint32_t flags;
  std::uint32_t accumulator_word;
  std::uint32_t accumulator_extension{};
  std::uint32_t initial_word{};
  std::uint32_t initial_extension{};
  std::uint32_t left{};
  bool high_lane{};
};

bool check_unsigned_integer_mac(const blackfin::NativeImage &image) {
  // Expected data and ASTAT from the BF531 simulator.
  constexpr std::array tests{
      UnsignedMacTest{.offset = 0,
                      .right = 0xffff0000,
                      .result = 0xfffe0001,
                      .flags = 0x02003027,
                      .accumulator_word = 0xfffe0001},
      // Satisfy the 40-bit addition and saturate only the 32-bit copy.
      UnsignedMacTest{.offset = 0,
                      .right = 0xffff0000,
                      .result = 0xffffffff,
                      .flags = 0x0300302f,
                      .accumulator_word = 1,
                      .accumulator_extension = 1,
                      .initial_word = 0x00020000},
      // Bit 39 belongs to the magnitude in unsigned arithmetic.
      UnsignedMacTest{.offset = 0,
                      .right = 0x00010000,
                      .result = 0xffffffff,
                      .flags = 0x0300302f,
                      .accumulator_word = 0x01234568,
                      .accumulator_extension = 0x80,
                      .initial_word = 0x01234567,
                      .initial_extension = 0x80},
      UnsignedMacTest{.offset = 0,
                      .right = 0xffff0000,
                      .result = 0xffffffff,
                      .flags = 0x0303302f,
                      .accumulator_word = 0xffffffff,
                      .accumulator_extension = 0xff,
                      .initial_word = 0xffff0000,
                      .initial_extension = 0xff},
      UnsignedMacTest{.offset = 4,
                      .right = 0xffff0000,
                      .result = 0,
                      .flags = 0x0303302f,
                      .accumulator_word = 0,
                      .initial_word = 0x25,
                      .left = 0xffff0000},
      UnsignedMacTest{.offset = 8,
                      .right = 0xffff0000,
                      .result = 0xfffe0002,
                      .flags = 0x02003027,
                      .accumulator_word = 0xfffe0002,
                      .accumulator_extension = 0xff,
                      .left = 0xfffe0000,
                      .high_lane = true},
      UnsignedMacTest{.offset = 12,
                      .right = 2,
                      .result = 0x1234ffff,
                      .flags = 0x0300302f,
                      .accumulator_word = 0x0001fffe,
                      .left = 0xffff},
  };
  constexpr auto initial_status = 0x02003027U;
  constexpr auto instruction_bytes = 4U;
  blackfin::Core core;
  core.install(image, 0);
  for (const auto &test : tests) {
    const auto word = test.high_lane ? Register::a1w : Register::a0w;
    const auto extension = test.high_lane ? Register::a1x : Register::a0x;
    const auto destination = test.high_lane ? Register::r1 : Register::r0;
    auto state = Registers{.pc = unsigned_integer_mac_entry + test.offset};
    reg(state, Register::r0) = memory_word;
    reg(state, Register::r1) = test.left;
    reg(state, Register::r2) = test.right;
    reg(state, Register::astat) = initial_status;
    reg(state, word) = test.initial_word;
    reg(state, extension) = test.initial_extension;
    core.set_registers(state);

    const auto result = core.run(1);
    state.pc += instruction_bytes;
    reg(state, destination) = test.result;
    reg(state, word) = test.accumulator_word;
    reg(state, extension) = test.accumulator_extension;
    reg(state, Register::astat) = test.flags;
    if (result.progress.instructions != 1 || core.registers() != state) {
      std::cerr << "Unsigned integer MAC test failed at fixture offset " << test.offset << '\n';
      return false;
    }
  }
  return true;
}

bool check_unsigned_truncation(const blackfin::NativeImage &image) {
  // GNU BF531 trace contains both the original bundle and the two MAC extractions.
  constexpr auto frame_offset = 0x2cU;
  constexpr auto lhs = 0x8001ffffU;
  constexpr auto rhs = 0x7fff8000U;
  constexpr auto preserved_half = 0x2468U;
  constexpr auto mixed_lhs = 0x8000ffffU;
  constexpr auto mixed_rhs = 0xffff8000U;
  constexpr auto initial_a0 = 0x00010001U;
  constexpr auto initial_a1 = 0xffff0000U;
  constexpr auto initial_status = 0x012fU;
  constexpr auto product = 0x3fff7fffU;
  constexpr auto mixed_product = 0xffff2468U;
  constexpr auto mac_result = 0x80008000U;
  constexpr auto a0_result = 0x80008001U;
  constexpr auto a1_result = 0x7fff8000U;
  auto ram = memory_bytes;
  blackfin::Core core(blackfin::Memory::window({.first = memory_address, .bytes = ram}));
  Registers registers{.pc = unsigned_truncated_entry};
  reg(registers, Register::fp) = memory_address + frame_offset;
  reg(registers, Register::r0) = lhs;
  reg(registers, Register::r1) = rhs;
  reg(registers, Register::r2) = preserved_half;
  reg(registers, Register::r3) = mixed_lhs;
  reg(registers, Register::r4) = mixed_rhs;
  reg(registers, Register::a0w) = initial_a0;
  reg(registers, Register::a1w) = initial_a1;
  reg(registers, Register::a1x) = max_extension;
  reg(registers, Register::astat) = initial_status;
  core.set_registers(registers);
  core.install(image, 0);
  const auto result = core.run(4);
  registers.pc += unsigned_truncated.size();
  reg(registers, Register::p0) = memory_word;
  reg(registers, Register::r0) = product;
  reg(registers, Register::r2) = mixed_product;
  reg(registers, Register::r5) = mac_result;
  reg(registers, Register::a0w) = a0_result;
  reg(registers, Register::a1w) = a1_result;
  reg(registers, Register::astat) = initial_status | overflow_with_sticky;
  return result.progress.instructions == 4 && core.registers() == registers;
}
}

int main() {
  const std::array spans{
      blackfin::CodeSpan{.address = moves_entry, .bytes = std::as_bytes(std::span(moves))},
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(code))},
      blackfin::CodeSpan{.address = dual_entry, .bytes = std::as_bytes(std::span(dual))},
      blackfin::CodeSpan{.address = round_entry, .bytes = std::as_bytes(std::span(round_code))},
      blackfin::CodeSpan{.address = parts_entry, .bytes = std::as_bytes(std::span(parts))},
      blackfin::CodeSpan{.address = saturate_entry, .bytes = std::as_bytes(std::span(saturate))},
      blackfin::CodeSpan{.address = bundle_entry, .bytes = std::as_bytes(std::span(bundle))},
      blackfin::CodeSpan{.address = mixed_entry, .bytes = std::as_bytes(std::span(mixed))},
      blackfin::CodeSpan{.address = add_only_entry, .bytes = std::as_bytes(std::span(add_only))},
      blackfin::CodeSpan{.address = signbits_entry, .bytes = std::as_bytes(std::span(signbits))},
      blackfin::CodeSpan{.address = integer_mac_entry,
                         .bytes = std::as_bytes(std::span(integer_mac))},
      blackfin::CodeSpan{.address = unsigned_integer_mac_entry,
                         .bytes = std::as_bytes(std::span(unsigned_integer_mac))},
      blackfin::CodeSpan{.address = unsigned_truncated_entry,
                         .bytes = std::as_bytes(std::span(unsigned_truncated))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "accumulator", .variants = variants});
  if (!image || !register_moves(*image) || !fullword_writeback(*image) ||
      !bundle_execution(*image) || !dual_and_limits(*image) || !parts_and_rounding(*image) ||
      !mixed_arithmetic(*image) || !grouped_mixed_arithmetic(*image) ||
      !signed_accumulator_limits(*image) || !add_without_extraction(*image) ||
      !redundant_sign_bits(*image) || !signed_integer_mac(*image) ||
      !check_unsigned_integer_mac(*image) || !check_unsigned_truncation(*image)) {
    std::cerr << "Blackfin accumulator test failed\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}

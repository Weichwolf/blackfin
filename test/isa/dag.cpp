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
constexpr auto advance_entry = 0x1100U;
constexpr auto reverse_entry = 0x1200U;
constexpr auto signed_steps_entry = 0x1300U;
constexpr auto output_address = 0x300000U;
constexpr auto ring_address = 0x301000U;
constexpr auto ring_size = 8U;
constexpr auto first_word = 0x11223344U;
constexpr auto second_word = 0x89abcdefU;
constexpr auto linear_word = 0x55667788U;
constexpr auto initial_r3 = 0x13579bdfU;
constexpr auto initial_r4 = 0x2468ace0U;
constexpr auto initial_astat = 0x0103302fU;

// GNU as 2.42, -mcpu=bf531, from dag.s.
constexpr auto code =
    std::to_array<std::uint8_t>({0x0a, 0x9c, 0x03, 0xc8, 0x00, 0x18, 0x02, 0x92, 0x0a, 0x9c,
                                 0xcb, 0x9c, 0xcb, 0x9e, 0xac, 0x9c, 0xf5, 0x9d, 0xf5, 0x9f});

constexpr auto advance = std::to_array<std::uint8_t>({0x61, 0x9e, 0x65, 0x9e});

constexpr auto reverse = std::to_array<std::uint8_t>(
    {0x44, 0x45, 0xe9, 0x9e, 0x44, 0x45, 0xe9, 0x9e, 0x44, 0x45, 0xe9, 0x9e, 0x44, 0x45,
     0xe9, 0x9e, 0x44, 0x45, 0xe9, 0x9e, 0x44, 0x45, 0xe9, 0x9e, 0x44, 0x45, 0xe9, 0x9e,
     0x44, 0x45, 0xe9, 0x9e, 0x4d, 0x34, 0x03, 0xc8, 0x00, 0x18, 0xe9, 0x9e, 0x0a, 0x9d});

constexpr auto signed_steps = std::to_array<std::uint8_t>(
    {0x71, 0x9e, 0x61, 0x9f, 0x65, 0x9f, 0x6d, 0x9f, 0x69, 0x9f, 0x75, 0x9e,
     0x72, 0x9e, 0x6a, 0x9f, 0x03, 0xc8, 0x00, 0x18, 0x65, 0x9f, 0x0a, 0x9d});

std::uint32_t &reg(Registers &registers, Register name) noexcept {
  return registers.values[static_cast<std::size_t>(name)];
}

Registers initial_registers() noexcept {
  Registers registers{.pc = entry};
  reg(registers, Register::p0) = output_address;
  reg(registers, Register::b1) = ring_address;
  reg(registers, Register::l1) = ring_size;
  reg(registers, Register::i1) = ring_address + 4;
  reg(registers, Register::i2) = ring_address + ring_size;
  reg(registers, Register::m3) = 0U - 4U;
  reg(registers, Register::r3) = initial_r3;
  reg(registers, Register::r4) = initial_r4;
  reg(registers, Register::astat) = initial_astat;
  return registers;
}

bool run_transfers(const blackfin::NativeImage &image) {
  constexpr auto initial_ring = std::to_array<std::uint8_t>(
      {0x44, 0x33, 0x22, 0x11, 0xef, 0xcd, 0xab, 0x89, 0x88, 0x77, 0x66, 0x55});
  auto ring = initial_ring;
  std::array<std::uint8_t, 4> output{};
  const std::array regions{
      blackfin::Ram{.first = output_address, .bytes = std::as_writable_bytes(std::span(output))},
      blackfin::Ram{.first = ring_address, .bytes = std::as_writable_bytes(std::span(ring))}};
  blackfin::Core core(blackfin::Memory::mapped(regions));
  core.install(image, 0);
  auto expected = initial_registers();
  core.set_registers(expected);

  const auto load = core.run(1);
  expected.pc += 2;
  reg(expected, Register::i1) = ring_address;
  reg(expected, Register::r2) = second_word;
  if (load.execution != ExecutionState::yielded || core.registers() != expected) { return false; }

  const auto bundle = core.run(1);
  expected.pc += 8;
  reg(expected, Register::p0) = output_address + 4;
  reg(expected, Register::i1) = ring_address + 4;
  reg(expected, Register::r2) = first_word;
  constexpr auto stored = std::to_array<std::uint8_t>({0xef, 0xcd, 0xab, 0x89});
  if (bundle.execution != ExecutionState::yielded || core.registers() != expected ||
      output != stored) {
    return false;
  }

  const auto remaining = core.run(10);
  expected.pc = entry + code.size();
  reg(expected, Register::i1) = ring_address + 6;
  reg(expected, Register::i2) = ring_address;
  constexpr auto merged_high = 0xcdef9bdfU;
  constexpr auto merged_low = 0x24683344U;
  reg(expected, Register::r3) = merged_high;
  reg(expected, Register::r4) = merged_low;
  reg(expected, Register::r5) = linear_word;
  constexpr auto final_ring = std::to_array<std::uint8_t>(
      {0x44, 0x33, 0xef, 0xcd, 0x88, 0x77, 0x66, 0x55, 0x88, 0x77, 0x66, 0x55});
  return remaining.execution == ExecutionState::transfer && core.progress().instructions == 7 &&
         core.registers() == expected && ring == final_ring;
}

bool modify_index_without_memory(const blackfin::NativeImage &image) {
  blackfin::Core core;
  core.install(image, 0);
  auto expected = initial_registers();
  expected.pc = advance_entry;
  reg(expected, Register::m0) = 6;
  reg(expected, Register::m1) = 0U - 4U;
  core.set_registers(expected);
  const auto result = core.run(3);
  expected.pc = advance_entry + advance.size();
  reg(expected, Register::i1) = ring_address + 6;
  return result.execution == ExecutionState::transfer && result.progress.instructions == 2 &&
         core.registers() == expected;
}

bool reverse_carry_increments(const blackfin::NativeImage &image) {
  auto bytes = std::to_array<std::uint8_t>({0x44, 0x33, 0x22, 0x11});
  const std::array regions{
      blackfin::Ram{.first = ring_address, .bytes = std::as_writable_bytes(std::span(bytes))}};
  blackfin::Core core(blackfin::Memory::mapped(regions));
  core.install(image, 0);
  Registers expected{.pc = reverse_entry};
  constexpr auto increment = 16U;
  reg(expected, Register::p0) = increment;
  reg(expected, Register::m2) = increment;
  reg(expected, Register::p4) = ring_address;
  reg(expected, Register::p5) = ring_address;
  reg(expected, Register::i1) = ring_address;
  reg(expected, Register::b1) = ring_address;
  reg(expected, Register::l1) = ring_size;
  reg(expected, Register::astat) = initial_astat;
  const auto start = expected;
  core.set_registers(start);

  // The carry continues below the word-alignment bits after eight additions.
  constexpr std::array offsets{16U, 8U, 24U, 4U, 20U, 12U, 28U, 2U};
  for (const auto offset : offsets) {
    const auto steps = core.run(2);
    expected.pc += 4;
    reg(expected, Register::p4) = ring_address + offset;
    reg(expected, Register::i1) = ring_address + offset;
    if (steps.execution != ExecutionState::yielded || steps.progress.instructions != 2 ||
        steps.progress.cycles != 2 || core.registers() != expected) {
      std::cerr << "Reverse-carry address sequence diverged at offset " << offset << '\n';
      return false;
    }
  }

  // The parallel load sees the starting index, before the reverse-carry update.
  const auto bundle = core.run(2);
  expected.pc += 10;
  reg(expected, Register::i1) = ring_address + increment;
  reg(expected, Register::r2) = first_word;
  if (bundle.execution != ExecutionState::yielded || bundle.progress.instructions != 2 ||
      bundle.progress.cycles != 2 || core.registers() != expected) {
    std::cerr << "Reverse-carry bundle did not load from the original index\n";
    return false;
  }

  core.reset(reverse_entry);
  core.set_registers(start);
  const auto whole = core.run(18);
  return whole.execution == ExecutionState::yielded && whole.progress.instructions == 18 &&
         whole.progress.cycles == 18 && core.registers() == expected;
}

bool signed_index_steps(const blackfin::NativeImage &image) {
  auto bytes = std::to_array<std::uint8_t>({0x44, 0x33, 0x22, 0x11});
  const std::array regions{
      blackfin::Ram{.first = ring_address, .bytes = std::as_writable_bytes(std::span(bytes))}};
  blackfin::Core core(blackfin::Memory::mapped(regions));
  core.install(image, 0);
  Registers expected{.pc = signed_steps_entry};
  reg(expected, Register::i1) = ring_address + 2;
  reg(expected, Register::b1) = ring_address;
  reg(expected, Register::l1) = ring_size;
  reg(expected, Register::m0) = 4;
  reg(expected, Register::m1) = 0U - 2U;
  reg(expected, Register::i2) = 1;
  reg(expected, Register::astat) = initial_astat;
  const auto start = expected;
  core.set_registers(start);

  constexpr auto ring_offsets = std::array{6U, 0U, 6U, 2U, 6U, 0U, 0U, 0U};
  constexpr auto linear_values = std::array{1U, 1U, 1U, 1U, 1U, 1U, 0xfffffffdU, 1U};
  for (std::size_t step = 0; step < ring_offsets.size(); ++step) {
    const auto result = core.run(1);
    expected.pc += 2;
    reg(expected, Register::i1) = ring_address + ring_offsets[step];
    reg(expected, Register::i2) = linear_values[step];
    if (result.execution != ExecutionState::yielded || result.progress.instructions != 1 ||
        result.progress.cycles != 1 || core.registers() != expected) {
      std::cerr << "DAG index modification diverged on instruction " << step << '\n';
      return false;
    }
  }

  const auto bundle = core.run(1);
  expected.pc += 8;
  reg(expected, Register::i1) = ring_address + 6;
  reg(expected, Register::r2) = first_word;
  if (bundle.execution != ExecutionState::yielded || bundle.progress.instructions != 1 ||
      bundle.progress.cycles != 1 || core.registers() != expected) {
    return false;
  }

  const auto instructions = ring_offsets.size() + 1;
  core.reset(signed_steps_entry);
  core.set_registers(start);
  const auto whole = core.run(instructions);
  return whole.execution == ExecutionState::yielded &&
         whole.progress.instructions == instructions && whole.progress.cycles == instructions &&
         core.registers() == expected;
}

bool reject_unmapped_load(const blackfin::NativeImage &image) {
  blackfin::Core core;
  core.install(image, 0);
  const auto start = initial_registers();
  core.set_registers(start);
  const auto result = core.run(1);
  return result.execution == ExecutionState::fault && result.progress.instructions == 0 &&
         result.fault ==
             blackfin::Fault{.reason = blackfin::FaultReason::memory, .address = entry} &&
         core.registers() == start;
}

}

int main() {
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(code))},
      blackfin::CodeSpan{.address = advance_entry, .bytes = std::as_bytes(std::span(advance))},
      blackfin::CodeSpan{.address = reverse_entry, .bytes = std::as_bytes(std::span(reverse))},
      blackfin::CodeSpan{.address = signed_steps_entry,
                         .bytes = std::as_bytes(std::span(signed_steps))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "dag-transfers", .variants = variants});
  if (!image) {
    std::cerr << "Blackfin DAG preparation failed at " << image.error().address << " with "
              << image.error().detail << '\n';
    return EXIT_FAILURE;
  }
  if (!run_transfers(*image) || !reject_unmapped_load(*image) ||
      !modify_index_without_memory(*image) || !reverse_carry_increments(*image) ||
      !signed_index_steps(*image)) {
    std::cerr << "Blackfin DAG memory transfer test failed\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}

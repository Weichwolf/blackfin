// SPDX-License-Identifier: GPL-3.0-only
#include "blackfin/core.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <span>

namespace {

using blackfin::ExecutionState;
using blackfin::Register;
using blackfin::Registers;

constexpr auto entry = 0x1000U;
constexpr auto timing_entry = 0x1100U;

// GNU as 2.42, -mcpu=bf531, from cycles.s. Omit the alignment NOP.
constexpr auto code = std::to_array<std::uint8_t>(
    {0x80, 0x61, 0x49, 0x60, 0x39, 0x3c, 0x01, 0xe1, 0xfe, 0xff, 0x41, 0xe1, 0xff,
     0xff, 0x31, 0x3c, 0x97, 0x31, 0x9e, 0x31, 0xa7, 0x31, 0x95, 0x61, 0x15, 0x3e,
     0xae, 0x31, 0xb7, 0x31, 0xbe, 0x31, 0x10, 0x3e, 0x87, 0x31, 0x8e, 0x31});
constexpr auto timing_code = std::to_array<std::uint8_t>({0x91,
                                                          0x61,
                                                          0x11,
                                                          0x3e,
                                                          0x09,
                                                          0x02,
                                                          0x02,
                                                          0x18,
                                                          0x00,
                                                          0x00,
                                                          0x02,
                                                          0x14,
                                                          0xc8,
                                                          0x40,
                                                          0x96,
                                                          0x31});

std::uint32_t reg(const Registers &registers, Register name) noexcept {
  return registers.values[static_cast<std::size_t>(name)];
}

bool read_counter(const blackfin::NativeImage &image) {
  blackfin::Core core;
  core.install(image, 0);
  core.reset(entry);
  const auto wrap = core.run(12);
  const auto registers = core.registers();
  if (wrap.execution != ExecutionState::yielded || wrap.progress.instructions != 12 ||
      wrap.progress.cycles != 12 || reg(registers, Register::cycles) != 0 ||
      reg(registers, Register::cycles2) != 9 || registers.cycles_high != 10) {
    return false;
  }
  const auto snapshot = core.save();
  const auto finish = core.run(10);
  const auto final = core.state();
  const auto result = final.registers;
  // Read latch, rollover and CCEN results from GNU BF531.
  constexpr std::array expected_data{10U, 2U, 0U, 0xfffffffeU, 9U, 0xffffffffU, 9U, 1U};
  for (std::size_t i = 0; i < expected_data.size(); ++i) {
    if (result.values[i] != expected_data[i]) { return false; }
  }
  constexpr auto total_instructions = 17U;
  if (finish.execution != ExecutionState::transfer || finish.progress.instructions != 5 ||
      finish.progress.cycles != 5 || final.progress.instructions != total_instructions ||
      final.progress.cycles != total_instructions || result.pc != entry + code.size() ||
      reg(result, Register::cycles) != 2 || reg(result, Register::cycles2) != 10 ||
      result.cycles_high != 10) {
    return false;
  }
  core.restore(snapshot);
  static_cast<void>(core.run(10));
  return core.state() == final;
}

bool nominal_timing(const blackfin::NativeImage &image) {
  blackfin::Core core;
  core.install(image, 0);
  core.reset(timing_entry);
  const auto next = core.run(11);
  constexpr auto measured_counter = 23U;
  constexpr auto modeled_cycles = 25U;
  return next.execution == ExecutionState::transfer && next.progress.instructions == 7 &&
         next.progress.cycles == modeled_cycles &&
         reg(core.registers(), Register::r2) == measured_counter &&
         reg(core.registers(), Register::cycles) == measured_counter + 1;
}

bool cycle_deadlines(const blackfin::NativeImage &image, std::uint32_t address) {
  blackfin::Core stepped;
  blackfin::Core bounded;
  stepped.install(image, 0);
  bounded.install(image, 0);
  constexpr auto last_deadline = 26U;
  for (std::uint64_t deadline = 0; deadline <= last_deadline; ++deadline) {
    stepped.reset(address);
    bounded.reset(address);
    static_cast<void>(stepped.run(0));
    while (stepped.progress().cycles < deadline) {
      if (stepped.run(1).execution != ExecutionState::yielded) { break; }
    }
    const auto result = bounded.run_until(deadline);
    if (result.progress != stepped.progress() || bounded.state() != stepped.state()) {
      return false;
    }
    if (result.execution == ExecutionState::yielded) {
      const auto unchanged = bounded.state();
      if (bounded.run_until(deadline).progress != blackfin::Progress{} ||
          bounded.state() != unchanged) {
        return false;
      }
    }
  }
  stepped.reset(address);
  bounded.reset(address);
  constexpr auto instruction_limit = 3U;
  const auto expected = stepped.run(instruction_limit);
  const auto limited = bounded.run_until(last_deadline, instruction_limit);
  return limited.progress == expected.progress && bounded.state() == stepped.state();
}

bool extended_timing() {
  using blackfin::CodeSelection;
  const std::array spans{
      blackfin::CodeSpan{.address = timing_entry, .bytes = std::as_bytes(std::span(timing_code))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const blackfin::CodeImage fixture{.identity = "conditional-flow", .variants = variants};
  const auto basic = blackfin::Core::compile(
      fixture, {.selection = CodeSelection::basic_blocks, .stop_before = std::nullopt});
  const auto extended = blackfin::Core::compile(
      fixture, {.selection = CodeSelection::extended_blocks, .stop_before = std::nullopt});
  constexpr auto first_branch = timing_entry + 6U;
  constexpr auto taken_target = timing_entry + 10U;
  constexpr auto instruction_limit = 3U;
  const auto stopped = blackfin::Core::compile(
      fixture, {.selection = CodeSelection::extended_blocks, .stop_before = taken_target});
  const auto limited = blackfin::Core::compile(fixture,
                                               {.selection = CodeSelection::extended_blocks,
                                                .block_instruction_limit = instruction_limit,
                                                .stop_before = std::nullopt});
  if (!basic || !extended || !stopped || !limited || !nominal_timing(*extended) ||
      !cycle_deadlines(*extended, timing_entry)) {
    return false;
  }

  blackfin::Core core;
  for (const auto *image : {&*basic, &*limited}) {
    core.install(*image, 0);
    core.reset(timing_entry);
    const auto result = core.run(11);
    if (result.execution != ExecutionState::transfer ||
        result.progress.instructions != instruction_limit || core.registers().pc != first_branch) {
      return false;
    }
  }
  core.install(*stopped, 0);
  core.reset(timing_entry);
  const auto result = core.run(11);
  return result.execution == ExecutionState::transfer &&
         result.progress.instructions == instruction_limit + 1 &&
         core.registers().pc == taken_target;
}

}

int main() {
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(code))},
      blackfin::CodeSpan{.address = timing_entry, .bytes = std::as_bytes(std::span(timing_code))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "cycle-counter", .variants = variants});
  if (!image || !read_counter(*image) || !nominal_timing(*image) ||
      !cycle_deadlines(*image, entry) || !cycle_deadlines(*image, timing_entry) ||
      !extended_timing()) {
    std::cerr << "Blackfin cycle-counter test failed\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}

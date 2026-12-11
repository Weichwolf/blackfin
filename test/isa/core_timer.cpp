// SPDX-License-Identifier: GPL-3.0-only
#include "blackfin/core.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <span>

namespace {

using blackfin::ExecutionState;
using blackfin::FaultReason;
using blackfin::Register;
using blackfin::Registers;

constexpr auto countdown_entry = 0x1000U;
constexpr auto interrupt_entry = 0x1100U;
constexpr auto handler_entry = 0x1180U;
constexpr auto user_read_entry = 0x1200U;

// GNU as 2.42, -mcpu=bf531, from core_timer.s. The gap before the handler is unused.
constexpr auto countdown = std::to_array<std::uint8_t>(
    {0x08, 0xe1, 0x00, 0x30, 0x48, 0xe1, 0xe0, 0xff, 0xc0, 0xa0, 0x79, 0x60, 0xc1, 0xb0,
     0x42, 0xa0, 0x41, 0x60, 0x41, 0xb0, 0x19, 0x60, 0xc1, 0xb0, 0x81, 0xe1, 0x01, 0x01,
     0x81, 0xb0, 0x39, 0x60, 0x01, 0x93, 0xc3, 0xa0, 0x81, 0xe1, 0x63, 0x00, 0x41, 0xb0,
     0xc1, 0xb0, 0x44, 0xa0, 0x05, 0x91, 0xc6, 0xa0, 0x29, 0x60, 0x01, 0x93, 0x07, 0x91});
constexpr auto interrupt = std::to_array<std::uint8_t>(
    {0x08, 0xe1, 0x00, 0x30, 0x48, 0xe1, 0xe0, 0xff, 0x09, 0xe1, 0x18, 0x20, 0x49, 0xe1, 0xe0, 0xff,
     0x80, 0xe1, 0x80, 0x11, 0x08, 0x93, 0x81, 0xe1, 0x40, 0x00, 0x41, 0x00, 0x51, 0x60, 0xc1, 0xb0,
     0x0a, 0xe1, 0x30, 0x11, 0x4a, 0xe1, 0x00, 0x00, 0x5a, 0x3e, 0x19, 0x60, 0x01, 0x93, 0x11, 0x00,
     0x0e, 0x64, 0x0e, 0x64, 0x0e, 0x64, 0x0e, 0x64, 0x0e, 0x64, 0x0e, 0x64, 0x27, 0x20});
constexpr auto handler =
    std::to_array<std::uint8_t>({0x3e, 0x30, 0xc2, 0xa0, 0x03, 0x91, 0xe3, 0x31, 0x11, 0x00, 0, 0});
constexpr auto user_read = std::to_array<std::uint8_t>({0xc0, 0xa0});
constexpr auto interrupt_on_branch = [] {
  auto code = interrupt;
  constexpr auto branch_offset = 0x36U;
  // core_timer.s with --defsym direct_branch_at_expiry=1 changes this instruction.
  code[branch_offset] = 0x01;
  code[branch_offset + 1] = 0x20;
  return code;
}();

std::uint32_t reg(const Registers &registers, Register name) noexcept {
  return registers.values[static_cast<std::size_t>(name)];
}

bool countdown_and_reload(const blackfin::NativeImage &image) {
  blackfin::Core core;
  core.install(image, 0);
  core.reset(countdown_entry);
  constexpr auto first_read = 15U;
  constexpr auto first_count = 3U;
  const auto partial = core.run(first_read);
  if (partial.execution != ExecutionState::yielded ||
      reg(core.registers(), Register::r3) != first_count || core.state().events.latched != 0) {
    return false;
  }
  const auto snapshot = core.save();
  constexpr auto finish_budget = 16U;
  const auto finished = core.run(finish_budget);
  const auto end = core.state();
  // Before setup, count reads as zero. First TCOUNT write initializes TPERIOD.
  // The running timer ignores the two attempted writes of 99 and reloads to 8.
  constexpr std::array expected{0U, 5U, 15U, 3U, 8U, 15U, 8U, 5U};
  constexpr auto timer_interrupt = 1U << 6U;
  constexpr auto stopped_count = 7U;
  if (finished.execution != ExecutionState::transfer ||
      !std::ranges::equal(expected, std::span(end.registers.values).first(expected.size())) ||
      end.events.latched != timer_interrupt || end.timer.count != stopped_count ||
      end.timer.scale != 1U || end.timer.deadline != blackfin::CoreTimer::stopped) {
    return false;
  }
  core.restore(snapshot);
  static_cast<void>(core.run(finish_budget));
  return core.state() == end;
}

bool interrupt_on_arithmetic(const blackfin::NativeImage &image) {
  blackfin::Core core;
  core.install(image, 0);
  core.reset(interrupt_entry);
  constexpr auto budget = 40U;
  const auto done = core.run(budget);
  auto registers = core.registers();
  constexpr auto resume_address = 0x1138U;
  constexpr auto expired_control = 0x0bU;
  if (done.execution != ExecutionState::transfer || reg(registers, Register::r2) != 0 ||
      reg(registers, Register::r3) != expired_control ||
      reg(registers, Register::r4) != resume_address || reg(registers, Register::r6) != 6 ||
      reg(registers, Register::r7) != 4 || core.state().events.latched != 0) {
    return false;
  }

  registers.pc = user_read_entry;
  core.set_registers(registers);
  const auto forbidden = core.run(1);
  return forbidden.execution == ExecutionState::fault && forbidden.progress.instructions == 0 &&
         forbidden.fault.reason == FaultReason::illegal_supervisor_resource;
}

bool deadline_at_interrupt_entry(const blackfin::NativeImage &image, bool counter_enabled) {
  blackfin::Core core;
  core.install(image, 0);
  constexpr auto ccen = 2U;
  constexpr auto counter_low = 0xfffffff8U;
  constexpr auto counter_high = 7U;
  const auto start = [&] {
    core.reset(interrupt_entry);
    auto registers = core.registers();
    registers.values[static_cast<std::size_t>(Register::syscfg)] = counter_enabled ? ccen : 0U;
    registers.values[static_cast<std::size_t>(Register::cycles)] = counter_low;
    registers.cycles_high = counter_high;
    core.set_registers(registers);
  };
  start();
  constexpr auto setup_budget = 32U;
  for (unsigned step = 0; step < setup_budget; ++step) {
    if (core.run(1).execution != ExecutionState::yielded) { return false; }
    if (core.registers().pc == handler_entry) {
      const auto expected = core.state();
      constexpr auto initial_counter =
          (static_cast<std::uint64_t>(counter_high) << 32U) | counter_low;
      const auto counter = initial_counter + (counter_enabled ? expected.progress.cycles : 0U);
      start();
      const auto stopped = core.run_until(expected.progress.cycles);
      const auto registers = core.registers();
      return stopped.execution == ExecutionState::yielded && core.state() == expected &&
             reg(registers, Register::cycles) == static_cast<std::uint32_t>(counter) &&
             registers.cycles_high == static_cast<std::uint32_t>(counter >> 32U);
    }
  }
  return false;
}

bool interrupt_at_direct_branch(const blackfin::NativeImage &image) {
  blackfin::Core core;
  core.install(image, 1);
  core.reset(interrupt_entry);
  constexpr auto through_branch = 20U;
  constexpr auto destination = 0x1138U;
  const auto stopped = core.run(through_branch);
  const auto registers = core.registers();
  if (stopped.execution != ExecutionState::yielded || registers.pc != handler_entry ||
      reg(registers, Register::reti) != destination || reg(registers, Register::r6) != 3U) {
    return false;
  }
  constexpr auto finish_budget = 12U;
  return core.run(finish_budget).execution == ExecutionState::transfer &&
         reg(core.registers(), Register::r4) == destination &&
         reg(core.registers(), Register::r6) == 5U && reg(core.registers(), Register::r7) == 3U;
}

}

int main() {
  const std::array spans{
      blackfin::CodeSpan{.address = countdown_entry, .bytes = std::as_bytes(std::span(countdown))},
      blackfin::CodeSpan{.address = interrupt_entry, .bytes = std::as_bytes(std::span(interrupt))},
      blackfin::CodeSpan{.address = handler_entry, .bytes = std::as_bytes(std::span(handler))},
      blackfin::CodeSpan{.address = user_read_entry, .bytes = std::as_bytes(std::span(user_read))}};
  const std::array branch_spans{
      blackfin::CodeSpan{.address = interrupt_entry,
                         .bytes = std::as_bytes(std::span(interrupt_on_branch))},
      blackfin::CodeSpan{.address = handler_entry, .bytes = std::as_bytes(std::span(handler))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans},
                            blackfin::CodeVariant{.id = 1, .spans = branch_spans}};
  const auto image = blackfin::Core::compile({.identity = "core-timer", .variants = variants});
  if (!image || !countdown_and_reload(*image) || !interrupt_on_arithmetic(*image) ||
      !deadline_at_interrupt_entry(*image, false) || !deadline_at_interrupt_entry(*image, true) ||
      !interrupt_at_direct_branch(*image)) {
    std::cerr << "Blackfin core timer test failed\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}

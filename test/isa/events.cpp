// SPDX-License-Identifier: GPL-3.0-only
#include "blackfin/core.hpp"
#include "blackfin/memory.hpp"
#include "core_timer.hpp"
#include "jit/llvm/prepare.hpp"
#include "runtime.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <span>

namespace {

using blackfin::Register;
using blackfin::State;
using blackfin::Stop;

constexpr std::uint32_t entry = 0x1000;
constexpr std::uint32_t irq15 = 0x1040;
constexpr std::uint32_t after_irq = 0x1048;
constexpr std::uint32_t irq15_bit = 0x8000;
constexpr std::uint32_t fixed_mask = 0x1f;
constexpr std::uint32_t irq15_mask = fixed_mask | irq15_bit;
constexpr std::uint32_t stack_top = 0x9800;
constexpr std::uint32_t saved_reti_address = stack_top - 4;
constexpr std::uint32_t user_stack = 0x9700;
constexpr std::uint32_t interrupt_disable = 0x10;

// GNU as 2.42, -mcpu=bf531, from events.s. Stop before the final self-jump.
constexpr auto startup = std::to_array<std::uint8_t>(
    {0x0e, 0xe1, 0x00, 0x98, 0x4e, 0xe1, 0x00, 0x00, 0x0a, 0xe1, 0x00, 0x97, 0x4a, 0xe1, 0x00,
     0x00, 0x42, 0x3e, 0x09, 0xe1, 0x3c, 0x20, 0x49, 0xe1, 0xe0, 0xff, 0x08, 0xe1, 0x40, 0x10,
     0x48, 0xe1, 0x00, 0x00, 0x48, 0x93, 0x08, 0x60, 0x78, 0x4f, 0x40, 0x00, 0x9f, 0x00, 0x08,
     0xe1, 0x48, 0x10, 0x58, 0x3e, 0x11, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
     0x00, 0x00, 0x00, 0x00, 0x7b, 0x01, 0xd8, 0x33, 0x66, 0x32, 0x11, 0x00});
constexpr auto flags =
    std::to_array<std::uint8_t>({0x31, 0x38, 0x08, 0x4f, 0x16, 0x31, 0xf8, 0x4a, 0x1e, 0x31});
constexpr auto raise = std::to_array<std::uint8_t>({0x9f, 0x00});
constexpr auto push = std::to_array<std::uint8_t>({0x7b, 0x01});
constexpr auto pop = std::to_array<std::uint8_t>({0x17,
                                                  0x01,
                                                  0x1e,
                                                  0x01,
                                                  0x19,
                                                  0x01,
                                                  0x10,
                                                  0x01,
                                                  0x20,
                                                  0x01,
                                                  0x26,
                                                  0x01,
                                                  0x34,
                                                  0x01,
                                                  0x3b,
                                                  0x01});
constexpr auto cli = std::to_array<std::uint8_t>({0x37, 0x00});
constexpr auto rti = std::to_array<std::uint8_t>({0x11, 0x00});

std::uint32_t &reg(State &state, Register name) noexcept {
  return state.registers.values[static_cast<std::size_t>(name)];
}

bool check_reset_and_user_stacks() {
  auto block = blackfin::PreparedBlock::prepare(entry, std::as_bytes(std::span(startup)));
  if (!block) { return false; }
  State state{.registers = {.pc = entry}};
  unsigned writes{};
  const blackfin::Bus bus{
      .context = &writes,
      .access = [](void *context, auto operation, auto address, auto value) noexcept {
        ++*static_cast<unsigned *>(context);
        return operation == blackfin::BusOperation::write_word && address == saved_reti_address &&
               value == after_irq;
      }};
  return block->run(state, bus) == Stop::completed && state.registers.pc == after_irq &&
         writes == 1 && state.events.vectors[15] == irq15 && state.events.latched == 0 &&
         state.events.active == 0 && state.events.mask == irq15_mask &&
         state.events.supervisor_sp == saved_reti_address &&
         reg(state, Register::usp) == user_stack && reg(state, Register::sp) == user_stack &&
         reg(state, Register::p3) == user_stack && reg(state, Register::p4) == saved_reti_address &&
         reg(state, Register::reti) == after_irq;
}

bool check_logical_flags() {
  constexpr std::uint32_t initial_flags = 0x0300106d;
  constexpr std::uint32_t first_flags = 0x02001065;
  constexpr std::uint32_t final_flags = 0x02000062;
  auto block = blackfin::PreparedBlock::prepare(entry, std::as_bytes(std::span(flags)));
  if (!block) { return false; }
  State state{.registers = {.pc = entry}};
  reg(state, Register::r0) = 0x80000000;
  reg(state, Register::r1) = initial_flags;
  return block->run(state) == Stop::completed && reg(state, Register::r0) == 0x80000000 &&
         reg(state, Register::r2) == first_flags && reg(state, Register::r3) == final_flags;
}

bool check_same_level_interrupt() {
  auto block = blackfin::PreparedBlock::prepare(entry, std::as_bytes(std::span(raise)));
  auto handler = blackfin::PreparedBlock::prepare(irq15, std::as_bytes(std::span(rti)));
  if (!block || !handler) { return false; }
  State state{.registers = {.pc = entry}};
  state.events.active = irq15_bit;
  state.events.mask |= irq15_bit;
  state.events.vectors[15] = irq15;
  if (block->run(state) != Stop::completed || state.registers.pc != entry + 2 ||
      state.events.latched != irq15_bit || state.events.active != irq15_bit) {
    return false;
  }
  state.registers.pc = entry;
  reg(state, Register::syscfg) |= 4;
  if (block->run(state) != Stop::completed || state.registers.pc != irq15 ||
      reg(state, Register::reti) != (entry | 1U) || state.events.latched != 0 ||
      state.events.active != (irq15_bit | interrupt_disable)) {
    return false;
  }
  return handler->run(state) == Stop::completed && state.registers.pc == entry &&
         state.events.active == irq15_bit;
}

bool check_masked_timer() {
  // STI R0 followed by CLI R7, using the encodings from events.s.
  constexpr auto code = std::to_array<std::uint8_t>({0x40, 0x00, 0x37, 0x00});
  const auto block = blackfin::PreparedBlock::prepare(entry, std::as_bytes(std::span(code)));
  if (!block) { return false; }
  constexpr auto timer_bit = 1U << blackfin::timer_event;
  constexpr auto other_bit = 1U << 10U;
  State state{.registers = {.pc = entry}};
  state.events.active = irq15_bit;
  state.events.latched = other_bit;
  state.events.vectors[blackfin::timer_event] = irq15;
  state.timer.control = 3;
  state.timer.deadline = 1;
  if (blackfin::interrupt_service_due(state)) { return false; }
  ++state.progress.cycles;
  if (!blackfin::interrupt_service_due(state) ||
      blackfin::service_interrupts(state) != Stop::completed ||
      state.events.latched != (timer_bit | other_bit) || blackfin::interrupt_service_due(state)) {
    return false;
  }
  // The timer must preempt the active IVG15 handler immediately after STI.
  // The masked IVG10 remains pending and CLI must not retire.
  reg(state, Register::r0) = timer_bit;
  return block->run(state) == Stop::completed && state.registers.pc == irq15 &&
         reg(state, Register::reti) == entry + 2 && state.events.latched == other_bit &&
         (state.events.mask & timer_bit) != 0 && reg(state, Register::r7) == 0;
}

bool check_interrupt_control_faults() {
  auto push_block = blackfin::PreparedBlock::prepare(entry, std::as_bytes(std::span(push)));
  auto cli_block = blackfin::PreparedBlock::prepare(entry, std::as_bytes(std::span(cli)));
  if (!push_block || !cli_block) { return false; }
  State state{.registers = {.pc = entry}};
  state.events.active = 0;
  reg(state, Register::sp) = stack_top;
  if (push_block->run(state) != Stop::illegal_supervisor_resource ||
      cli_block->run(state) != Stop::illegal_supervisor_resource || state.registers.pc != entry ||
      reg(state, Register::sp) != stack_top) {
    return false;
  }
  state.events.active = irq15_bit | interrupt_disable;
  state.events.mask |= irq15_bit;
  state.events.latched = irq15_bit;
  if (push_block->run(state) != Stop::bus_fault || state.registers.pc != entry ||
      reg(state, Register::sp) != stack_top ||
      state.events.active != (irq15_bit | interrupt_disable)) {
    return false;
  }
  return cli_block->run(state) == Stop::completed && state.events.mask == fixed_mask &&
         state.events.latched == irq15_bit && reg(state, Register::r7) == irq15_mask;
}

bool check_interrupt_stack_restore() {
  auto block = blackfin::PreparedBlock::prepare(entry, std::as_bytes(std::span(pop)));
  if (!block) { return false; }
  constexpr auto stack = stack_top;
  constexpr auto astat = 0x0300106dU;
  static constexpr std::array saved{
      0xfffffff8U, 0x40U, 0x800000U, 0x800010U, 0xffffff80U, astat, 0x2001U, after_irq};
  State state{.registers = {.pc = entry}};
  state.events.active = irq15_bit;
  reg(state, Register::sp) = stack;
  if (block->run(state) != Stop::bus_fault || state.registers.pc != entry ||
      reg(state, Register::sp) != stack || reg(state, Register::m3) != 0) {
    return false;
  }
  const blackfin::Bus bus{.read = [](void *, auto width, auto address, auto &value) noexcept {
    const auto index = (address - stack) / sizeof(std::uint32_t);
    if (width != blackfin::MemoryWidth::word || index >= saved.size()) { return false; }
    value = saved[index];
    return true;
  }};
  return block->run(state, bus) == Stop::completed && state.registers.pc == entry + pop.size() &&
         reg(state, Register::sp) == stack + sizeof(saved) &&
         reg(state, Register::m3) == saved[0] && reg(state, Register::l2) == saved[1] &&
         reg(state, Register::b1) == saved[2] && reg(state, Register::i0) == saved[3] &&
         reg(state, Register::a0x) == 0x80U && reg(state, Register::astat) == astat &&
         reg(state, Register::lt1) == 0x2000U && reg(state, Register::reti) == after_irq &&
         state.events.active == (irq15_bit | interrupt_disable);
}
}

int main() try {
  if (!check_reset_and_user_stacks() || !check_logical_flags() || !check_same_level_interrupt() ||
      !check_masked_timer() || !check_interrupt_control_faults() ||
      !check_interrupt_stack_restore()) {
    std::cerr << "Incorrect reset, flag, interrupt or supervisor stack behavior\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
} catch (...) { return EXIT_FAILURE; }

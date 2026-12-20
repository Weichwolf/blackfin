// SPDX-License-Identifier: GPL-3.0-only
#include "blackfin/core.hpp"
#include "blackfin/memory.hpp"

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
constexpr auto guarded_call_entry = 0x1200U;
constexpr auto register_run_entry = 0x1800U;
constexpr auto guarded_conditional_entry = 0x1900U;
constexpr auto guarded_direct_entry = 0x1a00U;
constexpr auto guarded_dsp_entry = 0x1b00U;
constexpr auto loop_grant_entry = 0x1d00U;
constexpr auto mac_reduction_entry = 0x1e00U;
constexpr auto signed_halfword_max = 0x7fffU;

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
constexpr auto guarded_call_code =
    std::to_array<std::uint8_t>({0x00, 0x0c, 0x02, 0x18, 0x60, 0x00, 0x19, 0x64, 0x51, 0x00});
constexpr auto far_target_code = std::to_array<std::uint8_t>(
    {0x00, 0x0c, 0x04, 0x18, 0x60, 0x00, 0x00, 0x00, 0x51, 0x00, 0x19, 0x64, 0x51, 0x00});
// The taken branch enters the second halfword of a 32-bit immediate load.
constexpr auto overlapping_target_code = std::to_array<std::uint8_t>(
    {0x00, 0x0c, 0x03, 0x18, 0x60, 0x00, 0x08, 0xe1, 0x19, 0x64, 0x51, 0x00});
constexpr auto register_run_code = std::to_array<std::uint8_t>({
    0x08, 0x64, 0x19, 0x64, 0x0a, 0x64, 0x10, 0x64, 0x0b, 0x64, 0x0b, 0x64,
    0x0b, 0x64, 0x0b, 0x64, 0x0b, 0x64, 0x0b, 0x64, 0x0b, 0x64, 0x0b, 0x64,
    0x0b, 0x64, 0x00, 0xc3, 0x01, 0x21, 0x00, 0xc3, 0x41, 0x21,
});
constexpr auto guarded_conditional_code = std::to_array<std::uint8_t>({
    0x0c, 0x64, 0x0c, 0x64, 0x0c, 0x64, 0x0c, 0x64, 0x0c, 0x64, 0x0c, 0x64,
    0x0c, 0x64, 0x0c, 0x64, 0x0c, 0x64, 0x08, 0x64, 0x10, 0x0c, 0x03, 0x18,
    0x11, 0x64, 0x0b, 0x64, 0x22, 0x64, 0x0a, 0x64, 0x19, 0x64,
});
constexpr auto guarded_direct_code =
    std::to_array<std::uint8_t>({0x08, 0x64, 0x00, 0x93, 0x00, 0xe3, 0x05, 0x00, 0x11, 0x64,
                                 0x0b, 0x64, 0x03, 0x20, 0x22, 0x64, 0x10, 0x00, 0x00, 0x00});
constexpr auto local_jump_code = std::to_array<std::uint8_t>({0x02,
                                                              0x20,
                                                              0x08,
                                                              0x64,
                                                              0x19,
                                                              0x64,
                                                              0x03,
                                                              0x20,
                                                              0x02,
                                                              0xe1,
                                                              0x34,
                                                              0x12,
                                                              0x0b,
                                                              0x64,
                                                              0x51,
                                                              0x00});
constexpr auto guarded_dsp_code = std::to_array<std::uint8_t>(
    {0x08, 0x64, 0x04, 0xc6, 0x00, 0x02, 0x00, 0xc4, 0x09, 0x04, 0x00, 0xc4, 0x11, 0x06});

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

bool cycle_deadlines(const blackfin::NativeImage &image,
                     std::uint32_t address,
                     std::uint32_t initial_r0 = 0) {
  blackfin::Core stepped;
  blackfin::Core bounded;
  stepped.install(image, 0);
  bounded.install(image, 0);
  const auto start = [address, initial_r0](blackfin::Core &core) {
    core.reset(address);
    auto registers = core.registers();
    registers.values[static_cast<std::size_t>(Register::r0)] = initial_r0;
    core.set_registers(registers);
  };
  constexpr auto last_deadline = 26U;
  for (std::uint64_t deadline = 0; deadline <= last_deadline; ++deadline) {
    start(stepped);
    start(bounded);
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
  start(stepped);
  start(bounded);
  constexpr auto instruction_limit = 3U;
  const auto expected = stepped.run(instruction_limit);
  const auto limited = bounded.run_until(last_deadline, instruction_limit);
  return limited.progress == expected.progress && bounded.state() == stepped.state();
}

// Resume the same native span on both sides of a CCEN change. None of
// these instructions reads CYCLES, so the visible CYCLES2 latch stays put.
bool counter_resume(const blackfin::NativeImage &image) {
  constexpr auto count = 15U;
  constexpr auto ccen = 2U;
  constexpr auto latch = 0x12345678U;
  constexpr auto initial = 0xfffffffffffffffcULL;
  blackfin::Core core;
  core.install(image, 0);
  for (const bool enabled : {false, true}) {
    for (auto split = 1U; split < count; ++split) {
      core.reset(register_run_entry);
      auto registers = core.registers();
      auto &values = registers.values;
      if (enabled) { values[static_cast<std::size_t>(Register::syscfg)] |= ccen; }
      values[static_cast<std::size_t>(Register::cycles)] = static_cast<std::uint32_t>(initial);
      values[static_cast<std::size_t>(Register::cycles2)] = latch;
      registers.cycles_high = static_cast<std::uint32_t>(initial >> 32U);
      core.set_registers(registers);
      const auto matches = [&core](std::uint64_t expected) {
        const auto current = core.registers();
        return reg(current, Register::cycles) == static_cast<std::uint32_t>(expected) &&
               current.cycles_high == expected >> 32U && reg(current, Register::cycles2) == latch;
      };
      const auto first = core.run_until(split);
      if (first.progress != blackfin::Progress{.instructions = split, .cycles = split} ||
          !matches(enabled ? initial + split : initial)) {
        return false;
      }
      registers = core.registers();
      values[static_cast<std::size_t>(Register::syscfg)] ^= ccen;
      core.set_registers(registers);
      const auto second = core.run_until(count);
      const auto rest = count - split;
      if (second.progress != blackfin::Progress{.instructions = rest, .cycles = rest} ||
          !matches(initial + (enabled ? split : rest))) {
        return false;
      }
    }
  }
  return true;
}

bool register_run_boundaries(const blackfin::NativeImage &image) {
  constexpr auto counter_low = 0xfffffffdU;
  blackfin::Core core;
  core.install(image, 0);
  core.reset(register_run_entry);
  auto registers = core.registers();
  registers.values[static_cast<std::size_t>(Register::syscfg)] |= 2U;
  registers.values[static_cast<std::size_t>(Register::cycles)] = counter_low;
  core.set_registers(registers);
  const auto run = core.run(16);
  if (run.execution != ExecutionState::transfer ||
      run.progress != blackfin::Progress{.instructions = 15, .cycles = 15} ||
      core.registers().pc != register_run_entry + register_run_code.size() ||
      reg(core.registers(), Register::r0) != 3 || reg(core.registers(), Register::r3) != 9 ||
      reg(core.registers(), Register::r4) != 9 || reg(core.registers(), Register::r5) != 9 ||
      reg(core.registers(), Register::cycles) != 12 || core.registers().cycles_high != 1) {
    return false;
  }

  constexpr auto early_loop_bottom = register_run_entry + 2U;
  constexpr auto late_loop_bottom = register_run_entry + (2U * 9U);
  // Expired loops leave their bottom addresses intact. An inactive
  // first loop must still allow the second loop to redirect execution.
  registers.values[static_cast<std::size_t>(Register::lb0)] = early_loop_bottom;
  registers.values[static_cast<std::size_t>(Register::lb1)] = late_loop_bottom;
  auto expected = core.state();
  core.reset(register_run_entry);
  core.set_registers(registers);
  const auto inactive = core.run(16);
  expected.registers.values[static_cast<std::size_t>(Register::lb0)] = early_loop_bottom;
  expected.registers.values[static_cast<std::size_t>(Register::lb1)] = late_loop_bottom;
  if (inactive.progress != run.progress || core.state() != expected) { return false; }

  constexpr auto early_loop_cycles = 17U;
  constexpr auto late_loop_cycles = 25U;
  constexpr auto late_loop_counter = 22U;
  constexpr auto early_product = 24U;
  constexpr auto late_product = 36U;
  constexpr auto loop_budget = 32U;
  for (const auto [count, top] :
       {std::array{Register::lc0, Register::lt0}, std::array{Register::lc1, Register::lt1}}) {
    const bool late = count == Register::lc1;
    auto loop = registers;
    loop.values[static_cast<std::size_t>(count)] = 2;
    loop.values[static_cast<std::size_t>(top)] = register_run_entry;
    core.reset(register_run_entry);
    core.set_registers(loop);
    const auto result = core.run(loop_budget);
    const auto expected_cycles = late ? late_loop_cycles : early_loop_cycles;
    const auto expected_product = late ? late_product : early_product;
    if (result.execution != ExecutionState::transfer ||
        result.progress !=
            blackfin::Progress{.instructions = expected_cycles, .cycles = expected_cycles} ||
        reg(core.registers(), Register::r0) != (late ? 6U : 4U) ||
        reg(core.registers(), Register::r1) != 6 ||
        reg(core.registers(), Register::r3) != (late ? 15U : 9U) ||
        reg(core.registers(), Register::r4) != expected_product ||
        reg(core.registers(), Register::r5) != expected_product ||
        reg(core.registers(), count) != 0 ||
        reg(core.registers(), Register::cycles) != (late ? late_loop_counter : 14U) ||
        core.registers().cycles_high != 1) {
      return false;
    }
  }
  return true;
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
  const blackfin::CodeLocation start{.variant = 0, .address = timing_entry};
  if (basic->prepared_span_size(start) != first_branch - timing_entry ||
      limited->prepared_span_size(start) != first_branch - timing_entry ||
      stopped->prepared_span_size(start) != taken_target - timing_entry ||
      stopped->prepared_span_size({.variant = 0, .address = taken_target}) != 0) {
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

bool guarded_call() {
  constexpr auto join = guarded_call_entry + 6U;
  constexpr auto callee = 0x1300U;
  constexpr auto exit = 0x1400U;
  const std::array spans{blackfin::CodeSpan{.address = guarded_call_entry,
                                            .bytes = std::as_bytes(std::span(guarded_call_code))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const blackfin::CodeImage fixture{.identity = "guarded-call", .variants = variants};
  constexpr auto selection = blackfin::CodeSelection::extended_blocks;
  const auto image =
      blackfin::Core::compile(fixture, {.selection = selection, .stop_before = std::nullopt});
  const auto stop_at_join =
      blackfin::Core::compile(fixture, {.selection = selection, .stop_before = join});
  if (!image || !stop_at_join) { return false; }

  blackfin::Core core;
  const auto start = [&](const blackfin::NativeImage &code_image, std::uint32_t argument) {
    core.install(code_image, 0);
    core.reset(guarded_call_entry);
    auto registers = core.registers();
    registers.values[static_cast<std::size_t>(Register::r0)] = argument;
    registers.values[static_cast<std::size_t>(Register::p0)] = callee;
    registers.values[static_cast<std::size_t>(Register::p1)] = exit;
    core.set_registers(registers);
  };

  start(*image, 0);
  const auto skipped = core.run_until(10);
  if (skipped.execution != ExecutionState::yielded || skipped.progress.instructions != 2 ||
      skipped.progress.cycles != 10 || core.registers().pc != join ||
      core.run(16).execution != ExecutionState::transfer || core.registers().pc != exit ||
      reg(core.registers(), Register::r1) != 3 || reg(core.registers(), Register::rets) != 0) {
    return false;
  }

  start(*image, 1);
  if (core.run(16).execution != ExecutionState::transfer || core.registers().pc != callee ||
      reg(core.registers(), Register::rets) != join) {
    return false;
  }
  auto returned = core.registers();
  returned.pc = reg(returned, Register::rets);
  core.set_registers(returned);
  if (core.run(16).execution != ExecutionState::transfer || core.registers().pc != exit ||
      reg(core.registers(), Register::r1) != 3) {
    return false;
  }

  start(*stop_at_join, 0);
  return core.run(16).execution == ExecutionState::transfer && core.registers().pc == join &&
         reg(core.registers(), Register::r1) == 0;
}

bool conditional_join(const blackfin::NativeImage &image) {
  constexpr auto short_entry = guarded_conditional_entry + 18U;
  constexpr auto join = short_entry + 10U;
  constexpr auto interior = join + 2U;
  constexpr auto exit = guarded_conditional_entry + guarded_conditional_code.size();
  blackfin::Core core;
  core.install(image, 0);
  constexpr blackfin::Progress taken_path{.instructions = 15, .cycles = 23};
  constexpr blackfin::Progress fallthrough{.instructions = 17, .cycles = 17};
  for (const bool taken : {false, true}) {
    core.reset(guarded_conditional_entry);
    auto registers = core.registers();
    registers.values[static_cast<std::size_t>(Register::r0)] = taken ? 1U : 0U;
    core.set_registers(registers);
    const auto result = core.run(32);
    // Eleven ALU operations, a 9/1-cycle branch, an optional pair and a three-op suffix.
    const auto expected = taken ? taken_path : fallthrough;
    if (result.execution != ExecutionState::transfer || result.progress != expected ||
        core.registers().pc != exit || reg(core.registers(), Register::r1) != (taken ? 3U : 5U) ||
        reg(core.registers(), Register::r2) != 5U || reg(core.registers(), Register::r4) != 9U ||
        reg(core.registers(), Register::r3) != (taken ? 0U : 1U)) {
      return false;
    }
  }
  return cycle_deadlines(image, guarded_conditional_entry) &&
         cycle_deadlines(image, guarded_conditional_entry, 1) &&
         cycle_deadlines(image, short_entry) && cycle_deadlines(image, short_entry, 1) &&
         cycle_deadlines(image, join) && cycle_deadlines(image, interior);
}

bool guarded_direct_branches() {
  constexpr auto store_address = 0x8000U;
  constexpr auto call = guarded_direct_entry + 4U;
  constexpr auto ret = guarded_direct_entry + 8U;
  constexpr auto callee = guarded_direct_entry + 14U;
  const std::array spans{blackfin::CodeSpan{
      .address = guarded_direct_entry, .bytes = std::as_bytes(std::span(guarded_direct_code))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "guarded-direct", .variants = variants});
  if (!image) { return false; }

  std::array<std::byte, 4> data{};
  const std::array memory{blackfin::Ram{.first = store_address, .bytes = data}};
  blackfin::Core core(blackfin::Memory::fixed_mapped(memory));
  core.install(*image, 0);
  const auto reset = [&](unsigned loop_count) {
    core.reset(guarded_direct_entry);
    data.fill(std::byte{});
    auto registers = core.registers();
    registers.values[static_cast<std::size_t>(Register::p0)] = store_address;
    registers.values[static_cast<std::size_t>(Register::lc0)] = loop_count;
    registers.values[static_cast<std::size_t>(Register::lt0)] = guarded_direct_entry;
    registers.values[static_cast<std::size_t>(Register::lb0)] = call;
    core.set_registers(registers);
  };

  reset(0);
  const auto limited = core.run_until(2);
  if (limited.execution != ExecutionState::yielded ||
      limited.progress != blackfin::Progress{.instructions = 2, .cycles = 2} ||
      core.registers().pc != call || reg(core.registers(), Register::rets) != 0 ||
      data.front() != std::byte{1}) {
    return false;
  }

  for (const unsigned count : {0U, 2U}) {
    reset(count);
    const auto first = core.run(3);
    const auto expected_link = count == 0 ? ret : guarded_direct_entry;
    if (first.progress != blackfin::Progress{.instructions = 3, .cycles = 7} ||
        core.registers().pc != callee || reg(core.registers(), Register::rets) != expected_link ||
        data.front() != std::byte{1}) {
      return false;
    }
    const auto run = core.run(24);
    const unsigned visits = count == 0 ? 1U : count;
    if (run.execution != ExecutionState::transfer ||
        core.registers().pc != guarded_direct_entry + guarded_direct_code.size() ||
        reg(core.registers(), Register::r1) != 2 ||
        reg(core.registers(), Register::r2) != 4 * visits ||
        reg(core.registers(), Register::r3) != 1 || reg(core.registers(), Register::lc0) != 0 ||
        data.front() != static_cast<std::byte>(visits)) {
      return false;
    }
  }
  return true;
}

bool guarded_dsp_loop(const blackfin::NativeImage &image) {
  constexpr auto packed_input = 0x00020002U;
  constexpr auto packed_double = 0x00040004U;
  constexpr auto packed_triple = 0x00060006U;
  blackfin::Core core;
  core.install(image, 0);
  core.reset(guarded_dsp_entry);
  auto registers = core.registers();
  registers.values[static_cast<std::size_t>(Register::lc0)] = 2;
  registers.values[static_cast<std::size_t>(Register::lt0)] = guarded_dsp_entry;
  registers.values[static_cast<std::size_t>(Register::lb0)] = guarded_dsp_entry + 2U;
  core.set_registers(registers);
  const auto run = core.run(16);
  const auto result = core.registers();
  return run.execution == ExecutionState::transfer &&
         run.progress == blackfin::Progress{.instructions = 6, .cycles = 6} &&
         result.pc == guarded_dsp_entry + guarded_dsp_code.size() &&
         reg(result, Register::lc0) == 0 && reg(result, Register::r0) == 2 &&
         reg(result, Register::r1) == packed_input && reg(result, Register::r2) == packed_double &&
         reg(result, Register::r3) == packed_triple;
}

bool store_pair_boundaries() {
  // Last two instructions of .text.loop_edge in cycles.s, isolated to
  // exercise a pair without an LSETUP hint. R1 += 2; [P0] = R1.
  constexpr auto pair = std::to_array<std::uint8_t>({0x11, 0x64, 0x01, 0x93});
  constexpr auto destination = 0x8000U;
  constexpr auto store = entry + 2U;
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(pair))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "store-pair", .variants = variants});
  if (!image) { return false; }

  std::array<std::byte, 4> data{};
  const std::array memory{blackfin::Ram{.first = destination, .bytes = data}};
  blackfin::Core core(blackfin::Memory::fixed_mapped(memory));
  core.install(*image, 0);
  const auto start = [&](std::uint32_t address, std::uint32_t bottom) {
    data.fill(std::byte{});
    core.reset(entry);
    auto registers = core.registers();
    registers.values[static_cast<std::size_t>(Register::p0)] = address;
    registers.values[static_cast<std::size_t>(Register::lc0)] = bottom == 0 ? 0U : 3U;
    registers.values[static_cast<std::size_t>(Register::lt0)] = entry;
    registers.values[static_cast<std::size_t>(Register::lb0)] = bottom;
    core.set_registers(registers);
  };
  for (const auto bottom : {entry, store}) {
    start(destination, bottom);
    const auto result = core.run(16);
    const auto retired = bottom == entry ? 4U : 6U;
    if (result.execution != ExecutionState::transfer ||
        result.progress != blackfin::Progress{.instructions = retired, .cycles = retired} ||
        core.registers().pc != entry + pair.size() || reg(core.registers(), Register::lc0) != 0 ||
        reg(core.registers(), Register::r1) != 6 || data.front() != std::byte{6}) {
      return false;
    }
  }
  start(destination, 0);
  const auto split = core.run_until(1);
  if (split.execution != ExecutionState::yielded || core.registers().pc != store ||
      data.front() != std::byte{} || core.run(1).progress.instructions != 1 ||
      data.front() != std::byte{2}) {
    return false;
  }
  start(destination + 1, 0);
  const auto failed = core.run(16);
  return failed.execution == ExecutionState::fault &&
         failed.fault ==
             blackfin::Fault{.reason = blackfin::FaultReason::misaligned_store, .address = store} &&
         failed.progress == blackfin::Progress{.instructions = 1, .cycles = 1} &&
         core.registers().pc == store && reg(core.registers(), Register::r1) == 2 &&
         data.front() == std::byte{};
}

bool resumed_loop_bottom(const blackfin::NativeImage &image) {
  constexpr auto top = entry + 4U;
  constexpr auto inner = top + 2U;
  constexpr auto bottom = top + 4U;
  constexpr auto after = bottom + 2U;
  constexpr auto destination = 0x8000U;

  struct Case {
    std::array<std::uint32_t, 2> bottoms;
    std::array<std::uint32_t, 2> counts;
    std::uint32_t next;
    std::array<std::uint32_t, 2> remaining;
  };

  constexpr std::array cases{
      Case{.bottoms = {bottom, 0}, .counts = {3, 4}, .next = top, .remaining = {2, 4}},
      Case{.bottoms = {bottom, 0}, .counts = {1, 4}, .next = after, .remaining = {0, 4}},
      Case{.bottoms = {bottom, 0}, .counts = {0, 4}, .next = after, .remaining = {0, 4}},
      Case{.bottoms = {0, 0}, .counts = {3, 4}, .next = after, .remaining = {3, 4}},
      Case{.bottoms = {0, bottom}, .counts = {3, 2}, .next = inner, .remaining = {3, 1}},
      Case{.bottoms = {bottom, bottom}, .counts = {3, 2}, .next = inner, .remaining = {3, 1}},
      Case{.bottoms = {bottom, bottom}, .counts = {3, 1}, .next = top, .remaining = {2, 0}},
      Case{.bottoms = {bottom, bottom}, .counts = {3, 0}, .next = top, .remaining = {2, 0}},
      Case{.bottoms = {bottom, bottom}, .counts = {1, 1}, .next = after, .remaining = {0, 0}},
  };
  std::array<std::byte, 4> data{};
  const std::array memory{blackfin::Ram{.first = destination, .bytes = data}};
  blackfin::Core core(blackfin::Memory::fixed_mapped(memory));
  core.install(image, 0);
  for (const auto &test : cases) {
    // Resume inside the same image with live loop registers that can
    // disagree with the decoded LSETUP. A split forces scalar retirement.
    for (const auto split : {false, true}) {
      core.reset(top);
      data.fill(std::byte{});
      auto registers = core.registers();
      registers.values[static_cast<std::size_t>(Register::p0)] = destination;
      registers.values[static_cast<std::size_t>(Register::lb0)] = test.bottoms[0];
      registers.values[static_cast<std::size_t>(Register::lt0)] = top;
      registers.values[static_cast<std::size_t>(Register::lc0)] = test.counts[0];
      registers.values[static_cast<std::size_t>(Register::lb1)] = test.bottoms[1];
      registers.values[static_cast<std::size_t>(Register::lt1)] = inner;
      registers.values[static_cast<std::size_t>(Register::lc1)] = test.counts[1];
      core.set_registers(registers);
      if (split && (core.run_until(2).progress.instructions != 2 || core.registers().pc != bottom ||
                    data.front() != std::byte{})) {
        return false;
      }
      static_cast<void>(core.run(split ? 1 : 3));
      const auto &result = core.registers();
      if (core.progress() != blackfin::Progress{.instructions = 3, .cycles = 3} ||
          result.pc != test.next || reg(result, Register::lc0) != test.remaining[0] ||
          reg(result, Register::lc1) != test.remaining[1] || data.front() != std::byte{2}) {
        return false;
      }
    }
  }
  return true;
}

bool admitted_loop_progress() {
  // GNU as 2.42, -mcpu=bf531, section .text.loop_grant in cycles.s.
  constexpr auto loop = std::to_array<std::uint8_t>(
      {0xa2, 0xe0, 0x04, 0x00, 0x08, 0x64, 0x09, 0x90, 0x8a, 0x50, 0x00, 0x00});
  constexpr auto data_address = 0x8000U;
  constexpr auto load_address = loop_grant_entry + 6U;
  constexpr auto mapped_words = 4U;
  constexpr auto word_bytes = sizeof(std::uint32_t);

  const std::array spans{
      blackfin::CodeSpan{.address = loop_grant_entry, .bytes = std::as_bytes(std::span(loop))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "loop-grant", .variants = variants});
  if (!image) { return false; }

  std::array<std::byte, mapped_words * word_bytes> data{};
  for (std::size_t i = 0; i < data.size(); i += word_bytes) { data[i] = std::byte{1}; }
  const std::array memory{blackfin::Ram{.first = data_address, .bytes = data}};
  blackfin::Core core(blackfin::Memory::fixed_mapped(memory));
  core.install(*image, 0);
  const auto start = [&](unsigned turns) {
    core.reset(loop_grant_entry);
    auto registers = core.registers();
    registers.values[static_cast<std::size_t>(Register::p0)] = turns;
    registers.values[static_cast<std::size_t>(Register::p1)] = data_address;
    core.set_registers(registers);
  };

  start(mapped_words);
  if (core.run(64).execution != ExecutionState::transfer ||
      core.progress() != blackfin::Progress{.instructions = 14, .cycles = 14} ||
      reg(core.registers(), Register::r2) != mapped_words ||
      reg(core.registers(), Register::lc0) != 0) {
    return false;
  }

  start(7);
  const auto bounded = core.run_until(8);
  if (bounded.execution != ExecutionState::yielded ||
      bounded.progress != blackfin::Progress{.instructions = 8, .cycles = 8} ||
      core.registers().pc != load_address || reg(core.registers(), Register::lc0) != 5 ||
      reg(core.registers(), Register::r0) != 3 || reg(core.registers(), Register::r2) != 2) {
    return false;
  }

  // The next grant completes another turn, then the ordinary load reports the fault.
  const auto fault = core.run(64);
  const auto registers = core.registers();
  return fault.execution == ExecutionState::fault &&
         fault.fault ==
             blackfin::Fault{.reason = blackfin::FaultReason::memory, .address = load_address} &&
         core.progress() == blackfin::Progress{.instructions = 14, .cycles = 14} &&
         registers.pc == load_address && reg(registers, Register::lc0) == 3 &&
         reg(registers, Register::r0) == 5 && reg(registers, Register::r2) == mapped_words &&
         reg(registers, Register::p1) == data_address + data.size();
}

bool admitted_conditional_loop(bool predict_taken, bool cycle_counter) {
  // From .text.conditional_loop_grant in cycles.s.
  auto code =
      std::to_array<std::uint8_t>({0xa2, 0xe0, 0x07, 0x00, 0x08, 0x64, 0x96, 0x31, 0x9f, 0x31,
                                   0x09, 0x90, 0x18, 0x0c, 0x02, 0x18, 0x00, 0x00, 0x00, 0x00});
  if (predict_taken) { code[15] |= 0x04U; }
  constexpr auto entry = 0x1e00U;
  constexpr auto data_address = 0x8000U;
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(code))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image =
      blackfin::Core::compile({.identity = "conditional-loop-grant", .variants = variants});
  if (!image) { return false; }

  std::array<std::byte, 32> data{};
  constexpr auto word_bytes = sizeof(std::uint32_t);
  for (std::size_t offset = 0; offset < data.size(); offset += word_bytes) {
    data[offset] = static_cast<std::byte>(offset / word_bytes + 1U);
  }

  struct Scenario {
    std::uint32_t turns;
    std::size_t words;
    bool alias_counter{};
  };

  constexpr std::array cases{Scenario{2, 8}, Scenario{8, 8}, Scenario{8, 2}, Scenario{8, 1, true}};
  for (const auto scenario : cases) {
    std::array<blackfin::Ram, 1> grouped_window{};
    std::array<blackfin::Ram, 1> stepped_window{};
    blackfin::Core grouped;
    blackfin::Core stepped;
    const auto backing = [&](blackfin::Core &core) {
      if (!scenario.alias_counter) { return std::span(data).first(scenario.words * word_bytes); }
      auto &values = const_cast<Registers &>(core.state().registers).values;
      return std::span<std::byte>(std::as_writable_bytes(
          std::span(&values[static_cast<std::size_t>(Register::cycles)], 1)));
    };
    grouped_window.front() = {.first = data_address, .bytes = backing(grouped)};
    stepped_window.front() = {.first = data_address, .bytes = backing(stepped)};
    grouped.set_memory(blackfin::Memory::fixed_mapped(grouped_window));
    stepped.set_memory(blackfin::Memory::fixed_mapped(stepped_window));
    grouped.install(*image, 0);
    stepped.install(*image, 0);
    Registers initial{.pc = entry};
    initial.values[static_cast<std::size_t>(Register::p0)] = scenario.turns;
    initial.values[static_cast<std::size_t>(Register::p1)] = data_address;
    if (cycle_counter) {
      initial.values[static_cast<std::size_t>(Register::syscfg)] |= 2U;
      initial.values[static_cast<std::size_t>(Register::cycles)] = 0xfffffff8U;
    }
    constexpr auto last_deadline = 40U;
    for (unsigned deadline = 1; deadline <= last_deadline; ++deadline) {
      grouped.reset(entry);
      stepped.reset(entry);
      grouped.set_registers(initial);
      stepped.set_registers(initial);
      while (stepped.progress().cycles < deadline) {
        if (stepped.run(1).execution != ExecutionState::yielded) { break; }
      }
      static_cast<void>(grouped.run_until(deadline));
      if (grouped.state() != stepped.state()) { return false; }
    }
    const auto turns = std::min(scenario.turns, 3U);
    if (reg(grouped.registers(), Register::r0) !=
            std::min(turns, static_cast<unsigned>(scenario.words + 1U)) ||
        (grouped.state().execution == ExecutionState::fault) != (scenario.words < turns)) {
      return false;
    }
  }
  return true;
}

bool check_mac_reduction_limits(blackfin::Core &grouped,
                                blackfin::Core &exact,
                                const Registers &initial,
                                std::array<unsigned, 2> &reads,
                                unsigned turns) {
  constexpr auto vector_cycles = 16U * 3U;
  const auto finish_cycles = 1U + (turns * 3U) + 1U;
  for (const auto limit : {vector_cycles,
                           vector_cycles + 1U,
                           vector_cycles + 2U,
                           (2U * vector_cycles) + 2U,
                           finish_cycles + 1U}) {
    reads = {};
    grouped.reset(initial.pc);
    exact.reset(initial.pc);
    grouped.set_registers(initial);
    exact.set_registers(initial);
    blackfin::RunResult reference{};
    while (exact.progress().cycles < limit) {
      reference = exact.run(1);
      if (reference.execution != ExecutionState::yielded) { break; }
    }
    const auto result = grouped.run_until(limit);
    if (grouped.state() != exact.state() || result.fault != reference.fault ||
        reads[0] != reads[1]) {
      return false;
    }
  }
  return true;
}

bool admitted_mac_reduction(bool paged) {
  // GNU as 2.42, -mcpu=bf531, section .text.mac_reduction in cycles.s.
  constexpr auto code = std::to_array<std::uint8_t>(
      {0xa2, 0xe0, 0x04, 0x20, 0x80, 0x90, 0x09, 0x90, 0x03, 0xc1, 0x01, 0x0a, 0x16, 0x31});
  const std::array spans{
      blackfin::CodeSpan{.address = mac_reduction_entry, .bytes = std::as_bytes(std::span(code))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "mac-reduction", .variants = variants},
                                             {.stop_before = std::nullopt,
                                              .use_ram_page_table = paged});
  if (!image) { return false; }

  constexpr auto data_address = 0x8000U;
  constexpr auto word = static_cast<unsigned>(sizeof(std::uint32_t));
  constexpr auto window_words = 64U;
  constexpr auto descending_word = window_words - 1U;
  constexpr auto split_word = window_words / 2U;
  constexpr auto crossing_word = split_word + 8U;
  constexpr auto turns = 34U;
  constexpr auto watch_word = 7U;
  constexpr auto overflow_bit = 1U << 16;
  constexpr auto sticky_bit = 1U << 17;
  constexpr auto max_accumulator_extension = 0x7fU;
  constexpr auto max_accumulator_word = 0xffffffffU;
  constexpr auto sample_sign = 0x80008000U;
  constexpr auto sample_mask = 0x7fff7fffU;
  std::array<std::uint32_t, window_words> data{};
  for (std::uint32_t i = 0; i < window_words; ++i) {
    data[i] = sample_sign ^ ((i * sample_mask) & sample_mask);
  }
  const auto bytes = std::as_writable_bytes(std::span(data));
  const auto observe = [](void *count, std::uint32_t, blackfin::MemoryWidth) noexcept {
    ++*static_cast<unsigned *>(count);
  };
  constexpr auto watched_address = data_address + (watch_word * word);
  const blackfin::MappedRange watch{.first = watched_address, .end = watched_address + word};
  enum class Case : std::uint8_t { direct, observed, overflow, crossing, fault };
  for (const auto test :
       {Case::direct, Case::observed, Case::overflow, Case::crossing, Case::fault}) {
    constexpr auto split = split_word * word;
    const std::array memory{
        blackfin::Ram{.first = data_address,
                      .bytes = test == Case::crossing ? bytes.first(split) : bytes,
                      .access_range = test == Case::observed ? &watch : nullptr},
        blackfin::Ram{.first = data_address + split,
                      .bytes = test == Case::crossing ? bytes.subspan(split) : bytes.last(0)}};
    const auto regions = std::span(memory).first(test == Case::crossing ? 2U : 1U);
    std::array<unsigned, 2> reads{};
    const blackfin::Io grouped_io{.owner = reads.data(), .before_mapped_access = observe};
    const blackfin::Io exact_io{.owner = &reads[1], .before_mapped_access = observe};
    blackfin::Core grouped(blackfin::Memory::fixed_mapped(regions), &grouped_io);
    blackfin::Core exact(blackfin::Memory::fixed_mapped(regions), &exact_io);
    grouped.install(*image, 0);
    exact.install(*image, 0);
    grouped.reset(mac_reduction_entry);
    auto registers = grouped.registers();
    const auto set = [&](Register name, std::uint32_t value) {
      registers.values[static_cast<std::size_t>(name)] = value;
    };
    const auto first = test == Case::crossing ? crossing_word : descending_word;
    const auto second = test == Case::fault ? descending_word : 0U;
    set(Register::p0, data_address + (first * word));
    set(Register::p1, data_address + (second * word));
    set(Register::p2, turns);
    set(Register::astat, overflow_bit | sticky_bit);
    if (test == Case::overflow) {
      set(Register::a0x, max_accumulator_extension);
      set(Register::a0w, max_accumulator_word);
    }
    if (!check_mac_reduction_limits(grouped, exact, registers, reads, turns)) { return false; }
  }
  return true;
}

bool guarded_loop_edge() {
  // GNU as 2.42, -mcpu=bf531, from .text.loop_edge in cycles.s.
  constexpr auto loop0_code =
      std::to_array<std::uint8_t>({0xa2, 0xe0, 0x04, 0x10, 0x08, 0x64, 0x11, 0x64, 0x01, 0x93});
  auto code = loop0_code;
  constexpr auto store_address = 0x8000U;
  constexpr auto top = entry + 4U;
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(code))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  // Toggle the loop selector in the LSETUP prefix. Both predictions
  // must handle all live register combinations after a resume.
  constexpr auto loop_select = 0x10U;
  code[0] ^= loop_select;
  const auto loop1 = blackfin::Core::compile({.identity = "loop-edge-1", .variants = variants});
  if (!loop1 || !resumed_loop_bottom(*loop1)) { return false; }
  code = loop0_code;
  const auto image = blackfin::Core::compile({.identity = "loop-edge", .variants = variants});
  if (!image || !resumed_loop_bottom(*image)) { return false; }

  std::array<std::byte, 4> data{};
  const std::array memory{blackfin::Ram{.first = store_address, .bytes = data}};
  blackfin::Core core(blackfin::Memory::fixed_mapped(memory));
  core.install(*image, 0);
  for (const auto target : {top, top + 2U}) {
    core.reset(entry);
    data.fill(std::byte{});
    auto registers = core.registers();
    registers.values[static_cast<std::size_t>(Register::p0)] = store_address;
    registers.values[static_cast<std::size_t>(Register::p1)] = 3;
    core.set_registers(registers);
    if (core.run(1).progress.instructions != 1) { return false; }
    registers = core.registers();
    if (reg(registers, Register::lt0) != top) { return false; }
    // Resuming after LSETUP can replace the predicted edge with an interior PC.
    registers.values[static_cast<std::size_t>(Register::lt0)] = target;
    core.set_registers(registers);
    const auto run = core.run(16);
    const auto visits = target == top ? 3U : 1U;
    if (run.execution != ExecutionState::transfer || run.progress.instructions != 6U + visits ||
        core.registers().pc != entry + code.size() ||
        reg(core.registers(), Register::r0) != visits ||
        reg(core.registers(), Register::lc0) != 0 || data.front() != std::byte{6}) {
      return false;
    }
  }
  return true;
}

bool local_jump_boundaries() {
  constexpr auto start = 0x1c00U;
  constexpr auto single_jump = [](const auto &bytes) {
    const std::array spans{
        blackfin::CodeSpan{.address = start, .bytes = std::as_bytes(std::span(bytes))}};
    const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
    const auto image = blackfin::Core::compile(
        {.identity = "jump-boundary", .variants = variants},
        {.selection = blackfin::CodeSelection::extended_blocks, .stop_before = std::nullopt});
    return image && image->prepared_span_size({.variant = 0, .address = start}) == 2;
  };
  // Keep the span bounded when a jump splits a long instruction, skips
  // two instructions or lands on a truncated instruction.
  constexpr auto load_prefix = local_jump_code[9];
  auto split = local_jump_code;
  split[3] = load_prefix;
  auto two = local_jump_code;
  two[0] = 3;
  auto truncated = local_jump_code;
  truncated[5] = load_prefix;
  return single_jump(split) && single_jump(two) && single_jump(std::span(truncated).first<6>());
}

bool local_jumps() {
  constexpr auto expected_cycles = 17U;
  using blackfin::CodeSelection;
  constexpr auto start = 0x1c00U;
  constexpr auto first_join = start + 4U;
  constexpr auto second_join = start + 12U;
  constexpr auto exit = 0x1d00U;
  const std::array spans{
      blackfin::CodeSpan{.address = start, .bytes = std::as_bytes(std::span(local_jump_code))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const blackfin::CodeImage fixture{.identity = "local-jumps", .variants = variants};
  constexpr auto extended = CodeSelection::extended_blocks;
  constexpr blackfin::CompileOptions options{.selection = CodeSelection::complete_spans,
                                             .stop_before = std::nullopt,
                                             .retain_artifact = true};
  const auto image = blackfin::Core::compile(fixture, options);
  if (!image) { return false; }
  const auto loaded = blackfin::Core::load(fixture, options, image->artifact());
  const auto basic = blackfin::Core::compile(
      fixture, {.selection = CodeSelection::basic_blocks, .stop_before = std::nullopt});
  const auto stopped =
      blackfin::Core::compile(fixture, {.selection = extended, .stop_before = first_join});
  const auto limited = blackfin::Core::compile(
      fixture, {.selection = extended, .block_instruction_limit = 2, .stop_before = std::nullopt});
  if (!loaded || !basic || !stopped || !limited) { return false; }
  blackfin::Core core;
  for (const auto *bounded : {&*basic, &*limited, &*stopped}) {
    core.install(*bounded, 0);
    core.reset(start);
    if (core.run(8).execution != ExecutionState::transfer || core.registers().pc != first_join ||
        core.progress() != blackfin::Progress{.instructions = 1, .cycles = 5}) {
      return false;
    }
  }
  for (const auto *full : {&*image, &*loaded}) {
    core.install(*full, 0);
    core.reset(start);
    auto regs = core.registers();
    regs.values[static_cast<std::size_t>(Register::p1)] = exit;
    core.set_registers(regs);
    if (core.run_until(5).execution != ExecutionState::yielded ||
        core.registers().pc != first_join || core.run(2).execution != ExecutionState::yielded ||
        core.registers().pc != second_join || core.run(8).execution != ExecutionState::transfer ||
        core.registers().pc != exit ||
        core.progress() != blackfin::Progress{.instructions = 5, .cycles = expected_cycles} ||
        reg(core.registers(), Register::r0) != 0 || reg(core.registers(), Register::r1) != 3 ||
        reg(core.registers(), Register::r2) != 0 || reg(core.registers(), Register::r3) != 1) {
      return false;
    }
  }
  return true;
}

constexpr auto indirect_entry = 0x1c00U;
constexpr auto indirect_stride = 6U;
constexpr auto indirect_target = 0x2000U;

bool check_indirect(blackfin::Core &stepped,
                    blackfin::Core &grouped,
                    std::uint32_t pc,
                    std::uint32_t target,
                    std::uint32_t count) {
  const auto branch = pc + 4;
  grouped.reset(pc);
  auto registers = grouped.registers();
  registers.values[static_cast<std::size_t>(Register::r0)] =
      pc == indirect_entry + indirect_stride ? target - branch : target;
  registers.values[static_cast<std::size_t>(Register::rets)] = target;
  registers.values[static_cast<std::size_t>(Register::lt0)] = pc;
  registers.values[static_cast<std::size_t>(Register::lb0)] = branch;
  registers.values[static_cast<std::size_t>(Register::lc0)] = count;
  grouped.set_registers(registers);
  const auto initial = grouped.save();
  for (std::uint64_t limit = 1; limit <= 8; ++limit) {
    stepped.restore(initial);
    grouped.restore(initial);
    while (stepped.progress().cycles < limit) {
      if (stepped.run(1).execution != ExecutionState::yielded) { break; }
    }
    static_cast<void>(grouped.run_until(limit));
    if (grouped.state() != stepped.state()) { return false; }
  }
  const auto state = grouped.state();
  if (target != indirect_target) {
    return state.execution == ExecutionState::fault &&
           state.fault == blackfin::Fault{.reason = blackfin::FaultReason::misaligned_target,
                                          .address = branch} &&
           state.progress.instructions == 2 && state.progress.cycles == 2 &&
           reg(state.registers, Register::rets) == target &&
           reg(state.registers, Register::lc0) == count;
  }
  const auto fallthrough = count == 0 ? pc + indirect_stride : pc;
  const auto link = pc == indirect_entry ? fallthrough : target;
  return state.execution == ExecutionState::transfer && state.registers.pc == target &&
         state.progress.instructions == 3 && state.progress.cycles == 7 &&
         reg(state.registers, Register::rets) == link &&
         reg(state.registers, Register::lc0) == count / 2;
}

bool indirect_transfers() {
  // GNU as 2.42, -mcpu=bf531, section .text.indirect in cycles.s.
  constexpr auto instructions = std::to_array<std::uint8_t>({
      0x00,
      0x32,
      0x09,
      0x64,
      0x60,
      0x00, // CALL (P0)
      0x00,
      0x32,
      0x09,
      0x64,
      0x80,
      0x00, // JUMP (PC + P0)
      0x08,
      0x64,
      0x09,
      0x64,
      0x10,
      0x00, // RTS
  });
  const std::array spans{blackfin::CodeSpan{.address = indirect_entry,
                                            .bytes = std::as_bytes(std::span(instructions))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "indirect", .variants = variants});
  if (!image) { return false; }
  blackfin::Core stepped;
  blackfin::Core grouped;
  stepped.install(*image, 0);
  grouped.install(*image, 0);
  for (auto pc = indirect_entry; pc < indirect_entry + instructions.size(); pc += indirect_stride) {
    for (const auto target : {indirect_target, indirect_target + 1}) {
      for (const auto count : {0U, 2U}) {
        if (!check_indirect(stepped, grouped, pc, target, count)) { return false; }
      }
    }
  }
  return true;
}

bool forward_targets() {
  constexpr auto far_entry = 0x1500U;
  constexpr auto overlap_entry = 0x1600U;
  constexpr auto join = far_entry + 10U;
  constexpr auto overlap = overlap_entry + 8U;
  constexpr auto exit = 0x1700U;
  constexpr auto one_short = 5U;
  constexpr auto selection = blackfin::CodeSelection::extended_blocks;
  const std::array spans{
      blackfin::CodeSpan{.address = far_entry, .bytes = std::as_bytes(std::span(far_target_code))},
      blackfin::CodeSpan{.address = overlap_entry,
                         .bytes = std::as_bytes(std::span(overlapping_target_code))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const blackfin::CodeImage fixture{.identity = "forward-targets", .variants = variants};
  const auto image =
      blackfin::Core::compile(fixture, {.selection = selection, .stop_before = std::nullopt});
  const auto limited = blackfin::Core::compile(
      fixture,
      {.selection = selection, .block_instruction_limit = one_short, .stop_before = std::nullopt});
  const auto stopped =
      blackfin::Core::compile(fixture, {.selection = selection, .stop_before = join});
  if (!image || !limited || !stopped) { return false; }
  blackfin::Core core;
  const auto start = [&](const blackfin::NativeImage &prepared, std::uint32_t address) {
    core.install(prepared, 0);
    core.reset(address);
    auto registers = core.registers();
    registers.values[static_cast<std::size_t>(Register::p1)] = exit;
    core.set_registers(registers);
  };
  start(*image, far_entry);
  if (core.run(8).execution != ExecutionState::transfer || core.registers().pc != exit ||
      core.progress().instructions != 4 || reg(core.registers(), Register::r1) != 3) {
    return false;
  }
  for (const auto *bounded : {&*limited, &*stopped}) {
    start(*bounded, far_entry);
    if (core.run(8).execution != ExecutionState::transfer || core.registers().pc != join ||
        core.progress().instructions != 2 || reg(core.registers(), Register::r1) != 0) {
      return false;
    }
  }
  start(*image, overlap_entry);
  return core.run(8).execution == ExecutionState::transfer && core.registers().pc == overlap &&
         core.progress().instructions == 2 && reg(core.registers(), Register::r1) == 0;
}

}

int main() {
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(code))},
      blackfin::CodeSpan{.address = timing_entry, .bytes = std::as_bytes(std::span(timing_code))},
      blackfin::CodeSpan{.address = register_run_entry,
                         .bytes = std::as_bytes(std::span(register_run_code))},
      blackfin::CodeSpan{.address = guarded_conditional_entry,
                         .bytes = std::as_bytes(std::span(guarded_conditional_code))},
      blackfin::CodeSpan{.address = guarded_dsp_entry,
                         .bytes = std::as_bytes(std::span(guarded_dsp_code))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "cycle-counter", .variants = variants});
  if (!image || !read_counter(*image) || !nominal_timing(*image) ||
      !cycle_deadlines(*image, entry) || !cycle_deadlines(*image, timing_entry) ||
      !cycle_deadlines(*image, register_run_entry) || !register_run_boundaries(*image) ||
      !counter_resume(*image) || !conditional_join(*image) || !extended_timing() ||
      !cycle_deadlines(*image, guarded_dsp_entry, signed_halfword_max) ||
      !guarded_dsp_loop(*image) || !guarded_call() || !guarded_direct_branches() ||
      !store_pair_boundaries() || !guarded_loop_edge() || !admitted_loop_progress() ||
      !admitted_conditional_loop(false, false) || !admitted_conditional_loop(true, false) ||
      !admitted_conditional_loop(false, true) || !admitted_conditional_loop(true, true) ||
      !admitted_mac_reduction(false) || !admitted_mac_reduction(true) || !local_jump_boundaries() ||
      !local_jumps() || !indirect_transfers() || !forward_targets()) {
    std::cerr << "Blackfin cycle-counter test failed\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}

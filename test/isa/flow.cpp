// SPDX-License-Identifier: GPL-3.0-only
#include "jit/llvm/prepare.hpp"
#include "runtime.hpp"

#include <array>
#include <blackfin/core.hpp>
#include <blackfin/memory.hpp>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <span>

namespace {

using blackfin::BusOperation;
using blackfin::Register;
using blackfin::State;
using blackfin::Stop;

constexpr std::uint32_t entry = 0x1000;
constexpr std::uint32_t memory = 0x8000;
constexpr std::uint32_t payload = 0x2468ace0;
// GNU as 2.42, -mcpu=bf531, from flow.s.
constexpr auto fixture = std::to_array<std::uint8_t>(
    {0x21, 0x68, 0xe2, 0xe0, 0x05, 0x10, 0x12, 0x68, 0xb2, 0xe0, 0x02, 0x20, 0x00, 0xe3,
     0x04, 0x00, 0x00, 0xe2, 0x04, 0x00, 0x00, 0x92, 0x10, 0x00, 0xc0, 0x92, 0x42, 0x93});
constexpr std::size_t loop_bottom_offset = 12;
constexpr std::size_t store_offset = 20;
constexpr std::size_t return_offset = 22;

struct Write {
  std::uint32_t address;
  std::uint32_t value;
  bool operator==(const Write &) const = default;
};

constexpr std::array expected{Write{.address = memory, .value = payload},
                              Write{.address = memory + 4, .value = payload},
                              Write{.address = memory + 8, .value = payload},
                              Write{.address = memory + 12, .value = payload},
                              Write{.address = memory + 16, .value = memory + 16},
                              Write{.address = memory + 12, .value = 2}};

struct Recorder {
  std::array<Write, expected.size()> writes{};
  std::size_t count{};
  std::size_t limit{writes.size()};

  static bool access(void *context,
                     BusOperation operation,
                     std::uint32_t address,
                     std::uint32_t value) noexcept {
    auto &recorder = *static_cast<Recorder *>(context);
    if (operation != BusOperation::write_word || recorder.count >= recorder.limit) { return false; }
    recorder.writes[recorder.count++] = {.address = address, .value = value};
    return true;
  }
};

std::uint32_t &reg(State &state, Register name) noexcept {
  return state.registers.values[static_cast<std::size_t>(name)];
}

bool check_nested_loops() {
  const auto code = std::as_bytes(std::span(fixture));
  auto block = blackfin::PreparedBlock::prepare(entry, code);
  if (!block) { return false; }
  State state{.registers = {.pc = entry}};
  reg(state, Register::p0) = memory;
  reg(state, Register::r0) = payload;
  Recorder recorder;
  const blackfin::Bus bus{.context = &recorder, .access = Recorder::access};
  return block->run(state, bus) == Stop::completed && state.registers.pc == entry + code.size() &&
         recorder.writes == expected && recorder.count == expected.size() &&
         reg(state, Register::p0) == expected.back().address && reg(state, Register::lc0) == 0 &&
         reg(state, Register::lc1) == 0 &&
         reg(state, Register::lb0) == entry + loop_bottom_offset &&
         reg(state, Register::lb1) == entry + loop_bottom_offset &&
         reg(state, Register::rets) == entry + loop_bottom_offset + 4;
}

bool check_rejected_loop_store() {
  const auto code = std::as_bytes(std::span(fixture)).subspan(store_offset, 2);
  auto block = blackfin::PreparedBlock::prepare(entry, code);
  if (!block) { return false; }
  State state{.registers = {.pc = entry}};
  reg(state, Register::p0) = memory;
  reg(state, Register::r0) = payload;
  reg(state, Register::lc0) = 3;
  reg(state, Register::lb0) = entry;
  reg(state, Register::lt0) = entry;
  Recorder recorder{.limit = 1};
  const blackfin::Bus bus{.context = &recorder, .access = Recorder::access};
  return block->run(state, bus) == Stop::bus_fault && state.registers.pc == entry &&
         recorder.count == 1 && recorder.writes[0] == expected[0] &&
         reg(state, Register::p0) == memory + 4 && reg(state, Register::lc0) == 2;
}

bool check_return_exit() {
  const auto code = std::as_bytes(std::span(fixture)).subspan(return_offset, 2);
  auto block = blackfin::PreparedBlock::prepare(entry, code);
  if (!block) { return false; }
  State state{.registers = {.pc = entry}};
  reg(state, Register::rets) = memory | 1;
  if (block->run(state) != Stop::misaligned_target || state.registers.pc != entry) { return false; }
  reg(state, Register::rets) = memory;
  return block->run(state) == Stop::completed && state.registers.pc == memory;
}

bool check_linked_branch_cycle_boundary() {
  // GNU as 2.42, -mcpu=bf531, from the .linked section of flow.s.
  constexpr auto code = std::to_array<std::uint8_t>({0x08,
                                                     0x60,
                                                     0x08,
                                                     0x0c,
                                                     0x03,
                                                     0x1c,
                                                     0x09,
                                                     0x60,
                                                     0x12,
                                                     0x60,
                                                     0x1b,
                                                     0x60,
                                                     0x24,
                                                     0x60,
                                                     0x2d,
                                                     0x60,
                                                     0x20,
                                                     0x00});
  constexpr auto fallthrough = entry + 6;
  constexpr auto middle = entry + 10;
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(code))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "linked-branch", .variants = variants});
  if (!image) { return false; }
  blackfin::Core core;
  core.install(*image, 0);
  core.reset(entry);
  const auto stopped = core.run_until(3);
  if (stopped.execution != blackfin::ExecutionState::yielded ||
      stopped.progress != blackfin::Progress{.instructions = 3, .cycles = 7} ||
      core.state().registers.pc != middle) {
    return false;
  }
  const auto partial = core.run_until(9);
  auto state = core.state();
  if (partial.execution != blackfin::ExecutionState::yielded ||
      partial.progress != blackfin::Progress{.instructions = 2, .cycles = 2} ||
      state.registers.pc != middle + 4 || reg(state, Register::r1) != 0 ||
      reg(state, Register::r2) != 0 || reg(state, Register::r3) != 3 ||
      reg(state, Register::r4) != 4 || reg(state, Register::r5) != 0) {
    return false;
  }
  if (core.run(2).execution != blackfin::ExecutionState::waiting) { return false; }

  core.reset(entry + 2);
  const auto skipped = core.run_until(2);
  if (skipped.execution != blackfin::ExecutionState::yielded ||
      skipped.progress != blackfin::Progress{.instructions = 2, .cycles = 10} ||
      core.state().registers.pc != fallthrough) {
    return false;
  }
  const auto completed = core.run(6);
  state = core.state();
  return completed.execution == blackfin::ExecutionState::waiting &&
         completed.progress == blackfin::Progress{.instructions = 6, .cycles = 6} &&
         reg(state, Register::r1) == 1 && reg(state, Register::r2) == 2 &&
         reg(state, Register::r5) == 5;
}

bool check_counted_loop() {
  // The three-instruction loop from .counted in flow.s has a register-only
  // bottom. Its fourth add must execute only once, after both loops finish.
  constexpr auto code = std::to_array<std::uint8_t>(
      {0x82, 0xe0, 0x04, 0x00, 0x08, 0x64, 0x09, 0x64, 0x0a, 0x64, 0x0b, 0x64});
  constexpr auto top = entry + 4;
  constexpr auto bottom = entry + 8;
  const auto bytes = std::as_bytes(std::span(code));
  const std::array spans{blackfin::CodeSpan{.address = entry, .bytes = bytes}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "counted-loop", .variants = variants});
  constexpr auto split = 6U;
  const std::array adjacent{
      blackfin::CodeSpan{.address = entry, .bytes = bytes.first(split)},
      blackfin::CodeSpan{.address = entry + split, .bytes = bytes.subspan(split)}};
  const std::array split_variants{blackfin::CodeVariant{.id = 0, .spans = adjacent}};
  const auto linked = blackfin::Core::compile(
      {.identity = "counted-loop-split", .variants = split_variants},
      {.stop_before = std::nullopt, .link_spans = true});
  if (!image || !linked || linked->prepared_span_size({.variant = 0, .address = entry}) != split ||
      linked->prepared_span_size({.variant = 0, .address = entry + split}) != code.size() - split) {
    return false;
  }
  blackfin::Core core;
  core.install(*linked, 0);
  core.reset(entry);
  auto state = core.state();
  reg(state, Register::lc0) = 2;
  reg(state, Register::lc1) = 2;
  reg(state, Register::lt1) = top + 2;
  reg(state, Register::lb1) = bottom;
  // Compare every instruction budget with single stepping across the two
  // loop backs, including the jump into the middle of the grouped run.
  constexpr auto total = 10U;
  blackfin::Core stepped;
  stepped.install(*image, 0);
  stepped.reset(entry);
  stepped.set_registers(state.registers);
  for (unsigned count = 1; count <= total; ++count) {
    core.reset(entry);
    core.set_registers(state.registers);
    if (stepped.run(1).progress.instructions != 1 ||
        core.run(count).progress.instructions != count || core.state() != stepped.state()) {
      return false;
    }
  }
  state = core.state();
  if (state.registers.pc != entry + code.size() || reg(state, Register::r0) != 2 ||
      reg(state, Register::r1) != 3 || reg(state, Register::r2) != 3 ||
      reg(state, Register::r3) != 1 || reg(state, Register::lc0) != 0 ||
      reg(state, Register::lc1) != 0) {
    return false;
  }

  // Resume at the bottom with the loop top changed outside this block.
  state.registers.pc = bottom;
  reg(state, Register::lt0) = memory;
  reg(state, Register::lc0) = 2;
  core.set_registers(state.registers);
  const auto resumed = core.run(2);
  state = core.state();
  if (resumed.progress.instructions != 1 || state.registers.pc != memory ||
      reg(state, Register::lc0) != 1 || reg(state, Register::r2) != 4 ||
      reg(state, Register::r3) != 1) {
    return false;
  }
  State long_loop{.registers = {.pc = entry}};
  reg(long_loop, Register::lc0) = 40;
  for (const auto deadline : {14U, 65U, 90U, 122U}) {
    core.reset(entry);
    stepped.reset(entry);
    core.set_registers(long_loop.registers);
    stepped.set_registers(long_loop.registers);
    if (core.run_until(deadline).progress != stepped.run_until(deadline).progress ||
        core.state() != stepped.state()) {
      return false;
    }
  }
  return true;
}

bool check_disabled_loop() {
  constexpr auto code =
      std::to_array<std::uint8_t>({0x08, 0x3c, 0x89, 0x31, 0x82, 0xe0, 0x02, 0x00, 0x00, 0x92});
  auto block = blackfin::PreparedBlock::prepare(entry, std::as_bytes(std::span(code)));
  if (!block) { return false; }
  State state{.registers = {.pc = entry}};
  reg(state, Register::p0) = memory;
  reg(state, Register::r0) = memory | 1;
  Recorder recorder;
  const blackfin::Bus bus{.context = &recorder, .access = Recorder::access};
  return block->run(state, bus) == Stop::completed && state.registers.pc == entry + code.size() &&
         recorder.count == 1 && reg(state, Register::r1) == memory &&
         reg(state, Register::lc0) == 0 && reg(state, Register::lt0) == entry + 8;
}

// GNU as 2.42, -mcpu=bf531, from .text.pc_relative in flow.s. The final NOP
// is outside the prepared code so the native runner reports its destination.
constexpr auto relative_code =
    std::to_array<std::uint8_t>({0x40, 0x68, 0x70, 0x00, 0x51, 0x68, 0x81, 0x00, 0x07, 0x20, 0x08,
                                 0x64, 0x10, 0x00, 0xf8, 0x63, 0xb2, 0x6b, 0x82, 0x00, 0xf0, 0x63});

bool check_pc_relative_register_branches() {
  constexpr const auto &code = relative_code;
  constexpr auto call_pc = entry + 2;
  constexpr auto expected_cycles = 29U;
  constexpr auto subroutine_pc = entry + 10;
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(code))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image =
      blackfin::Core::compile({.identity = "relative-register", .variants = variants});
  if (!image) { return false; }

  blackfin::Core core(blackfin::Memory::external());
  core.reset(entry);
  core.install(*image, 0);
  const auto complete = core.run(16);
  auto state = core.state();
  if (complete.execution != blackfin::ExecutionState::transfer ||
      complete.progress != blackfin::Progress{.instructions = 9, .cycles = expected_cycles} ||
      state.registers.pc != entry + code.size() || reg(state, Register::r0) != 1 ||
      reg(state, Register::rets) != entry + 4) {
    return false;
  }

  core.reset(call_pc);
  state = core.state();
  reg(state, Register::p0) = 8;
  reg(state, Register::lb0) = call_pc;
  reg(state, Register::lt0) = entry;
  reg(state, Register::lc0) = 2;
  core.set_registers(state.registers);
  const auto loop_call = core.run(1);
  state = core.state();
  if (loop_call.progress != blackfin::Progress{.instructions = 1, .cycles = 5} ||
      state.registers.pc != subroutine_pc || reg(state, Register::rets) != entry ||
      reg(state, Register::lc0) != 1) {
    return false;
  }

  core.reset(call_pc);
  state = core.state();
  reg(state, Register::p0) = 1;
  reg(state, Register::rets) = memory;
  core.set_registers(state.registers);
  const auto misaligned = core.run(1);
  state = core.state();
  return misaligned.execution == blackfin::ExecutionState::fault &&
         misaligned.progress == blackfin::Progress{} &&
         misaligned.fault == blackfin::Fault{.reason = blackfin::FaultReason::misaligned_target,
                                             .address = call_pc} &&
         state.registers.pc == call_pc && reg(state, Register::rets) == memory;
}

bool check_linked_spans() {
  const auto code = std::as_bytes(std::span(relative_code));
  const std::array spans{blackfin::CodeSpan{.address = entry + 16, .bytes = code.subspan(16, 4)},
                         blackfin::CodeSpan{.address = entry, .bytes = code.first(10)},
                         blackfin::CodeSpan{.address = entry + 10, .bytes = code.subspan(10, 4)}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const blackfin::CodeImage program{.identity = "linked-spans", .variants = variants};
  const blackfin::CompileOptions options{
      .stop_before = std::nullopt, .retain_artifact = true, .link_spans = true};
  const auto linked = blackfin::Core::compile(program, options);
  const auto unlinked = blackfin::Core::compile(program);
  if (!linked || !unlinked || blackfin::Core::load(program, {}, linked->artifact())) {
    return false;
  }
  const auto loaded = blackfin::Core::load(program, options, linked->artifact());
  if (!loaded || loaded->accepts_entry({.variant = 0, .address = entry + 14}) ||
      loaded->prepared_span_size({.variant = 0, .address = entry + 10}) != 4) {
    return false;
  }

  blackfin::Core reference;
  blackfin::Core candidate;
  reference.install(*unlinked, 0);
  candidate.install(*loaded, 0);
  constexpr auto exit_cycles = 29U;
  for (unsigned cycle = 1; cycle <= exit_cycles + 1; ++cycle) {
    reference.reset(entry);
    candidate.reset(entry);
    const auto expected = reference.run_until(cycle);
    const auto actual = candidate.run_until(cycle);
    if (actual.execution != expected.execution || actual.progress != expected.progress ||
        candidate.state() != reference.state()) {
      return false;
    }
  }
  return candidate.progress() == blackfin::Progress{.instructions = 9, .cycles = exit_cycles} &&
         candidate.registers().pc == entry + code.size();
}

}

int main() try {
  if (!check_nested_loops() || !check_rejected_loop_store() || !check_return_exit() ||
      !check_counted_loop() || !check_disabled_loop() || !check_linked_branch_cycle_boundary() ||
      !check_pc_relative_register_branches() || !check_linked_spans()) {
    std::cerr << "Incorrect loop, call, return or fault behavior\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
} catch (...) { return EXIT_FAILURE; }

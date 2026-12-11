// SPDX-License-Identifier: GPL-3.0-only
#include "decode.hpp"
#include "jit/llvm/prepare.hpp"

#include <array>
#include <blackfin/core.hpp>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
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

}

int main() try {
  if (!check_nested_loops() || !check_rejected_loop_store() || !check_return_exit() ||
      !check_disabled_loop() || !check_linked_branch_cycle_boundary()) {
    std::cerr << "Incorrect loop, call, return or fault behavior\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
} catch (...) { return EXIT_FAILURE; }

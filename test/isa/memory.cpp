// SPDX-License-Identifier: GPL-3.0-only
#include "blackfin/memory.hpp"

#include "blackfin/core.hpp"
#include "jit/llvm/prepare.hpp"
#include "memory_bus.hpp"
#include "runtime.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <span>

namespace {

using blackfin::BusOperation;
using blackfin::MemoryWidth;
using blackfin::Register;
using blackfin::State;
using blackfin::Stop;

constexpr std::uint32_t entry = 0x1000;
constexpr std::uint32_t base = 0x8000;

// GNU as 2.42, -mcpu=bf531, from memory.s.
constexpr auto code = std::to_array<std::uint8_t>(
    {0x40, 0x98, 0x01, 0x94, 0x42, 0xe5, 0xff, 0xff, 0x43, 0xa0, 0xe4, 0xb9, 0x01, 0xac,
     0x09, 0x9b, 0x4a, 0xb4, 0x48, 0xbc, 0x10, 0x08, 0x06, 0x1c, 0x80, 0x0c, 0x04, 0x10,
     0xf8, 0x67, 0x91, 0x5e, 0x02, 0x20, 0x00, 0x60, 0x24, 0x00, 0x20, 0x00, 0x00, 0x60});
constexpr auto frames = std::to_array<std::uint8_t>(
    {0x00, 0xe8, 0x03, 0x00, 0xf4, 0x05, 0x06, 0x60, 0x04, 0x68, 0xb4, 0x05, 0x01, 0xe8, 0, 0});

constexpr auto pointer_modified = std::to_array<std::uint8_t>({0x28,
                                                               0x88,
                                                               0x50,
                                                               0x8c,
                                                               0x88,
                                                               0x82,
                                                               0xc8,
                                                               0x84,
                                                               0x10,
                                                               0x87,
                                                               0x40,
                                                               0x8f,
                                                               0x90,
                                                               0x81,
                                                               0xc0,
                                                               0x8b});

struct Memory {
  std::array<std::uint8_t, 0x400> bytes{};
  unsigned reads{};
  unsigned fences{};

  bool put(std::uint32_t address, unsigned size, std::uint32_t value) noexcept {
    const auto offset = address - base;
    if (offset > bytes.size() - size) { return false; }
    for (unsigned i = 0; i < size; ++i) {
      bytes[offset + i] = static_cast<std::uint8_t>(value >> (8U * i));
    }
    return true;
  }

  static bool
  write(void *context, BusOperation op, std::uint32_t address, std::uint32_t value) noexcept {
    auto &memory = *static_cast<Memory *>(context);
    switch (op) {
      case BusOperation::write_word: return memory.put(address, 4, value);
      case BusOperation::write_halfword: return memory.put(address, 2, value);
      case BusOperation::write_byte: return memory.put(address, 1, value);
      case BusOperation::system_sync: ++memory.fences; return true;
      default: return false;
    }
  }

  static bool
  read(void *context, MemoryWidth width, std::uint32_t address, std::uint32_t &value) noexcept {
    auto &memory = *static_cast<Memory *>(context);
    ++memory.reads;
    const auto size = static_cast<unsigned>(width);
    const auto offset = address - base;
    if (offset > memory.bytes.size() - size) { return false; }
    value = 0;
    for (unsigned i = 0; i < size; ++i) {
      value |= static_cast<std::uint32_t>(memory.bytes[offset + i]) << (8U * i);
    }
    return true;
  }

  blackfin::Bus bus() noexcept { return {.context = this, .access = write, .read = read}; }
};

std::uint32_t &reg(State &state, Register name) noexcept {
  return state.registers.values[static_cast<std::size_t>(name)];
}

bool scalar_transfers() {
  auto block = blackfin::PreparedBlock::prepare(entry, std::as_bytes(std::span(code)));
  if (!block) { return false; }
  Memory memory;
  const bool initialized = memory.put(0x8001, 1, 0x80) && memory.put(0x8002, 2, 0x80ab) &&
                           memory.put(0x8004, 4, 0x8100) && memory.put(0x8008, 4, 0x12670035) &&
                           memory.put(0x8010, 4, 0x31415926);
  State state{.registers = {.pc = entry}};
  reg(state, Register::p0) = 0x8001;
  reg(state, Register::p2) = 3;
  reg(state, Register::fp) = 0x8018;
  if (!initialized || block->run(state, memory.bus()) != Stop::idle ||
      state.registers.pc != entry + 0x28 || memory.reads != 6 || memory.fences != 1) {
    return false;
  }
  std::uint32_t byte{};
  std::uint32_t halfword{};
  std::uint32_t pointer{};
  return Memory::read(&memory, MemoryWidth::byte, 0x8100, byte) && byte == 0xab &&
         Memory::read(&memory, MemoryWidth::halfword, 0x8102, halfword) && halfword == 0x80ab &&
         Memory::read(&memory, MemoryWidth::word, 0x8104, pointer) && pointer == 0x8004 &&
         reg(state, Register::r0) == 0xffffff7f && reg(state, Register::r1) == 0x80ab &&
         reg(state, Register::r2) == 0xffff80ab && reg(state, Register::r3) == 0x12670035 &&
         reg(state, Register::r4) == 0x31415926 && reg(state, Register::p2) == 0x810c &&
         reg(state, Register::astat) == 0x1026;
}

bool load_faults() {
  const auto instruction = std::as_bytes(std::span(code)).subspan(2, 2);
  auto block = blackfin::PreparedBlock::prepare(entry, instruction);
  if (!block) { return false; }
  Memory memory;
  State state{.registers = {.pc = entry}};
  reg(state, Register::p0) = base + 1;
  reg(state, Register::r1) = 0x10000;
  if (block->run(state, memory.bus()) != Stop::misaligned_load || memory.reads != 0 ||
      state.registers.pc != entry || reg(state, Register::p0) != base + 1) {
    return false;
  }
  reg(state, Register::p0) = entry;
  return block->run(state, memory.bus()) == Stop::bus_fault && memory.reads == 1 &&
         state.registers.pc == entry && reg(state, Register::p0) == entry &&
         reg(state, Register::r1) == 0x10000;
}

bool pointer_modified_transfers() {
  auto block = blackfin::PreparedBlock::prepare(entry, std::as_bytes(std::span(pointer_modified)));
  if (!block) { return false; }
  constexpr auto word = 0x12345678U;
  constexpr auto source_halfwords = 0x1357fedcU;
  constexpr auto sign_bit_halfword = 0xa155U;
  constexpr auto low_input = 0x23690000U;
  constexpr auto high_input = 0x1378U;
  constexpr auto store_half_input = 0x80ab1177U;
  constexpr auto alias_input = 0xcafebabeU;
  Memory memory;
  if (!memory.put(base + 10, 2, sign_bit_halfword) || !memory.put(base + 12, 4, source_halfwords)) {
    return false;
  }
  State state{.registers = {.pc = entry}};
  reg(state, Register::p0) = base + 1;
  reg(state, Register::p1) = 0U - 2U;
  reg(state, Register::p2) = 4;
  reg(state, Register::p5) = 8;
  reg(state, Register::r0) = word;
  reg(state, Register::r1) = store_half_input;
  reg(state, Register::r2) = low_input;
  reg(state, Register::r3) = high_input;
  reg(state, Register::r7) = alias_input;
  if (block->run(state, memory.bus()) != Stop::misaligned_store || state.registers.pc != entry ||
      reg(state, Register::p0) != base + 1) {
    return false;
  }

  reg(state, Register::p0) = base;
  if (block->run(state, memory.bus()) != Stop::completed ||
      state.registers.pc != entry + pointer_modified.size() || memory.reads != 5) {
    return false;
  }
  constexpr auto merged_low = 0x2369fedcU;
  constexpr auto merged_high = 0xa1551378U;
  constexpr auto signed_halfword = 0xfffffedcU;
  constexpr auto stored_high = 0x80abU;
  constexpr auto stored_low = 0xbabeU;
  std::uint32_t first{};
  std::uint32_t second{};
  std::uint32_t last{};
  return reg(state, Register::p0) == base + 16 && reg(state, Register::r2) == merged_low &&
         reg(state, Register::r3) == merged_high && reg(state, Register::r4) == stored_high &&
         reg(state, Register::r5) == signed_halfword &&
         reg(state, Register::r6) == source_halfwords && reg(state, Register::astat) == 0 &&
         Memory::read(&memory, MemoryWidth::word, base, first) && first == word &&
         Memory::read(&memory, MemoryWidth::halfword, base + 8, second) && second == stored_high &&
         Memory::read(&memory, MemoryWidth::halfword, base + 16, last) && last == stored_low;
}

bool stack_frames() {
  auto block = blackfin::PreparedBlock::prepare(entry, std::as_bytes(std::span(frames)));
  if (!block) { return false; }
  State initial{.registers = {.pc = entry}};
  constexpr auto stack = 0x8280U;
  constexpr auto saved_frame = 0x8290U;
  constexpr auto saved_return = 0x2000U;
  constexpr auto saved_r6 = 0x1020U;
  constexpr auto saved_r7 = 0x3040U;
  constexpr auto saved_p4 = 0x8090U;
  constexpr auto saved_p5 = 0x8094U;
  reg(initial, Register::sp) = stack;
  reg(initial, Register::fp) = saved_frame;
  reg(initial, Register::rets) = saved_return;
  reg(initial, Register::r6) = saved_r6;
  reg(initial, Register::r7) = saved_r7;
  reg(initial, Register::p4) = saved_p4;
  reg(initial, Register::p5) = saved_p5;
  auto expected = initial.registers;
  expected.pc += static_cast<std::uint32_t>(frames.size());

  auto state = initial;
  Memory memory;
  if (block->run(state, memory.bus()) != Stop::completed || state.registers != expected ||
      memory.reads != 6) {
    return false;
  }

  std::array<std::byte, 0x400> storage{};
  blackfin::MemoryBus mapped(
      blackfin::Memory::window({.first = base, .bytes = storage}), nullptr, &state);
  state = initial;
  return block->run(state, mapped.bindings()) == Stop::completed && state.registers == expected &&
         std::ranges::equal(std::as_bytes(std::span(memory.bytes)), storage);
}

bool stack_frame_partial_faults() {
  const auto code_bytes = std::as_bytes(std::span(frames));
  constexpr auto word_bytes = std::uint32_t{sizeof(std::uint32_t)};
  constexpr auto original_frame = 0x8290U;
  constexpr auto original_return = 0x12345678U;
  constexpr auto original_stack = base + (2 * word_bytes);
  constexpr auto mapped_address = base + word_bytes;
  constexpr auto unlink_offset = 12U;
  const auto link = blackfin::PreparedBlock::prepare(entry, code_bytes.first<word_bytes>());
  const auto unlink =
      blackfin::PreparedBlock::prepare(entry, code_bytes.subspan<unlink_offset, word_bytes>());
  if (!link || !unlink) { return false; }

  std::array<std::byte, word_bytes> storage{};
  State state{.registers = {.pc = entry}};
  blackfin::MemoryBus mapped(
      blackfin::Memory::window({.first = mapped_address, .bytes = storage}), nullptr, &state);
  const auto bus = mapped.bindings();
  reg(state, Register::sp) = original_stack;
  reg(state, Register::fp) = original_frame;
  reg(state, Register::rets) = original_return;
  const auto before = state.registers;
  std::uint32_t stored{};
  if (link->run(state, bus) != Stop::bus_fault || state.registers != before ||
      state.progress.cycles != 0 ||
      !bus.read(bus.context, MemoryWidth::word, mapped_address, stored) ||
      stored != original_return) {
    return false;
  }

  state = {.registers = before};
  reg(state, Register::fp) = mapped_address;
  auto after = before;
  after.values[static_cast<std::size_t>(Register::fp)] = original_return;
  return unlink->run(state, bus) == Stop::bus_fault && state.registers == after &&
         state.progress.cycles == 0;
}

bool grouped_stack_push_fault(std::span<const std::uint8_t> bytes, Register saved) {
  const std::array spans{blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(bytes)}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image =
      blackfin::Core::compile({.identity = "stack-push-prefix", .variants = variants},
                              {.stop_before = std::nullopt, .use_ram_page_table = true});
  if (!image) { return false; }

  struct WriteObservation {
    blackfin::Core *core{};
    std::uint32_t pc{};
    std::uint64_t cycles{};
    unsigned count{};
  } observed;

  const blackfin::Io io{.owner = &observed,
                        .on_mapped_write = [](void *owner, std::uint32_t, MemoryWidth) noexcept {
                          auto &write = *static_cast<WriteObservation *>(owner);
                          write.pc = write.core->registers().pc;
                          write.cycles = write.core->progress().cycles;
                          ++write.count;
                        }};
  constexpr auto word_bytes = std::uint32_t{sizeof(std::uint32_t)};
  constexpr auto transfer_address = entry + 2U;
  constexpr auto original_stack = base + (2U * word_bytes);
  std::array<std::byte, word_bytes> spilled{};
  blackfin::Core core(blackfin::Memory::window({.first = base + word_bytes, .bytes = spilled}),
                      &io);
  observed.core = &core;
  State state{.registers = {.pc = entry}};
  reg(state, Register::sp) = original_stack;
  reg(state, Register::fp) = base;
  constexpr auto value = 0x12345678U;
  reg(state, saved) = value;
  core.set_registers(state.registers);
  core.install(*image, 0);
  const auto result = core.run(3);
  state.registers.pc = transfer_address;
  reg(state, Register::r0) = 1;
  constexpr auto expected_bytes = std::to_array<std::byte>(
      {std::byte{0x78}, std::byte{0x56}, std::byte{0x34}, std::byte{0x12}});
  return result.fault == blackfin::Fault{.reason = blackfin::FaultReason::memory,
                                         .address = transfer_address} &&
         result.progress == blackfin::Progress{.instructions = 1, .cycles = 1} &&
         core.registers() == state.registers && spilled == expected_bytes && observed.count == 1 &&
         observed.pc == transfer_address && observed.cycles == 1;
}

bool grouped_stack_push_faults() {
  // R0 = 1; LINK 12; R0 = 2;
  constexpr auto frame =
      std::to_array<std::uint8_t>({0x08, 0x60, 0x00, 0xe8, 0x03, 0x00, 0x10, 0x60});
  // R0 = 1; [--SP] = (R7:6); R0 = 2;
  constexpr auto registers = std::to_array<std::uint8_t>({0x08, 0x60, 0x70, 0x05, 0x10, 0x60});
  return grouped_stack_push_fault(frame, Register::rets) &&
         grouped_stack_push_fault(registers, Register::r6);
}

bool grouped_stack_pop_register_deadline() {
  // R0 = 1; ASTAT = [SP++]; R0 = 2;
  constexpr auto bytes = std::to_array<std::uint8_t>({0x08, 0x60, 0x26, 0x01, 0x10, 0x60});
  const auto block = blackfin::PreparedBlock::prepare(entry, std::as_bytes(std::span(bytes)));
  if (!block) { return false; }

  constexpr auto condition = 1U << 5U;
  constexpr auto snapshot = 0U;
  constexpr auto deadline = std::uint64_t{1};
  State state{.registers = {.pc = entry}};
  reg(state, Register::sp) = base;
  const blackfin::Io io{
      .owner = &state,
      .read =
          [](void *owner, std::uint32_t address, MemoryWidth width, std::uint32_t &value) noexcept {
            const auto &current = *static_cast<State *>(owner);
            if (address != base || width != MemoryWidth::word ||
                current.progress.cycles != deadline || current.registers.pc != entry + 2U) {
              return false;
            }
            value = condition;
            return true;
          },
      .register_reads = {
          {{}, {}, {.address = base, .value = &snapshot, .valid_until = &deadline}}}};
  blackfin::MemoryBus memory(blackfin::Memory::external(), &io, &state);
  return block->run(state, memory.bindings()) == Stop::completed &&
         reg(state, Register::astat) == condition && reg(state, Register::r0) == 2 &&
         reg(state, Register::sp) == base + sizeof(std::uint32_t);
}

bool mapped_transfer_widths() {
  constexpr auto sentinel = std::byte{0x7e};
  alignas(std::uint32_t) std::array<std::byte, 8> storage{sentinel};
  blackfin::MemoryBus memory(
      blackfin::Memory::window({.first = base, .bytes = std::span(storage).subspan(1)}), nullptr);
  const auto bus = memory.bindings();
  constexpr auto word = 0x89abcdefU;
  constexpr auto halfword = 0x1357U;
  constexpr auto byte = 0x42U;
  if (!bus.access(bus.context, BusOperation::write_word, base, word) ||
      !bus.access(bus.context, BusOperation::write_halfword, base + 4, halfword) ||
      !bus.access(bus.context, BusOperation::write_byte, base + 6, byte)) {
    return false;
  }
  constexpr auto expected = std::to_array<std::byte>({sentinel,
                                                      std::byte{0xef},
                                                      std::byte{0xcd},
                                                      std::byte{0xab},
                                                      std::byte{0x89},
                                                      std::byte{0x57},
                                                      std::byte{0x13},
                                                      std::byte{0x42}});
  std::uint32_t value{};
  return bus.read(bus.context, MemoryWidth::word, base, value) && value == word &&
         bus.read(bus.context, MemoryWidth::halfword, base + 4, value) && value == halfword &&
         bus.read(bus.context, MemoryWidth::byte, base + 6, value) && value == byte &&
         !bus.read(bus.context, MemoryWidth::word, base + 4, value) && value == byte &&
         !bus.access(bus.context, BusOperation::write_word, base + 4, 0) && storage == expected;
}

bool mapped_write_notification() {
  struct Observation {
    std::array<std::byte, 4> storage{};
    std::array<std::byte, 2> written{};
    std::uint32_t address{};
    MemoryWidth width{};
    unsigned notifications{};
    unsigned external_writes{};
  } observation;

  const auto bytes = std::span(observation.storage);
  const std::array regions{
      blackfin::Ram{.first = base, .bytes = bytes.first(2)},
      blackfin::Ram{.first = base + 2, .bytes = bytes.last(2), .writable = false}};
  const blackfin::Io io{.owner = &observation,
                        .write =
                            [](void *owner, std::uint32_t, MemoryWidth, std::uint32_t) noexcept {
                              ++static_cast<Observation *>(owner)->external_writes;
                              return true;
                            },
                        .on_mapped_write =
                            [](void *owner, std::uint32_t address, MemoryWidth width) noexcept {
                              auto &seen = *static_cast<Observation *>(owner);
                              seen.written = {seen.storage[0], seen.storage[1]};
                              seen.address = address;
                              seen.width = width;
                              ++seen.notifications;
                            }};
  blackfin::MemoryBus memory(blackfin::Memory::mapped(regions), &io);
  const auto bus = memory.bindings();
  constexpr auto value = 0xa6c3U;
  constexpr std::array expected{std::byte{0xc3}, std::byte{0xa6}};
  return bus.access(bus.context, BusOperation::write_halfword, base, value) &&
         !bus.access(bus.context, BusOperation::write_halfword, base + 2, value) &&
         !bus.access(bus.context, BusOperation::write_word, base, value) &&
         bus.access(bus.context, BusOperation::write_halfword, base + 4, value) &&
         observation.notifications == 1 && observation.external_writes == 1 &&
         observation.address == base && observation.width == MemoryWidth::halfword &&
         observation.written == expected;
}

bool mapped_window_rebind() {
  constexpr auto first_word = 0x0201U;
  constexpr auto second_word = 0x0403U;
  std::array storage{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
  const auto bytes = std::span(storage);
  const std::array regions{blackfin::Ram{.first = base, .bytes = bytes.first(2)},
                           blackfin::Ram{.first = base + 2, .bytes = bytes.last(2)}};
  blackfin::MemoryBus memory(blackfin::Memory::mapped(regions), nullptr);
  const auto bus = memory.bindings();
  std::uint32_t value{};
  if (!bus.read(bus.context, MemoryWidth::halfword, base + 2, value) || value != second_word ||
      bus.read(bus.context, MemoryWidth::word, base, value) ||
      !bus.read(bus.context, MemoryWidth::halfword, base + 2, value)) {
    return false;
  }
  memory.set_memory(blackfin::Memory::window(regions.front()));
  return bus.read(bus.context, MemoryWidth::halfword, base, value) && value == first_word &&
         !bus.read(bus.context, MemoryWidth::halfword, base + 2, value);
}

bool mapped_bounds() {
  constexpr auto high = 0xfffffffcU;
  constexpr auto expected = 0x04030201U;
  constexpr auto external = 0x90807060U;
  std::array storage{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
  std::array regions{blackfin::Ram{.first = base + 8, .bytes = storage},
                     blackfin::Ram{.first = base + 1, .bytes = storage},
                     blackfin::Ram{.first = base + 16, .bytes = storage},
                     blackfin::Ram{.first = high, .bytes = storage}};
  const blackfin::Io io{
      .read = [](void *, std::uint32_t, MemoryWidth, std::uint32_t &value) noexcept {
        value = external;
        return true;
      }};
  blackfin::MemoryBus memory(blackfin::Memory::fixed_mapped(regions), &io);
  const auto bus = memory.bindings();
  std::uint32_t value{};
  if (!bus.read(bus.context, MemoryWidth::word, high, value) || value != expected ||
      bus.read(bus.context, MemoryWidth::halfword, base, value) ||
      !bus.read(bus.context, MemoryWidth::word, base - 4, value) || value != external) {
    return false;
  }

  memory.set_memory(blackfin::Memory::fixed_mapped(std::span(regions).first(3)));
  if (!bus.read(bus.context, MemoryWidth::word, high, value) || value != external) { return false; }

  memory.set_memory(blackfin::Memory::mapped(std::span(regions).first(1)));
  regions.front().first = high;
  return bus.read(bus.context, MemoryWidth::word, high, value) && value == expected;
}

bool mapped_state_alias(bool use_ram_page_table) {
  // R0 = 1; [P0] = R0; R1 = [P1]; R2 = [P0]; R0 = 2; [P0] = R0;
  constexpr auto alias_code = std::to_array<std::uint8_t>(
      {0x08, 0x60, 0x00, 0x93, 0x09, 0xa0, 0x02, 0xa0, 0x10, 0x60, 0x00, 0x93});
  const auto block = blackfin::PreparedBlock::prepare(
      entry, std::as_bytes(std::span(alias_code)), use_ram_page_table);
  if (!block) { return false; }

  State state{.registers = {.pc = entry}};
  constexpr auto separate_address = base + 0x10000U;
  constexpr auto value = 42U;
  std::array<std::byte, 4> storage{std::byte{value}};
  const std::array regions{
      blackfin::Ram{.first = base,
                    .bytes = std::as_writable_bytes(std::span(&reg(state, Register::r1), 1))},
      blackfin::Ram{.first = separate_address, .bytes = storage}};
  const auto little = [](std::uint32_t word) {
    if constexpr (std::endian::native == std::endian::big) { return std::byteswap(word); }
    return word;
  };
  blackfin::MemoryBus memory(blackfin::Memory::fixed_mapped(regions), nullptr, &state);
  reg(state, Register::p0) = base;
  reg(state, Register::p1) = separate_address;
  return block->run(state, memory.bindings()) == Stop::completed &&
         reg(state, Register::r1) == little(2) && reg(state, Register::r2) == little(value);
}

bool observed_counter_alias(bool register_view) {
  // NOP; R1 = [P0]; NOP.
  constexpr auto code = std::to_array<std::uint8_t>({0x00, 0x00, 0x01, 0xa0, 0x00, 0x00});
  const auto block = blackfin::PreparedBlock::prepare(entry, std::as_bytes(std::span(code)));
  if (!block) { return false; }

  State state{.registers = {.pc = entry}};
  reg(state, Register::syscfg) |= 2U;
  reg(state, Register::p0) = base;
  auto &counter = reg(state, Register::cycles);
  const std::uint64_t deadline = 100;
  const blackfin::Io io{
      .owner = &state,
      .read =
          [](void *owner, std::uint32_t address, MemoryWidth width, std::uint32_t &value) noexcept {
            if (address != base || width != MemoryWidth::word) { return false; }
            value = reg(*static_cast<State *>(owner), Register::cycles);
            return true;
          },
      .register_reads = {{{}, {}, {.address = base, .value = &counter, .valid_until = &deadline}}}};
  const auto memory =
      register_view ? blackfin::Memory::external()
                    : blackfin::Memory::window(
                          {.first = base, .bytes = std::as_writable_bytes(std::span(&counter, 1))});
  // A mapped word has little-endian guest order, including on a big-endian host.
  const auto expected =
      register_view || std::endian::native == std::endian::little ? 1U : std::byteswap(1U);
  blackfin::MemoryBus bus(memory, &io, &state);
  return block->run(state, bus.bindings()) == Stop::completed &&
         reg(state, Register::r1) == expected && counter == 3 && state.progress.cycles == 3;
}

bool observed_counter_write(bool changes_progress) {
  // NOP; [P0] = R0; NOP.
  constexpr auto code = std::to_array<std::uint8_t>({0x00, 0x00, 0x00, 0x93, 0x00, 0x00});
  const auto block = blackfin::PreparedBlock::prepare(entry, std::as_bytes(std::span(code)));
  if (!block) { return false; }
  State state{.registers = {.pc = entry}};
  reg(state, Register::syscfg) |= 2U;
  reg(state, Register::p0) = base;
  reg(state, Register::r0) = 0x17U;
  std::array<std::byte, 4> storage{};

  struct Observation {
    State *state;
    bool changes_progress;
    std::uint32_t count{};
    std::uint32_t counter{};
    std::uint32_t pc{};
    std::uint64_t cycles{};
  } observation{.state = &state, .changes_progress = changes_progress};

  const blackfin::Io io{
      .owner = &observation,
      .on_mapped_write = [](void *owner, std::uint32_t address, MemoryWidth width) noexcept {
        if (address != base || width != MemoryWidth::word) { return; }
        auto &seen = *static_cast<Observation *>(owner);
        ++seen.count;
        seen.counter = reg(*seen.state, Register::cycles);
        seen.pc = seen.state->registers.pc;
        seen.cycles = seen.state->progress.cycles;
        if (seen.changes_progress) { seen.state->progress.cycles += 1000; }
      }};
  blackfin::MemoryBus memory(
      blackfin::Memory::window({.first = base, .bytes = storage}), &io, &state);
  return block->run(state, memory.bindings()) == Stop::completed && observation.count == 1 &&
         observation.counter == 1 && storage[0] == std::byte{0x17} &&
         observation.pc == entry + 2U && observation.cycles == 1U &&
         reg(state, Register::cycles) == 3 &&
         state.progress.cycles == (changes_progress ? 1003U : 3U);
}

}

int main() try {
  if (!scalar_transfers() || !load_faults() || !pointer_modified_transfers() || !stack_frames() ||
      !stack_frame_partial_faults() || !grouped_stack_push_faults() ||
      !grouped_stack_pop_register_deadline() || !mapped_transfer_widths() ||
      !mapped_write_notification() || !mapped_window_rebind() || !mapped_bounds() ||
      !mapped_state_alias(false) || !mapped_state_alias(true) || !observed_counter_alias(false) ||
      !observed_counter_alias(true) || !observed_counter_write(false) ||
      !observed_counter_write(true)) {
    std::cerr << "Incorrect memory transfer, scalar branch or stack-frame behavior\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
} catch (...) { return EXIT_FAILURE; }

// SPDX-License-Identifier: GPL-3.0-only
#include <algorithm>
#include <array>
#include <blackfin/core.hpp>
#include <blackfin/memory.hpp>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <future>
#include <iostream>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace {

using blackfin::ExecutionState;
using blackfin::Register;
constexpr auto entry = 0x1000U;
constexpr auto ram_address = 0x8000U;
constexpr auto io_address = 0x9000U;
constexpr auto io_value = 0x81234567U;

// R0 = 1; [P0++] = R0; [P0] = R0;
constexpr std::array first{std::uint8_t{0x08},
                           std::uint8_t{0x60},
                           std::uint8_t{0x00},
                           std::uint8_t{0x92},
                           std::uint8_t{0x00},
                           std::uint8_t{0x93}};
// R1 = [P1]; IDLE; R0 += 1
constexpr std::array second{std::uint8_t{0x09},
                            std::uint8_t{0xa0},
                            std::uint8_t{0x20},
                            std::uint8_t{0x00},
                            std::uint8_t{0x08},
                            std::uint8_t{0x64}};
constexpr std::array infinite{std::uint8_t{0x00}, std::uint8_t{0x20}}; // JUMP.S to self.
// GNU as 2.42, -mcpu=bf531, from the .external section of events.s.
constexpr auto external_event = std::to_array<std::uint8_t>(
    {0x08, 0xe1, 0x28, 0x20, 0x48, 0xe1, 0xe0, 0xff, 0x80, 0xe1, 0x40, 0x10, 0x00, 0x93, 0x80,
     0xe1, 0x00, 0x04, 0x40, 0x00, 0x08, 0xe1, 0x30, 0x10, 0x48, 0xe1, 0x00, 0x00, 0x58, 0x3e,
     0x11, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
     0x00, 0x00, 0x00, 0x20, 0x00, 0x08, 0x64, 0x0a, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
     0x00, 0x00, 0x00, 0x00, 0x0a, 0x64, 0x11, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});

struct Peripheral {
  blackfin::Core *core{};
  unsigned reads{};

  static bool read(void *owner,
                   std::uint32_t address,
                   blackfin::MemoryWidth width,
                   std::uint32_t &value) noexcept {
    if (address != io_address || width != blackfin::MemoryWidth::word) { return false; }
    auto &peripheral = *static_cast<Peripheral *>(owner);
    ++peripheral.reads;
    value = io_value;
    peripheral.core->request_yield();
    return true;
  }
};

std::uint32_t &reg(blackfin::Registers &registers, Register name) noexcept {
  return registers.values[static_cast<std::size_t>(name)];
}

enum class SpanLayout : std::uint8_t { independent, linked, widely_separated };

bool check_sparse_variant(SpanLayout layout) {
  // The linked layouts exercise two dense address bands and the sparse fallback.
  constexpr auto adjacent = entry + 2U;
  constexpr auto middle = entry + 0x100U;
  constexpr auto isolated = 0x80000000U;
  constexpr auto high = 0xfffffffcU;
  const auto code = std::as_bytes(std::span(infinite));
  const auto wide_instruction = std::as_bytes(std::span(external_event).first<4>());
  const std::array spans{blackfin::CodeSpan{.address = isolated, .bytes = code},
                         blackfin::CodeSpan{.address = high, .bytes = code},
                         blackfin::CodeSpan{.address = middle, .bytes = wide_instruction},
                         blackfin::CodeSpan{.address = adjacent, .bytes = code},
                         blackfin::CodeSpan{.address = entry, .bytes = code}};
  const auto active = std::span(spans).subspan(layout == SpanLayout::widely_separated ? 0 : 1);
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = active}};
  const blackfin::CodeImage input{.identity = "sparse", .variants = variants};
  const blackfin::CompileOptions options{.stop_before = std::nullopt,
                                         .retain_artifact = true,
                                         .link_spans = layout != SpanLayout::independent};
  const auto original = blackfin::Core::compile(input, options);
  if (!original) { return false; }
  const auto loaded = blackfin::Core::load(input, options, original->artifact());
  if (!loaded) { return false; }

  blackfin::Core core;
  for (const auto *image : {&*original, &*loaded}) {
    core.install(*image, 0);
    for (const auto &span : active) {
      const blackfin::CodeLocation location{.variant = 0, .address = span.address};
      core.reset(span.address);
      if (!image->accepts_entry(location) ||
          image->prepared_span_size(location) != span.bytes.size() ||
          core.run(1).progress.instructions != 1) {
        return false;
      }
    }
    for (const auto address :
         {0U, entry - 2, adjacent + 2, middle - 2, middle + 4, high - 2, high + 2}) {
      const blackfin::CodeLocation location{.variant = 0, .address = address};
      core.reset(address);
      if (image->accepts_entry(location) || image->prepared_span_size(location) != 0 ||
          core.run(1).execution != ExecutionState::transfer) {
        return false;
      }
    }
    for (const auto address : {middle + 1, middle + 2, high + 1}) {
      const blackfin::CodeLocation location{.variant = 0, .address = address};
      core.reset(address);
      const blackfin::Fault expected{.reason = blackfin::FaultReason::unprepared_entry,
                                     .address = address};
      if (image->accepts_entry(location) || image->prepared_span_size(location) != 0 ||
          core.run(1).fault != expected) {
        return false;
      }
    }
  }
  return true;
}

bool check_variant_selection() {
  // Nonmonotonic IDs exercise the inline variant and both ends of the remainder.
  constexpr auto ids = std::to_array<std::uint32_t>({7, 2, 5});
  constexpr auto stride = 2U;
  const auto bytes = std::as_bytes(std::span(infinite));
  const std::array spans{blackfin::CodeSpan{.address = entry, .bytes = bytes},
                         blackfin::CodeSpan{.address = entry + stride, .bytes = bytes},
                         blackfin::CodeSpan{.address = entry + (2 * stride), .bytes = bytes}};
  std::array<blackfin::CodeVariant, ids.size()> variants{};
  for (std::size_t i = 0; i < variants.size(); ++i) {
    variants[i] = {.id = ids[i], .spans = std::span(spans).subspan(i, 1)};
  }
  const blackfin::CodeImage input{.identity = "variants", .variants = variants};
  const auto compiled =
      blackfin::Core::compile(input, {.stop_before = std::nullopt, .retain_artifact = true});
  if (!compiled) { return false; }
  const auto loaded = blackfin::Core::load(input, {}, compiled->artifact());
  if (!loaded) { return false; }
  blackfin::Core core;
  for (const auto *image : {&*compiled, &*loaded}) {
    for (std::size_t i = 0; i < variants.size(); ++i) {
      core.reset(spans[i].address);
      core.install(*image, ids[i]);
      const auto saved = core.save();
      core.install(*image, ids[(i + 1) % ids.size()]);
      core.restore(saved);
      if (core.run(1).progress.instructions != 1 || core.registers().pc != spans[i].address) {
        return false;
      }
    }
  }
  for (auto duplicate : {ids.front(), ids[1]}) {
    variants.back().id = duplicate;
    if (blackfin::Core::compile(input)) { return false; }
  }
  return true;
}

bool run_image() {
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(first))},
      blackfin::CodeSpan{.address = entry + first.size(),
                         .bytes = std::as_bytes(std::span(second))}};
  const std::array loop{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(infinite))}};
  const std::array variants{blackfin::CodeVariant{.id = 4, .spans = spans},
                            blackfin::CodeVariant{.id = 9, .spans = loop}};
  const blackfin::CodeImage input{.identity = "test-image", .variants = variants};
  const auto original =
      blackfin::Core::compile(input, {.stop_before = std::nullopt, .retain_artifact = true});
  if (!original || original->artifact().empty() || original->report().native_bytes == 0) {
    return false;
  }
  const auto code = original->artifact();
  auto corrupted = std::vector<std::byte>(code.begin(), code.end());
  corrupted[corrupted.size() / 2] ^= std::byte{1};
  auto altered = first;
  altered.front() ^= 1U;
  auto changed_spans = spans;
  changed_spans.front().bytes = std::as_bytes(std::span(altered));
  auto changed_variants = variants;
  changed_variants.front().spans = changed_spans;
  auto changed_input = input;
  changed_input.variants = changed_variants;
  if (blackfin::Core::load(input, {}, corrupted) ||
      blackfin::Core::load(input, {}, code.first(code.size() - 1)) ||
      blackfin::Core::load(input, {.stop_before = entry + 2}, code) ||
      blackfin::Core::load(changed_input, {}, code)) {
    return false;
  }
  const auto image = blackfin::Core::load(input, {}, code);
  if (!image || image->report().identity != input.identity ||
      image->report().native_bytes != original->report().native_bytes ||
      !std::ranges::equal(image->artifact(), code)) {
    return false;
  }
  constexpr auto second_address = entry + first.size();
  for (const auto *candidate : {&*original, &*image}) {
    if (!candidate->accepts_entry({.variant = 4, .address = entry + 2}) ||
        !candidate->accepts_entry({.variant = 4, .address = second_address}) ||
        candidate->accepts_entry({.variant = 9, .address = entry + 2}) ||
        candidate->accepts_entry({.variant = 0, .address = entry})) {
      return false;
    }
  }
  if (blackfin::NativeImage{}.accepts_entry({.variant = 4, .address = entry}) ||
      image->prepared_span_size({.variant = 4, .address = entry}) != first.size() ||
      image->prepared_span_size({.variant = 4, .address = second_address}) != second.size() ||
      image->prepared_span_size({.variant = 9, .address = entry}) != infinite.size() ||
      image->prepared_span_size({.variant = 4, .address = entry + 2}) != 0 ||
      image->prepared_span_size({.variant = 9, .address = second_address}) != 0 ||
      image->prepared_span_size({.variant = 0, .address = entry}) != 0 ||
      blackfin::NativeImage{}.prepared_span_size({.variant = 4, .address = entry}) != 0) {
    return false;
  }
  std::array<std::byte, 8> ram{};
  Peripheral peripheral;
  const blackfin::Io io{.owner = &peripheral, .read = Peripheral::read};
  blackfin::Core core(blackfin::Memory::window({.first = ram_address, .bytes = ram}), &io);
  peripheral.core = &core;
  core.reset(entry);
  auto registers = core.registers();
  reg(registers, Register::p0) = ram_address;
  reg(registers, Register::p1) = io_address;
  core.set_registers(registers);
  core.install(*image, 4);

  const auto one = core.run(1);
  if (one.execution != ExecutionState::yielded || one.progress.instructions != 1 ||
      core.registers().pc != entry + 2 || ram.front() != std::byte{0}) {
    return false;
  }
  const auto snapshot = core.save();
  constexpr auto future_cycle = 100U;
  const auto io_result = core.run_until(future_cycle, 5);
  registers = core.registers();
  if (io_result.execution != ExecutionState::yielded || io_result.progress.instructions != 3 ||
      peripheral.reads != 1 || ram[0] != std::byte{1} || ram[4] != std::byte{1} ||
      reg(registers, Register::r1) != io_value || registers.pc != entry + 8) {
    return false;
  }
  if (core.run_until(future_cycle).execution != ExecutionState::waiting ||
      core.run_until(future_cycle).progress.instructions != 0) {
    return false;
  }
  core.resume_from_stop();
  if (core.run(5).execution != ExecutionState::transfer || core.progress().instructions != 6) {
    return false;
  }

  core.reset(entry);
  core.install(*image, 9);
  constexpr auto loop_budget = 100U;
  const auto loop_result = core.run(loop_budget);
  if (loop_result.execution != ExecutionState::yielded ||
      loop_result.progress.instructions != loop_budget || core.registers().pc != entry) {
    return false;
  }
  core.restore(snapshot);
  return core.registers().pc == entry + 2 && core.progress().instructions == 1 &&
         core.run(1).progress.instructions == 1 && core.registers().pc == entry + 4;
}

bool run_images_after_compile_threads_exit() {
  const auto compile = [] {
    const std::array spans{
        blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(first)).first(2)},
        blackfin::CodeSpan{.address = entry + 2,
                           .bytes = std::as_bytes(std::span(second)).last(2)}};
    const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
    return blackfin::Core::compile({.identity = "threaded-image", .variants = variants});
  };
  auto first_image = std::async(std::launch::async, compile);
  auto second_image = std::async(std::launch::async, compile);
  const std::array images{first_image.get(), second_image.get()};
  for (const auto &image : images) {
    if (!image) { return false; }
    blackfin::Core core;
    core.reset(entry);
    core.install(*image, 0);
    const auto result = core.run(2);
    auto registers = core.registers();
    if (result.progress.instructions != 2 || reg(registers, Register::r0) != 2) { return false; }
  }
  return true;
}

bool reject_invalid_memory() {
  std::array<std::byte, 4> ram{};
  const std::array regions{blackfin::Ram{.first = ram_address, .bytes = ram},
                           blackfin::Ram{.first = ram_address + 2, .bytes = ram}};
  try {
    static_cast<void>(blackfin::Memory::mapped(regions));
  } catch (const std::invalid_argument &) { return true; }
  return false;
}

bool check_memory_fault_and_rebind() {
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(second)).first(2)}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "read", .variants = variants});
  if (!image) { return false; }
  std::array<std::byte, 2> tail{};
  Peripheral peripheral;
  const blackfin::Io io{.owner = &peripheral, .read = Peripheral::read};
  const std::array regions{blackfin::Ram{.first = io_address + 2, .bytes = tail}};
  blackfin::Core core(blackfin::Memory::fixed_mapped(regions), &io);
  peripheral.core = &core;
  core.reset(entry);
  auto registers = core.registers();
  reg(registers, Register::p1) = io_address;
  core.set_registers(registers);
  core.install(*image, 0);
  const auto read_faults = [&] {
    const auto fault = core.run(1);
    return fault.execution == ExecutionState::fault &&
           fault.fault ==
               blackfin::Fault{.reason = blackfin::FaultReason::memory, .address = entry} &&
           fault.progress.instructions == 0 && peripheral.reads == 0;
  };
  if (!read_faults()) { return false; }
  const std::array short_window{blackfin::Ram{.first = io_address, .bytes = tail}};
  core.set_memory(blackfin::Memory::fixed_mapped(short_window));
  core.set_registers(registers);
  if (!read_faults()) { return false; }
  core.set_memory(blackfin::Memory::external());
  core.set_registers(registers);
  return core.run(1).execution == ExecutionState::yielded && peripheral.reads == 1;
}

bool check_fixed_reads_and_mapped_relocation(bool use_ram_page_table) {
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(second)).first(2)}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const blackfin::CodeImage code{.identity = "fixed-reads", .variants = variants};
  blackfin::CompileOptions options{.stop_before = std::nullopt,
                                   .retain_artifact = true,
                                   .use_ram_page_table = use_ram_page_table};
  const auto compiled = blackfin::Core::compile(code, options);
  if (!compiled) { return false; }
  const auto image = blackfin::Core::load(code, options, compiled->artifact());
  if (!image) { return false; }
  options.use_ram_page_table = !use_ram_page_table;
  if (blackfin::Core::load(code, options, compiled->artifact())) { return false; }
  constexpr auto second_window = ram_address + 0x40;
  constexpr auto third_window = ram_address + 0x80;
  constexpr auto fourth_window = ram_address + 0xc0;
  constexpr auto core_interrupt_mask = 0xffe02104U;
  alignas(std::uint32_t) std::array<std::byte, 5> backing{
      std::byte{0}, std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
  std::array<std::byte, 4> replacement{std::byte{5}, std::byte{6}, std::byte{7}, std::byte{8}};
  std::array regions{blackfin::Ram{.first = ram_address, .bytes = std::span(backing).subspan(1)},
                     blackfin::Ram{.first = third_window, .bytes = std::span(backing).subspan(1)},
                     blackfin::Ram{.first = second_window, .bytes = replacement},
                     blackfin::Ram{.first = fourth_window, .bytes = replacement},
                     blackfin::Ram{.first = core_interrupt_mask, .bytes = replacement}};
  blackfin::Core core(blackfin::Memory::fixed_mapped(regions));
  core.install(*image, 0);
  const auto read = [&](std::uint32_t address, std::uint32_t expected) {
    core.reset(entry);
    auto registers = core.registers();
    reg(registers, Register::p1) = address;
    core.set_registers(registers);
    const auto result = core.run(1);
    registers = core.registers();
    return result.execution == ExecutionState::yielded && result.progress.instructions == 1 &&
           reg(registers, Register::r1) == expected;
  };
  constexpr auto original_word = 0x04030201U;
  constexpr auto replacement_word = 0x08070605U;
  if (!read(ram_address, original_word) || !read(second_window, replacement_word) ||
      !read(third_window, original_word) || !read(fourth_window, replacement_word) ||
      !read(core_interrupt_mask, blackfin::CoreEvents::reset_mask)) {
    return false;
  }
  core.set_memory(blackfin::Memory::fixed_mapped(std::span(regions).last(1)));
  if (!read(core_interrupt_mask, blackfin::CoreEvents::reset_mask)) { return false; }
  core.set_memory(blackfin::Memory::mapped(regions));
  regions.front().bytes = replacement;
  if (!read(ram_address, replacement_word)) { return false; }
  regions.front().readable = false;
  core.set_memory(blackfin::Memory::fixed_mapped(regions));
  core.reset(entry);
  auto registers = core.registers();
  reg(registers, Register::p1) = ram_address;
  core.set_registers(registers);
  const auto fault = core.run(1);
  return fault.execution == ExecutionState::fault && fault.progress.instructions == 0 &&
         fault.fault == blackfin::Fault{.reason = blackfin::FaultReason::memory, .address = entry};
}

bool matches_single_steps(blackfin::Core &grouped,
                          blackfin::Core &scalar,
                          const blackfin::Registers &initial) {
  constexpr auto max_cycles = 24U;
  constexpr auto max_steps = 14U;
  for (auto deadline = 1U; deadline <= max_cycles; ++deadline) {
    for (auto budget = 1U; budget <= max_steps; ++budget) {
      grouped.reset(entry);
      grouped.set_registers(initial);
      scalar.reset(entry);
      scalar.set_registers(initial);
      const auto result = grouped.run_until(deadline, budget);
      while (scalar.progress().cycles < deadline && scalar.progress().instructions < budget) {
        if (scalar.run(1).execution != ExecutionState::yielded) { break; }
      }
      if (grouped.state() != scalar.state() || result.progress != scalar.progress()) {
        return false;
      }
    }
  }
  return true;
}

bool check_trailing_return() {
  // Eight R0 += 1 instructions, RTS, IDLE.
  constexpr auto code =
      std::to_array<std::uint8_t>({0x08, 0x64, 0x08, 0x64, 0x08, 0x64, 0x08, 0x64, 0x08, 0x64,
                                   0x08, 0x64, 0x08, 0x64, 0x08, 0x64, 0x10, 0x00, 0x20, 0x00});
  constexpr auto return_pc = entry + 16;
  constexpr auto idle_pc = return_pc + 2;
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(code))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "trailing-return", .variants = variants});
  if (!image) { return false; }
  blackfin::Core grouped;
  blackfin::Core scalar;
  grouped.install(*image, 0);
  scalar.install(*image, 0);
  for (const auto target : {idle_pc, idle_pc + 1}) {
    blackfin::Registers initial{.pc = entry};
    reg(initial, Register::rets) = target;
    if (!matches_single_steps(grouped, scalar, initial)) { return false; }
    auto registers = grouped.registers();
    if (reg(registers, Register::r0) != 8) { return false; }
    if (target == idle_pc) {
      if (grouped.state().execution != ExecutionState::waiting) { return false; }
    } else if (grouped.state().fault !=
                   blackfin::Fault{.reason = blackfin::FaultReason::misaligned_target,
                                   .address = return_pc} ||
               grouped.progress() != blackfin::Progress{.instructions = 8, .cycles = 8}) {
      return false;
    }
    reg(initial, Register::lc0) = 2;
    reg(initial, Register::lt0) = entry;
    reg(initial, Register::lb0) = entry + 6;
    if (!matches_single_steps(grouped, scalar, initial)) { return false; }
  }
  return true;
}

bool check_short_guards() {
  // GNU as 2.42, -mcpu=bf531, from .short_guards in flow.s.
  constexpr auto code = std::to_array<std::uint8_t>(
      {0x00, 0x0c, 0x02, 0x18, 0x09, 0x64, 0x10, 0xe1, 0x00, 0x80, 0x50, 0xe1, 0x00, 0x00,
       0x00, 0x00, 0x21, 0x34, 0x80, 0x36, 0x22, 0x36, 0x03, 0x9c, 0xa0, 0x30, 0x20, 0x00});
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(code))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "short-guards", .variants = variants});
  if (!image) { return false; }

  std::array<std::byte, 4> ram{std::byte{7}};
  const auto memory = blackfin::Memory::window({.first = ram_address, .bytes = ram});
  blackfin::Core grouped(memory);
  blackfin::Core scalar(memory);
  grouped.install(*image, 0);
  scalar.install(*image, 0);
  constexpr auto near_counter_wrap = 0xfffffffcU;
  for (const auto input : {0U, 1U}) {
    for (const auto repeats : {0U, 2U}) {
      blackfin::Registers initial{.pc = entry};
      reg(initial, Register::r0) = input;
      reg(initial, Register::r2) = ram.size();
      reg(initial, Register::syscfg) |= 2U;
      reg(initial, Register::cycles) = near_counter_wrap;
      reg(initial, Register::lc0) = repeats;
      reg(initial, Register::lt0) = entry;
      reg(initial, Register::lb0) = entry;
      if (!matches_single_steps(grouped, scalar, initial)) { return false; }
      auto registers = grouped.registers();
      if (grouped.state().execution != ExecutionState::waiting ||
          reg(registers, Register::m0) != input || reg(registers, Register::r3) != 7 ||
          reg(registers, Register::r4) != ram_address) {
        return false;
      }
    }
  }
  return true;
}

// R0 = [P0]; R0 += 1; R1 = [P1]; R2 += 1
constexpr auto read_pair =
    std::to_array<std::uint8_t>({0x00, 0xa0, 0x08, 0x64, 0x09, 0xa0, 0x0a, 0x64});

bool check_register_deadline_without_ram() {
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(read_pair))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "register-only", .variants = variants});
  if (!image) { return false; }

  Peripheral peripheral;
  constexpr auto snapshot = 7U;
  std::uint64_t deadline = 2;
  const blackfin::Io io{.owner = &peripheral,
                        .read = Peripheral::read,
                        .register_reads = {blackfin::RegisterRead{},
                                           blackfin::RegisterRead{},
                                           blackfin::RegisterRead{.address = io_address,
                                                                  .value = &snapshot,
                                                                  .valid_until = &deadline}}};
  blackfin::Core core(blackfin::Memory::external(), &io);
  peripheral.core = &core;
  core.install(*image, 0);
  for (const auto expiry : {2U, 3U}) {
    peripheral.reads = 0;
    deadline = expiry;
    core.reset(entry);
    auto registers = core.registers();
    reg(registers, Register::p0) = io_address;
    reg(registers, Register::p1) = io_address;
    core.set_registers(registers);
    const auto result = core.run(4);
    const bool expired = expiry == 2;
    const auto count = expired ? 3U : 4U;
    registers = core.registers();
    if (peripheral.reads != static_cast<unsigned>(expired) ||
        result.execution != ExecutionState::yielded ||
        result.progress != blackfin::Progress{.instructions = count, .cycles = count} ||
        registers.pc != entry + 2 * count || reg(registers, Register::r0) != snapshot + 1 ||
        reg(registers, Register::r1) != (expired ? io_value : snapshot) ||
        reg(registers, Register::r2) != (expired ? 0U : 1U)) {
      return false;
    }
  }
  return true;
}

bool check_guarded_read_prefix() {
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(read_pair))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "guarded-reads", .variants = variants});
  if (!image) { return false; }

  struct Observer {
    blackfin::Core *core{};
    unsigned reads{};
    bool prefix_retired{};
  } observer;

  std::uint64_t deadline = 2;
  auto status = io_value;
  const blackfin::Io io{
      .owner = &observer,
      .read =
          [](void *owner, auto address, auto width, auto &value) noexcept {
            if (address != io_address || width != blackfin::MemoryWidth::word) { return false; }
            auto &probe = *static_cast<Observer *>(owner);
            auto registers = probe.core->registers();
            probe.prefix_retired =
                registers.pc == entry + 4 && probe.core->progress().cycles == 2 &&
                reg(registers, Register::cycles) == 2 && reg(registers, Register::r0) == 8;
            ++probe.reads;
            value = io_value;
            probe.core->request_yield();
            return true;
          },
      .register_reads = {blackfin::RegisterRead{},
                         blackfin::RegisterRead{},
                         blackfin::RegisterRead{
                             .address = io_address, .value = &status, .valid_until = &deadline}}};
  std::array<std::byte, 4> ram{std::byte{7}};
  blackfin::Core core(blackfin::Memory::window({.first = ram_address, .bytes = ram}), &io);
  observer.core = &core;
  core.install(*image, 0);
  const auto initialize = [&](std::uint32_t address) {
    core.reset(entry);
    auto registers = core.registers();
    reg(registers, Register::p0) = ram_address;
    reg(registers, Register::p1) = address;
    reg(registers, Register::syscfg) |= 2U;
    core.set_registers(registers);
  };
  initialize(io_address);
  const auto callback = core.run(4);
  auto registers = core.registers();
  if (callback.execution != ExecutionState::yielded ||
      callback.progress != blackfin::Progress{.instructions = 3, .cycles = 3} ||
      !observer.prefix_retired || observer.reads != 1 || registers.pc != entry + 6 ||
      reg(registers, Register::r1) != io_value || reg(registers, Register::r2) != 0) {
    return false;
  }
  deadline = 3;
  status ^= 0x100U;
  initialize(io_address);
  const auto cached = core.run(4);
  registers = core.registers();
  if (cached.progress != blackfin::Progress{.instructions = 4, .cycles = 4} ||
      observer.reads != 1 || reg(registers, Register::r0) != 8 ||
      reg(registers, Register::r1) != status || reg(registers, Register::r2) != 1) {
    return false;
  }
  initialize(ram_address);
  const auto mapped = core.run(4);
  registers = core.registers();
  if (mapped.progress != blackfin::Progress{.instructions = 4, .cycles = 4} ||
      reg(registers, Register::r0) != 8 || reg(registers, Register::r1) != 7 ||
      reg(registers, Register::r2) != 1 || observer.reads != 1) {
    return false;
  }
  initialize(ram_address + 1);
  const auto fault = core.run(4);
  registers = core.registers();
  if (fault.execution != ExecutionState::fault ||
      fault.progress != blackfin::Progress{.instructions = 2, .cycles = 2} ||
      fault.fault !=
          blackfin::Fault{.reason = blackfin::FaultReason::misaligned_load, .address = entry + 4} ||
      registers.pc != entry + 4 || reg(registers, Register::cycles) != 2 ||
      reg(registers, Register::r0) != 8 || reg(registers, Register::r1) != 0 ||
      observer.reads != 1) {
    return false;
  }
  const std::array windows{blackfin::Ram{.first = ram_address, .bytes = ram},
                           blackfin::Ram{.first = io_address, .bytes = ram, .readable = false}};
  core.set_memory(blackfin::Memory::fixed_mapped(windows));
  initialize(io_address);
  const auto denied = core.run(4);
  return denied.execution == ExecutionState::fault &&
         denied.progress == blackfin::Progress{.instructions = 2, .cycles = 2} &&
         denied.fault ==
             blackfin::Fault{.reason = blackfin::FaultReason::memory, .address = entry + 4} &&
         observer.reads == 1;
}

bool check_intermediate_state_at_read() {
  // R0 = 1; [P0] = R0; R1 = [P1]; R2 = [P0]; R0 = 2; [P0] = R0
  constexpr auto code = std::to_array<std::uint8_t>(
      {0x08, 0x60, 0x00, 0x93, 0x09, 0xa0, 0x02, 0xa0, 0x10, 0x60, 0x00, 0x93});
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(code))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image =
      blackfin::Core::compile({.identity = "intermediate-state", .variants = variants});
  if (!image) { return false; }

  struct Observer {
    blackfin::Core *core{};
    std::array<std::byte, 4> ram{};
    unsigned reads{};
  } observer;

  const blackfin::Io io{
      .owner = &observer, .read = [](void *owner, auto address, auto width, auto &value) noexcept {
        auto &probe = *static_cast<Observer *>(owner);
        auto registers = probe.core->registers();
        if (address != io_address || width != blackfin::MemoryWidth::word ||
            registers.pc != entry + 4 || probe.core->progress().cycles != 2 ||
            reg(registers, Register::r0) != 1 || probe.ram.front() != std::byte{1}) {
          return false;
        }
        ++probe.reads;
        probe.ram.front() = std::byte{3};
        value = io_value;
        return true;
      }};
  blackfin::Core core(blackfin::Memory::window({.first = ram_address, .bytes = observer.ram}), &io);
  observer.core = &core;
  core.install(*image, 0);
  core.reset(entry);
  auto registers = core.registers();
  reg(registers, Register::p0) = ram_address;
  reg(registers, Register::p1) = io_address;
  core.set_registers(registers);
  const auto result = core.run(6);
  registers = core.registers();
  return result.execution == ExecutionState::yielded && result.progress.instructions == 6 &&
         observer.reads == 1 && reg(registers, Register::r0) == 2 &&
         reg(registers, Register::r1) == io_value && reg(registers, Register::r2) == 3 &&
         observer.ram.front() == std::byte{2};
}

bool check_lookup_boundaries(blackfin::Core &core,
                             const blackfin::NativeImage &source,
                             blackfin::NativeLookup lookup,
                             std::uint32_t destination) {
  // A matching first variant still needs an exact instruction boundary.
  // Enter its second instruction, then try the halfword just beyond the span.
  for (const auto offset : {2U, 4U}) {
    core.reset(destination + offset);
    core.install(source, 0);
    const auto result = core.run_until(1, 1, lookup);
    const bool valid = offset == 2U;
    const auto retired = valid ? 1U : 0U;
    auto registers = core.registers();
    if (result.execution != (valid ? ExecutionState::yielded : ExecutionState::transfer) ||
        result.progress != blackfin::Progress{.instructions = retired, .cycles = retired} ||
        reg(registers, Register::r0) != retired || registers.pc != destination + 4) {
      return false;
    }
  }
  return true;
}

bool check_transfer_limits(blackfin::Core &core,
                           const blackfin::NativeImage &source,
                           blackfin::NativeLookup lookup,
                           unsigned &calls,
                           std::uint32_t destination) {
  // Retire the branch exactly at the instruction limit, well before the
  // deadline. Resolve only when the next slice can actually enter the target.
  for (const bool borrow : {false, true}) {
    core.reset(entry);
    core.install(source, 0);
    calls = 0;
    auto limited = lookup;
    limited.images_stable_for_run = borrow;
    const auto branch = core.run_until(20, 2, limited);
    if (branch.execution != ExecutionState::yielded || calls != 0 ||
        branch.progress != blackfin::Progress{.instructions = 2, .cycles = 6} ||
        core.registers().pc != destination) {
      return false;
    }
    const auto next = core.run_until(20, 1, limited);
    if (next.execution != ExecutionState::yielded || calls != 1 ||
        next.progress != blackfin::Progress{.instructions = 1, .cycles = 1} ||
        core.registers().pc != destination + 2) {
      return false;
    }
    // With only the jump left in the installed span, crossing the cycle
    // deadline must also suppress the lookup.
    core.reset(entry);
    core.install(source, 0);
    calls = 0;
    if (core.run(1).progress.cycles != 1) { return false; }
    const auto crossed = core.run_until(2, 2, limited);
    if (crossed.execution != ExecutionState::yielded || calls != 0 ||
        crossed.progress != blackfin::Progress{.instructions = 1, .cycles = 5} ||
        core.registers().pc != destination) {
      return false;
    }
  }
  return true;
}

bool check_lookup_yield(blackfin::Core &core,
                        const blackfin::NativeImage &source,
                        std::uint32_t destination,
                        const blackfin::NativeImage &target) {
  struct Resolver {
    blackfin::Core &core;
    const blackfin::NativeImage &target;
  } resolver{.core = core, .target = target};

  for (const bool borrow : {false, true}) {
    const blackfin::NativeLookup lookup{.owner = &resolver,
                                        .find =
                                            [](void *owner, std::uint32_t) noexcept {
                                              auto &r = *static_cast<Resolver *>(owner);
                                              r.core.request_yield();
                                              return blackfin::NativeTarget{.image = &r.target,
                                                                            .variant = 4};
                                            },
                                        .images_stable_for_run = borrow};
    core.reset(entry);
    core.install(source, 0);
    const auto stopped = core.run_until(20, 16, lookup);
    if (stopped.execution != ExecutionState::yielded ||
        stopped.progress != blackfin::Progress{.instructions = 2, .cycles = 6} ||
        core.registers().pc != destination) {
      return false;
    }
    // The target must already be installed when we resume without a lookup.
    const auto resumed = core.run(1);
    auto registers = core.registers();
    if (resumed.execution != ExecutionState::yielded ||
        resumed.progress != blackfin::Progress{.instructions = 1, .cycles = 1} ||
        registers.pc != destination + 2 || reg(registers, Register::r0) != 2) {
      return false;
    }
  }
  return true;
}

bool check_overlapping_lookup(blackfin::CodeSelection selection) {
  // The immediate of P0.L = 0x6408 also decodes as R0 += 1 at entry + 2.
  constexpr auto bytes = std::to_array<std::uint8_t>({0x08, 0xe1, 0x08, 0x64, 0x08, 0x64});
  constexpr auto interior = entry + 2U;
  const auto code = std::as_bytes(std::span(bytes));
  const std::array linear{blackfin::CodeSpan{.address = entry, .bytes = code}};
  const std::array alternate{blackfin::CodeSpan{.address = interior, .bytes = code.subspan(2)}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = linear},
                            blackfin::CodeVariant{.id = 1, .spans = alternate}};
  using blackfin::CodeSelection;
  const auto image = blackfin::Core::compile({.identity = "overlap", .variants = variants},
                                             {.selection = selection, .stop_before = std::nullopt});
  if (!image) { return false; }

  struct Resolver {
    const blackfin::NativeImage &image;
    unsigned calls{};
  } resolver{.image = *image};

  const blackfin::NativeLookup lookup{.owner = &resolver,
                                      .find =
                                          [](void *owner, std::uint32_t address) noexcept {
                                            auto &r = *static_cast<Resolver *>(owner);
                                            ++r.calls;
                                            if (address != interior) {
                                              return blackfin::NativeTarget{};
                                            }
                                            return blackfin::NativeTarget{.image = &r.image,
                                                                          .variant = 1};
                                          },
                                      .images_stable_for_run = true};
  blackfin::Core core;
  core.install(*image, 0);
  for (const auto pc : {entry + 1U, interior}) {
    core.reset(pc);
    if (core.run_until(4, 0, lookup).progress != blackfin::Progress{} || resolver.calls != 0) {
      return false;
    }
    const auto result = core.run_until(4, 1, lookup);
    if (selection != CodeSelection::extended_blocks || pc != interior) {
      if (resolver.calls != 0 || result.execution != ExecutionState::fault ||
          result.fault.reason != blackfin::FaultReason::unprepared_entry ||
          result.fault.address != pc || result.progress != blackfin::Progress{}) {
        return false;
      }
      continue;
    }
    if (resolver.calls != 1 || result.execution != ExecutionState::yielded ||
        result.progress != blackfin::Progress{.instructions = 1, .cycles = 1} ||
        core.registers().pc != interior + 2) {
      return false;
    }
    const auto resumed = core.run(1);
    auto registers = core.registers();
    if (resumed.progress != blackfin::Progress{.instructions = 1, .cycles = 1} ||
        registers.pc != interior + 4 || reg(registers, Register::r0) != 2) {
      return false;
    }
  }
  return true;
}

bool check_native_transfer_lookup() {
  constexpr auto destination = entry + 0x10U;
  // R0 = 1; JUMP.S destination
  constexpr auto source = std::to_array<std::uint8_t>({0x08, 0x60, 0x07, 0x20});
  // R0 += 1; R0 += 1
  constexpr auto continuation = std::to_array<std::uint8_t>({0x08, 0x64, 0x08, 0x64});
  const std::array source_span{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(source))}};
  const std::array destination_span{
      blackfin::CodeSpan{.address = destination, .bytes = std::as_bytes(std::span(continuation))}};
  const std::array hidden_entry{blackfin::CodeSpan{
      .address = destination - 2, .bytes = std::as_bytes(std::span(external_event)).first<4>()}};
  const std::array disjoint_spans{source_span.front(), destination_span.front()};
  const std::array sources{blackfin::CodeVariant{.id = 0, .spans = source_span}};
  const std::array destinations{blackfin::CodeVariant{.id = 4, .spans = destination_span},
                                blackfin::CodeVariant{.id = 7, .spans = hidden_entry},
                                blackfin::CodeVariant{.id = 8, .spans = disjoint_spans}};
  const auto first_image =
      blackfin::Core::compile({.identity = "lookup-source", .variants = sources});
  auto second_image =
      blackfin::Core::compile({.identity = "lookup-target", .variants = destinations});
  if (!first_image || !second_image) { return false; }

  struct Resolver {
    blackfin::NativeTarget target;
    std::uint32_t address{};
    unsigned calls{};
    blackfin::Core *snapshot_core{};
    std::optional<blackfin::Snapshot> snapshot;
  } resolver{.target = {.image = &*second_image, .variant = 4}, .snapshot = std::nullopt};

  const blackfin::NativeLookup lookup{.owner = &resolver,
                                      .find = [](void *owner, std::uint32_t address) noexcept {
                                        auto &r = *static_cast<Resolver *>(owner);
                                        r.address = address;
                                        ++r.calls;
                                        if (r.snapshot_core != nullptr && r.calls == 2) {
                                          r.snapshot = r.snapshot_core->save();
                                        }
                                        return r.target;
                                      }};
  blackfin::Core core;
  const auto begin = [&] {
    resolver.address = 0;
    resolver.calls = 0;
    core.reset(entry);
    core.install(*first_image, 0);
  };
  for (const auto variant : {4U, 8U}) {
    begin();
    resolver.target.variant = variant;
    const auto continued = core.run_until(7, 16, lookup);
    auto registers = core.registers();
    if (continued.execution != ExecutionState::yielded ||
        continued.progress != blackfin::Progress{.instructions = 3, .cycles = 7} ||
        resolver.calls != 1 || resolver.address != destination || registers.pc != destination + 2 ||
        reg(registers, Register::r0) != 2) {
      return false;
    }
  }
  resolver.target.variant = 4;
  if (!check_transfer_limits(core, *first_image, lookup, resolver.calls, destination)) {
    return false;
  }
  if (!check_lookup_yield(core, *first_image, destination, *second_image)) { return false; }
  if (!check_lookup_boundaries(core, *first_image, lookup, destination)) { return false; }
  begin();
  const auto at_deadline = core.run_until(6, 16, lookup);
  if (at_deadline.execution != ExecutionState::yielded || resolver.calls != 0 ||
      at_deadline.progress != blackfin::Progress{.instructions = 2, .cycles = 6} ||
      core.registers().pc != destination) {
    return false;
  }
  for (const auto variant : {7U, 9U}) {
    begin();
    resolver.target.variant = variant;
    const auto transfer = core.run_until(20, 16, lookup);
    if (transfer.execution != ExecutionState::transfer || resolver.calls != 1 ||
        transfer.progress != blackfin::Progress{.instructions = 2, .cycles = 6} ||
        core.registers().pc != destination) {
      return false;
    }
  }
  // The final image must survive release of the consumer's handle. A snapshot
  // from within lookup also retains the image active before that transfer.
  begin();
  resolver.target.variant = 4;
  resolver.snapshot_core = &core;
  auto stable_lookup = lookup;
  stable_lookup.images_stable_for_run = true;
  const auto transfer = core.run_until(20, 16, stable_lookup);
  if (transfer.execution != ExecutionState::transfer ||
      transfer.progress != blackfin::Progress{.instructions = 4, .cycles = 8} ||
      resolver.calls != 2 || core.registers().pc != destination + 4) {
    return false;
  }
  *second_image = {};
  const auto retained = core.save();
  if (!resolver.snapshot) { return false; }
  for (const auto *snapshot :
       std::array<const blackfin::Snapshot *, 2>{&retained, &*resolver.snapshot}) {
    core.restore(*snapshot);
    auto registers = core.registers();
    registers.pc = destination + 2;
    core.set_registers(registers);
    const auto resumed = core.run(1);
    registers = core.registers();
    if (resumed.execution != ExecutionState::yielded || resumed.progress.instructions != 1 ||
        reg(registers, Register::r0) != 4) {
      return false;
    }
  }
  return true;
}

bool check_fixed_write_notification() {
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(first)).subspan(2)}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "fixed-stores", .variants = variants});
  if (!image) { return false; }

  struct Observer {
    blackfin::Core *core{};
    alignas(std::uint32_t) std::array<std::byte, 9> backing{};
    std::array<std::byte, 4> stored{};
    std::uint32_t address{};
    blackfin::MemoryWidth width{};
    unsigned writes{};
  } observer;

  blackfin::Io io{.owner = &observer,
                  .on_mapped_write = [](void *owner,
                                        std::uint32_t address,
                                        blackfin::MemoryWidth width) noexcept {
                    auto &state = *static_cast<Observer *>(owner);
                    std::ranges::copy(std::span(state.backing).subspan(1, 4), state.stored.begin());
                    state.address = address;
                    state.width = width;
                    ++state.writes;
                    state.core->request_yield();
                  }};
  constexpr auto first_window = ram_address;
  constexpr auto second_window = ram_address + 0x40;
  constexpr auto last_window = ram_address + 0x80;
  const auto backing = std::span(observer.backing).subspan(1);
  const std::array regions{blackfin::Ram{.first = first_window, .bytes = backing},
                           blackfin::Ram{.first = second_window, .bytes = backing},
                           blackfin::Ram{.first = last_window, .bytes = backing}};
  blackfin::Core core(blackfin::Memory::fixed_mapped(regions), &io);
  observer.core = &core;
  core.reset(entry);
  auto registers = core.registers();
  constexpr auto word = 0x78563412U;
  reg(registers, Register::p0) = last_window;
  reg(registers, Register::r0) = word;
  core.set_registers(registers);
  core.install(*image, 0);
  const auto result = core.run(2);
  constexpr std::array expected{std::byte{0x12}, std::byte{0x34}, std::byte{0x56}, std::byte{0x78}};
  registers = core.registers();
  if (result.execution != ExecutionState::yielded || result.progress.instructions != 1 ||
      registers.pc != entry + 2 || reg(registers, Register::p0) != last_window + 4 ||
      observer.writes != 1 || observer.address != last_window ||
      observer.width != blackfin::MemoryWidth::word || observer.stored != expected ||
      backing[4] != std::byte{0}) {
    return false;
  }
  auto restricted = regions;
  restricted.back().writable = false;
  core.set_memory(blackfin::Memory::fixed_mapped(restricted));
  const auto fault = core.run(2);
  if (fault.execution != ExecutionState::fault || fault.progress.instructions != 0 ||
      fault.fault !=
          blackfin::Fault{.reason = blackfin::FaultReason::memory, .address = entry + 2} ||
      observer.writes != 1 || backing[4] != std::byte{0}) {
    return false;
  }

  io.on_mapped_write = nullptr;
  core.set_memory(blackfin::Memory::fixed_mapped(regions));
  core.set_registers(registers);
  const auto unobserved = core.run(2);
  return unobserved.execution == ExecutionState::transfer &&
         unobserved.progress.instructions == 1 && core.registers().pc == entry + 4 &&
         observer.writes == 1 && std::ranges::equal(backing.subspan(4), expected);
}

bool check_mapped_write_range() {
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(first))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image =
      blackfin::Core::compile({.identity = "mapped-write-range", .variants = variants});
  if (!image) { return false; }

  struct Notification {
    blackfin::Core *core{};
    std::uint32_t address{};
    std::uint32_t pc{};
    std::uint64_t cycles{};
    unsigned count{};
  } notification;

  blackfin::MappedWriteRange watched;
  const blackfin::Io io{.owner = &notification,
                        .on_mapped_write =
                            [](void *owner, std::uint32_t address, blackfin::MemoryWidth) noexcept {
                              auto &received = *static_cast<Notification *>(owner);
                              received.address = address;
                              received.pc = received.core->registers().pc;
                              received.cycles = received.core->progress().cycles;
                              ++received.count;
                            },
                        .mapped_write_range = &watched};
  std::array<std::byte, 8> backing{};
  const std::array regions{blackfin::Ram{.first = ram_address, .bytes = backing}};
  constexpr std::array expected{std::byte{1},
                                std::byte{},
                                std::byte{},
                                std::byte{},
                                std::byte{1},
                                std::byte{},
                                std::byte{},
                                std::byte{}};

  struct Case {
    blackfin::MappedWriteRange range;
    std::uint32_t notified_address{};
  };

  constexpr std::array cases{Case{.range = {.first = ram_address + 3, .end = ram_address + 4},
                                  .notified_address = ram_address},
                             Case{.range = {.first = ram_address + 4, .end = ram_address + 6},
                                  .notified_address = ram_address + 4},
                             Case{.range = {.first = ram_address + 5, .end = ram_address + 5}},
                             Case{.range = {.first = ram_address + 8, .end = ram_address + 12}}};
  for (const auto memory :
       {blackfin::Memory::mapped(regions), blackfin::Memory::fixed_mapped(regions)}) {
    blackfin::Core core(memory, &io);
    core.install(*image, 0);
    for (const auto &test : cases) {
      watched = test.range;
      notification = {.core = &core};
      backing.fill(std::byte{0});
      core.reset(entry);
      auto registers = core.registers();
      reg(registers, Register::p0) = ram_address;
      core.set_registers(registers);
      const auto result = core.run(4);
      const auto count = test.notified_address == 0 ? 0U : 1U;
      const auto cycles = count == 0 ? 0U : 1U + ((test.notified_address - ram_address) / 4);
      if (result.execution != ExecutionState::transfer ||
          result.progress != blackfin::Progress{.instructions = 3, .cycles = 3} ||
          notification.count != count || notification.address != test.notified_address ||
          notification.pc != (count == 0 ? 0U : entry + (2 * cycles)) ||
          notification.cycles != cycles || backing != expected) {
        return false;
      }
    }
    core.reset(entry);
    auto registers = core.registers();
    reg(registers, Register::p0) = ram_address + 1;
    core.set_registers(registers);
    const auto fault = core.run(4);
    registers = core.registers();
    if (fault.execution != ExecutionState::fault ||
        fault.progress != blackfin::Progress{.instructions = 1, .cycles = 1} ||
        fault.fault != blackfin::Fault{.reason = blackfin::FaultReason::misaligned_store,
                                       .address = entry + 2} ||
        reg(registers, Register::r0) != 1 || backing != expected || notification.count != 0) {
      return false;
    }
  }
  constexpr auto write_watch_end = ram_address + expected.size();
  watched = {.first = ram_address, .end = write_watch_end};
  auto unobserved = regions;
  unobserved[0].notify_writes = false;
  for (const auto memory :
       {blackfin::Memory::mapped(unobserved), blackfin::Memory::fixed_mapped(unobserved)}) {
    blackfin::Core core(memory, &io);
    core.install(*image, 0);
    core.reset(entry);
    notification = {.core = &core};
    backing.fill(std::byte{});
    auto registers = core.registers();
    reg(registers, Register::p0) = ram_address;
    core.set_registers(registers);
    const auto result = core.run(4);
    if (result.execution != ExecutionState::transfer ||
        result.progress != blackfin::Progress{.instructions = 3, .cycles = 3} ||
        notification.count != 0 || backing != expected) {
      return false;
    }
  }
  return true;
}

bool check_mapped_access_range(bool use_ram_page_table) {
  // R0 = 1; [P0++] = R0; [P0] = R0; R1 = [P1];
  constexpr auto code =
      std::to_array<std::uint8_t>({0x08, 0x60, 0x00, 0x92, 0x00, 0x93, 0x09, 0xa0});
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(code))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile(
      {.identity = "mapped-access", .variants = variants},
      {.stop_before = std::nullopt, .use_ram_page_table = use_ram_page_table});
  if (!image) { return false; }

  struct Observation {
    std::uint32_t address;
    blackfin::MemoryWidth width;
    std::uint64_t cycle;
    std::byte old_value;
    bool operator==(const Observation &) const = default;
  };

  struct Observer {
    blackfin::Core *core{};
    std::array<std::byte, 8> bytes{};
    std::array<Observation, 2> observations{};
    std::size_t count{};
    blackfin::MappedRange range{};
  } observer;

  constexpr auto replacement = 0xa5U;
  const blackfin::Io io{
      .owner = &observer,
      .before_mapped_access =
          [](void *owner, std::uint32_t address, blackfin::MemoryWidth width) noexcept {
            auto &state = *static_cast<Observer *>(owner);
            if (state.count == state.observations.size() || address != ram_address) {
              std::abort();
            }
            state.observations[state.count++] = {.address = address,
                                                 .width = width,
                                                 .cycle = state.core->progress().cycles,
                                                 .old_value = state.bytes.front()};
            state.bytes.front() = std::byte{replacement};
            // Change a live bound while this native image is running.
            state.range = {.first = ram_address, .end = ram_address + 1};
          }};
  const std::array regions{blackfin::Ram{.first = ram_address,
                                         .bytes = observer.bytes,
                                         .notify_writes = false,
                                         .access_range = &observer.range}};
  constexpr std::array expected{Observation{.address = ram_address,
                                            .width = blackfin::MemoryWidth::word,
                                            .cycle = 1,
                                            .old_value = std::byte{0}},
                                Observation{.address = ram_address,
                                            .width = blackfin::MemoryWidth::word,
                                            .cycle = 3,
                                            .old_value = std::byte{1}}};
  for (const auto memory :
       {blackfin::Memory::mapped(regions), blackfin::Memory::fixed_mapped(regions)}) {
    blackfin::Core core(memory, &io);
    core.install(*image, 0);
    for (const auto active : {true, false}) {
      observer = {.core = &core,
                  .range = {.first = ram_address + 3, .end = ram_address + (active ? 4 : 3)}};
      core.reset(entry);
      auto registers = core.registers();
      reg(registers, Register::p0) = ram_address;
      reg(registers, Register::p1) = ram_address;
      core.set_registers(registers);
      const auto result = core.run(5);
      registers = core.registers();
      if (result.execution != ExecutionState::transfer ||
          result.progress != blackfin::Progress{.instructions = 4, .cycles = 4} ||
          observer.count != (active ? expected.size() : 0) ||
          (active && observer.observations != expected) ||
          reg(registers, Register::r1) != (active ? replacement : 1U) ||
          observer.bytes[4] != std::byte{1}) {
        return false;
      }
    }
  }
  return true;
}

bool check_mixed_width_entries() {
  constexpr auto word_boundary = 128U;
  constexpr auto long_start = word_boundary - 2;
  constexpr auto long_instruction_bytes = 4;
  // NOPs surround a four-byte instruction whose second halfword starts a new word of the index.
  std::array<std::uint8_t, word_boundary + 4> code{};
  std::ranges::copy(std::span(external_event).first<long_instruction_bytes>(),
                    std::span(code).subspan<long_start>().begin());
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(code))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image =
      blackfin::Core::compile({.identity = "mixed-width-entry", .variants = variants});
  if (!image) { return false; }

  blackfin::Core core;
  core.install(*image, 0);
  if (!image->accepts_entry({.variant = 0, .address = entry + long_start}) ||
      !image->accepts_entry({.variant = 0, .address = entry + word_boundary + 2})) {
    return false;
  }
  core.reset(entry + long_start);
  if (core.run(1).execution != ExecutionState::yielded ||
      core.registers().pc != entry + word_boundary + 2 ||
      core.run(1).execution != ExecutionState::yielded) {
    return false;
  }
  const std::array bad_entries{entry + word_boundary, entry + long_start + 1};
  for (const auto address : bad_entries) {
    if (image->accepts_entry({.variant = 0, .address = address})) { return false; }
    core.reset(address);
    const auto fault = core.run(1);
    if (fault.execution != ExecutionState::fault || fault.progress.instructions != 0 ||
        fault.fault != blackfin::Fault{.reason = blackfin::FaultReason::unprepared_entry,
                                       .address = address}) {
      return false;
    }
  }
  core.reset(entry + code.size());
  return core.run(1).execution == ExecutionState::transfer;
}

bool check_external_interrupt_before_resuming() {
  constexpr auto interrupted = 0x1032U;
  constexpr auto handler_entry = 0x1040U;
  constexpr auto handler_return = 0x1042U;
  constexpr auto handler_size = 4U;
  constexpr auto event = 10U;
  constexpr auto event_bit = 1U << event;
  const auto code = std::as_bytes(std::span(external_event));
  const std::array spans{blackfin::CodeSpan{.address = entry, .bytes = code}};
  const std::array handler{blackfin::CodeSpan{
      .address = handler_entry, .bytes = code.subspan(handler_entry - entry, handler_size)}};
  const std::array prefix{blackfin::CodeSpan{.address = entry, .bytes = code.first<4>()}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans},
                            blackfin::CodeVariant{.id = 1, .spans = handler},
                            blackfin::CodeVariant{.id = 2, .spans = prefix}};
  const auto image =
      blackfin::Core::compile({.identity = "external-interrupt", .variants = variants});
  if (!image) { return false; }
  blackfin::Core core;
  core.reset(entry);
  core.install(*image, 0);
  // IVG10 is masked at reset. STI unmasks it, but the reset handler
  // still has priority until its RTI restores the user PC.
  core.latch_interrupt(event);
  constexpr auto before_rti = 9U;
  constexpr auto rti_offset = 30U;
  if (core.run(before_rti).progress.instructions != before_rti ||
      core.state().events.latched != event_bit || (core.state().events.mask & event_bit) == 0 ||
      core.registers().pc != entry + rti_offset) {
    return false;
  }
  if (core.run(1).progress.instructions != 1 || core.registers().pc != handler_entry ||
      core.state().events.latched != 0 ||
      core.registers().values[static_cast<std::size_t>(Register::reti)] != interrupted - 2) {
    return false;
  }
  core.reset(entry);
  core.install(*image, 0);
  if (core.run(16).execution != ExecutionState::waiting || core.registers().pc != interrupted) {
    return false;
  }
  core.latch_interrupt(event);
  if (core.run(1).execution != ExecutionState::waiting) { return false; }
  core.resume_from_stop();
  if (core.run(0).progress.instructions != 0 || core.state().events.latched != event_bit ||
      core.registers().pc != interrupted) {
    return false;
  }

  const auto pending = core.save();
  core.install(*image, 1);
  const auto dispatched = core.run(1);
  auto registers = core.registers();
  if (dispatched.progress.instructions != 1 || registers.pc != handler_return ||
      reg(registers, Register::reti) != interrupted || reg(registers, Register::r0) != event_bit ||
      reg(registers, Register::r2) != 1 || core.state().events.latched != 0) {
    return false;
  }
  // Neither PC is covered. Resolve only the interrupt vector and execute
  // exactly one handler instruction, just as with the preinstalled handler.
  const auto expected = core.state();
  core.restore(pending);
  core.install(*image, 2);

  struct Resolver {
    const blackfin::NativeImage *image;
    std::uint32_t requested{};
    unsigned calls{};
  } resolver{.image = &*image};

  const blackfin::NativeLookup lookup{.owner = &resolver,
                                      .find =
                                          [](void *owner, std::uint32_t address) noexcept {
                                            auto &request = *static_cast<Resolver *>(owner);
                                            request.requested = address;
                                            ++request.calls;
                                            return blackfin::NativeTarget{.image = request.image,
                                                                          .variant = 1};
                                          },
                                      .images_stable_for_run = true};
  const auto resolved = core.run_until(expected.progress.cycles, 2, lookup);
  if (resolver.calls != 1 || resolver.requested != handler_entry ||
      resolved.progress != dispatched.progress || core.state() != expected) {
    return false;
  }
  if (core.run(1).progress.instructions != 1 || core.registers().pc != interrupted) {
    return false;
  }
  core.install(*image, 0);
  const auto retired = core.run(1);
  registers = core.registers();
  if (retired.progress.instructions != 1 || registers.pc != interrupted + 2 ||
      reg(registers, Register::r0) != event_bit + 1 || reg(registers, Register::r2) != 1) {
    return false;
  }
  // An invalid entry inside a prepared span faults before the pending interrupt is taken.
  registers.pc = entry + 2;
  core.set_registers(registers);
  core.latch_interrupt(event);
  const auto fault = core.run(1);
  return fault.fault.reason == blackfin::FaultReason::unprepared_entry &&
         fault.fault.address == registers.pc && core.state().events.latched == event_bit;
}

bool check_interrupt_latched_by_read() {
  constexpr auto read_pc = 0x1030U;
  constexpr auto handler_pc = 0x1040U;
  constexpr auto event = 10U;
  constexpr auto startup = 10U;
  auto code = external_event;
  std::ranges::copy(std::span(second).first<2>(), code.begin() + (read_pc - entry));
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(code))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image =
      blackfin::Core::compile({.identity = "interrupt-from-read", .variants = variants});
  if (!image) { return false; }

  struct ReadInterrupt {
    blackfin::Core *core{};
  } peripheral;

  const blackfin::Io io{.owner = &peripheral,
                        .read = [](void *context, auto address, auto width, auto &value) noexcept {
                          if (address != io_address || width != blackfin::MemoryWidth::word) {
                            return false;
                          }
                          static_cast<ReadInterrupt *>(context)->core->latch_interrupt(event);
                          value = io_value;
                          return true;
                        }};
  blackfin::Core core(blackfin::Memory::external(), &io);
  peripheral.core = &core;
  core.reset(entry);
  auto registers = core.registers();
  reg(registers, Register::p1) = io_address;
  core.set_registers(registers);
  core.install(*image, 0);

  if (core.run(startup).execution != ExecutionState::yielded || core.registers().pc != read_pc) {
    return false;
  }
  const auto deadline = core.progress().cycles + 1;
  const auto result = core.run_until(deadline);
  registers = core.registers();
  constexpr auto bit = 1U << event;
  return result.execution == ExecutionState::yielded &&
         result.progress == blackfin::Progress{.instructions = 1, .cycles = 1} &&
         core.progress().cycles == deadline && registers.pc == handler_pc &&
         reg(registers, Register::r1) == io_value &&
         reg(registers, Register::reti) == read_pc + 2 && (core.state().events.active & bit) != 0 &&
         core.state().events.latched == 0;
}

}

int main() try {
  if (!run_images_after_compile_threads_exit() || !run_image() || !check_variant_selection() ||
      !check_sparse_variant(SpanLayout::independent) || !check_sparse_variant(SpanLayout::linked) ||
      !check_sparse_variant(SpanLayout::widely_separated) || !reject_invalid_memory() ||
      !check_memory_fault_and_rebind() || !check_fixed_reads_and_mapped_relocation(false) ||
      !check_fixed_reads_and_mapped_relocation(true) || !check_short_guards() ||
      !check_trailing_return() || !check_register_deadline_without_ram() ||
      !check_guarded_read_prefix() || !check_intermediate_state_at_read() ||
      !check_native_transfer_lookup() ||
      !check_overlapping_lookup(blackfin::CodeSelection::complete_spans) ||
      !check_overlapping_lookup(blackfin::CodeSelection::basic_blocks) ||
      !check_overlapping_lookup(blackfin::CodeSelection::extended_blocks) ||
      !check_fixed_write_notification() || !check_mapped_write_range() ||
      !check_mapped_access_range(false) || !check_mapped_access_range(true) ||
      !check_mixed_width_entries() || !check_external_interrupt_before_resuming() ||
      !check_interrupt_latched_by_read()) {
    std::cerr << "Blackfin public Core or Memory contract failed\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
} catch (const std::exception &error) {

  std::cerr << error.what() << '\n';
  return EXIT_FAILURE;
}

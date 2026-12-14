// SPDX-License-Identifier: GPL-3.0-only
#include "blackfin/core.hpp"
#include "blackfin/memory.hpp"
#include "measurement.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <iostream>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>

namespace blackfin::bench {
namespace {

constexpr std::uint32_t entry = 0x1000;
constexpr std::uint32_t stack = 0x2000;
constexpr std::size_t stack_size = 256;
constexpr std::uint32_t initial_sp = stack + stack_size;
constexpr std::uint32_t register_pattern = 0xfedc0000U;
constexpr auto sp = static_cast<std::size_t>(Register::sp);
constexpr std::size_t saved_registers = 14;
constexpr std::uint64_t full_laps = 4'000'000;
constexpr std::uint64_t check_laps = 1000;
constexpr std::uint64_t instructions_per_lap = 4;
constexpr std::uint64_t cycles_per_lap = 31;

// Push R7:R0 and P5:P0, pop the same set, increment R0 and jump back.
constexpr std::array<std::uint8_t, 8> program{0xc0, 0x05, 0x80, 0x05, 0x08, 0x64, 0xfd, 0x2f};

struct Notifications {
  std::uint64_t count{};
  bool verify_order{};
  bool incorrect{};

  static void receive(void *owner, std::uint32_t address, MemoryWidth width) noexcept {
    auto &trace = *static_cast<Notifications *>(owner);
    if (trace.verify_order) {
      const auto offset = static_cast<std::uint32_t>(trace.count % saved_registers);
      trace.incorrect |= width != MemoryWidth::word || address != initial_sp - 4U * (offset + 1U);
    }
    ++trace.count;
  }
};

std::uint32_t read_word(std::span<const std::byte, 4> bytes) {
  std::uint32_t word{};
  for (unsigned i = 0; i < bytes.size(); ++i) {
    word |= std::to_integer<std::uint32_t>(bytes[i]) << (8U * i);
  }
  return word;
}

void check_partial_push(const NativeImage &image) {
  std::array<std::byte, 16> data{};
  const std::array regions{
      Ram{.first = initial_sp - static_cast<std::uint32_t>(data.size()), .bytes = data}};
  Core core(Memory::fixed_mapped(regions));
  core.reset(entry);
  core.install(image, 0);
  auto registers = core.registers();
  registers.values[sp] = initial_sp;
  for (std::size_t index = 0; index < saved_registers; ++index) {
    registers.values[index] = static_cast<std::uint32_t>(register_pattern + index);
  }
  core.set_registers(registers);
  const auto result = core.run(1);
  if (result.execution != ExecutionState::fault || result.fault.reason != FaultReason::memory ||
      result.progress.instructions != 0 || core.registers().values[sp] != initial_sp) {
    throw std::runtime_error("Crossing stack push did not fault after its writable prefix");
  }
  for (std::size_t index = 0; index < data.size() / 4; ++index) {
    const auto offset = data.size() - (4 * (index + 1));
    const auto saved = read_word(std::span<const std::byte, 4>(data.data() + offset, 4));
    if (saved != registers.values[index]) {
      throw std::runtime_error("Crossing stack push lost a preceding write");
    }
  }
}

enum class Observation : std::uint8_t { outside_watch, unobserved, watched };

void measure(const NativeImage &image, Observation mode, bool check) {
  std::array<std::byte, stack_size> data{};
  const std::array regions{
      Ram{.first = stack, .bytes = data, .notify_writes = mode != Observation::unobserved}};
  const MappedWriteRange range{.first = stack,
                               .end = mode == Observation::outside_watch ? 0 : initial_sp};
  Notifications trace{.verify_order = check};
  const Io io{
      .owner = &trace, .on_mapped_write = Notifications::receive, .mapped_write_range = &range};
  Core core(Memory::fixed_mapped(regions), &io);
  core.reset(entry);
  core.install(image, 0);
  auto registers = core.registers();
  registers.values[sp] = initial_sp;
  for (std::size_t index = 1; index < saved_registers; ++index) {
    registers.values[index] = static_cast<std::uint32_t>(register_pattern + index);
  }
  core.set_registers(registers);
  const auto laps = check ? check_laps : full_laps;
  Counters counters;
  counters.start();
  const auto start = std::chrono::steady_clock::now();
  const auto result = core.run(instructions_per_lap * laps);
  const auto duration = std::chrono::duration<double>(std::chrono::steady_clock::now() - start);
  const auto counts = counters.stop();

  const auto expected_writes = mode == Observation::watched ? saved_registers * laps : 0;
  const auto observed = core.registers();
  if (result.execution != ExecutionState::yielded ||
      result.progress !=
          Progress{.instructions = instructions_per_lap * laps, .cycles = cycles_per_lap * laps} ||
      observed.pc != entry || observed.values[sp] != initial_sp || observed.values[0] != laps ||
      trace.count != expected_writes || trace.incorrect) {
    throw std::runtime_error("Unexpected stack transfer result");
  }
  for (std::size_t index = 0; index < saved_registers; ++index) {
    const auto offset = stack_size - (4 * (index + 1));
    const auto saved = read_word(std::span<const std::byte, 4>(data.data() + offset, 4));
    const auto expected = index == 0 ? laps - 1 : registers.values[index];
    const auto final_value = index == 0 ? laps : registers.values[index];
    if (saved != expected || observed.values[index] != final_value) {
      throw std::runtime_error("Stack words or restored registers differ");
    }
  }
  if (check) { return; }
  constexpr std::array names{"direct", "unobserved", "watched"};
  std::cout << std::format(
      "{},{},{:.6f},", names[static_cast<std::size_t>(mode)], laps, duration.count());
  if (counts) {
    std::cout << std::format("{:.3f},{:.3f}",
                             counts->instructions / static_cast<double>(laps),
                             counts->cycles / static_cast<double>(laps));
  } else {
    std::cout << "NA,NA";
  }
  std::cout << '\n';
}

}
}

int main(int argc, char **argv) try {
  using namespace blackfin;
  using namespace blackfin::bench;
  bool check{};
  bool use_ram_page_table{};
  for (const auto *arg : std::span(argv, static_cast<std::size_t>(argc)).subspan(1)) {
    if (std::string_view(arg) == "--check") {
      check = true;
    } else if (std::string_view(arg) == "--paged") {
      use_ram_page_table = true;
    } else {
      throw std::runtime_error("Usage: blackfin-stack [--check] [--paged]");
    }
  }
  const std::array spans{CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(program))}};
  const std::array variants{CodeVariant{.id = 0, .spans = spans}};
  const auto image =
      Core::compile({.identity = "stack-save-restore", .variants = variants},
                    {.stop_before = std::nullopt, .use_ram_page_table = use_ram_page_table});
  if (!image) { throw std::runtime_error(image.error().detail); }
  if (!check) { std::cout << "mode,laps,seconds,host_instructions_per_lap,host_cycles_per_lap\n"; }
  if (check) { check_partial_push(*image); }
  for (const auto observation :
       {Observation::outside_watch, Observation::unobserved, Observation::watched}) {
    measure(*image, observation, check);
  }
} catch (const std::exception &error) {

  std::cerr << error.what() << '\n';
  return 1;
}

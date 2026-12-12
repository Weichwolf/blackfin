// SPDX-License-Identifier: GPL-3.0-only
#include "blackfin/core.hpp"
#include "measurement.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace blackfin::bench {
namespace {
constexpr auto first = 0x1000U;
constexpr auto short_target = first + 16;
constexpr auto long_target = first + 32;
constexpr auto full_blocks = 5'000'000U;
constexpr auto check_blocks = 1000U;
constexpr auto jump_cycles = 5U;

struct Images {
  NativeImage forward;
  NativeImage backward;
  std::uint32_t second;
  std::uint32_t increments;
};

constexpr std::size_t prefix_size = 8;
constexpr std::array<std::uint8_t, 2> increment{0x08, 0x64};

constexpr auto with_prefix(std::array<std::uint8_t, 2> jump) {
  std::array<std::uint8_t, 2 * (prefix_size + 1)> bytes{};
  for (std::size_t index = 0; index < prefix_size; ++index) {
    bytes[2 * index] = increment[0];
    bytes[(2 * index) + 1] = increment[1];
  }
  bytes[2 * prefix_size] = jump[0];
  bytes.back() = jump[1];
  return bytes;
}

NativeImage
prepare(std::uint32_t address, std::span<const std::uint8_t> code, bool interior, bool secondary) {
  // Enter after an extra R0 += 1. Executing it would invalidate the final count.
  std::vector<std::uint8_t> extended;
  if (interior) {
    extended.assign(increment.begin(), increment.end());
    extended.insert(extended.end(), code.begin(), code.end());
    code = extended;
    address -= 2;
  }
  const std::array spans{CodeSpan{.address = address, .bytes = std::as_bytes(code)}};
  // The other variant has no jump. Selecting it by mistake cannot finish a lap.
  const std::array alternate{
      CodeSpan{.address = address, .bytes = std::as_bytes(std::span(increment))}};
  const std::array variants{CodeVariant{.id = 1, .spans = alternate},
                            CodeVariant{.id = 0, .spans = spans}};
  const auto selected = std::span<const CodeVariant>(variants).subspan(secondary ? 0 : 1);
  auto result = Core::compile({.identity = "transfer", .variants = selected});
  if (!result) { throw std::runtime_error(result.error().detail); }
  return std::move(*result);
}

NativeTarget lookup(void *owner, std::uint32_t pc) noexcept {
  const auto &images = *static_cast<const Images *>(owner);
  if (pc == first) { return {.image = &images.forward}; }
  if (pc == images.second) { return {.image = &images.backward}; }
  return {};
}

void measure(Images &images, bool borrow, bool check, bool masked) {
  const std::uint64_t blocks = check ? check_blocks : full_blocks;
  const auto block_cycles = images.increments + jump_cycles;
  const auto instructions = (images.increments + 1) * blocks;
  Core core;
  core.reset(first);
  core.install(images.forward, 0);
  constexpr auto event = 10U;
  if (masked) { core.latch_interrupt(event); }
  const NativeLookup resolver{.owner = &images, .find = lookup, .images_stable_for_run = borrow};
  Counters counters;
  using Clock = std::chrono::steady_clock;
  counters.start();
  const auto start = Clock::now();
  const auto result = core.run_until(block_cycles * blocks, instructions + blocks, resolver);
  const auto elapsed = std::chrono::duration<double>(Clock::now() - start).count();
  const auto counts = counters.stop();
  const auto regs = core.registers();
  if (result.execution != ExecutionState::yielded ||
      result.progress != Progress{.instructions = instructions, .cycles = block_cycles * blocks} ||
      core.state().events.latched != (masked ? 1U << event : 0U) || regs.pc != first ||
      regs.values[static_cast<std::size_t>(Register::r0)] != images.increments * blocks) {
    throw std::runtime_error("Unexpected native transfer result");
  }
  if (check) { return; }
  std::cout << std::format("{},{},{:.6f},", borrow ? "borrow" : "retain", blocks, elapsed);
  if (counts) {
    std::cout << std::format("{:.3f},{:.3f}",
                             counts->instructions / static_cast<double>(blocks),
                             counts->cycles / static_cast<double>(blocks));
  } else {
    std::cout << ',';
  }
  std::cout << '\n';
}
}
}

int main(int argc, char **argv) {
  using namespace blackfin::bench;
  try {
    const auto args = std::span(argv, static_cast<std::size_t>(argc)).subspan(1);
    bool check = false;
    bool prefix = false;
    bool masked = false;
    bool interior = false;
    bool secondary = false;
    for (const auto *arg : args) {
      if (std::string_view(arg) == "--check") {
        check = true;
      } else if (std::string_view(arg) == "--prefix") {
        prefix = true;
      } else if (std::string_view(arg) == "--masked") {
        masked = true;
      } else if (std::string_view(arg) == "--interior") {
        interior = true;
      } else if (std::string_view(arg) == "--secondary") {
        secondary = true;
      } else {
        throw std::runtime_error(
            "Usage: blackfin-transfers [--check] [--prefix] [--masked] [--interior] [--secondary]");
      }
    }
    // One or eight R0 += 1 instructions followed by JUMP.S to the other image.
    constexpr auto forward = std::to_array<std::uint8_t>({0x08, 0x64, 0x07, 0x20});
    constexpr auto backward = std::to_array<std::uint8_t>({0x08, 0x64, 0xf7, 0x2f});
    constexpr auto long_forward = with_prefix({0x08, 0x20});
    constexpr auto long_backward = with_prefix({0xe8, 0x2f});
    Images images =
        prefix ? Images{.forward = prepare(first, long_forward, interior, secondary),
                        .backward = prepare(long_target, long_backward, interior, secondary),
                        .second = long_target,
                        .increments = prefix_size}
               : Images{.forward = prepare(first, forward, interior, secondary),
                        .backward = prepare(short_target, backward, interior, secondary),
                        .second = short_target,
                        .increments = 1};
    if (!check) {
      std::cout << "mode,blocks,seconds,host_instructions_per_block,host_cycles_per_block\n";
    }
    for (const bool borrow : {false, true}) { measure(images, borrow, check, masked); }
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}

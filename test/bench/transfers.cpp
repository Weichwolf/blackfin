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

namespace blackfin::bench {
namespace {
constexpr auto first = 0x1000U;
constexpr auto second = first + 16;
constexpr auto full_blocks = 5'000'000U;
constexpr auto check_blocks = 1000U;
constexpr auto block_cycles = 6U;
using Images = std::array<NativeImage, 2>;
using Code = std::array<std::uint8_t, 4>;

NativeImage prepare(std::uint32_t address, const Code &code) {
  const std::array spans{CodeSpan{.address = address, .bytes = std::as_bytes(std::span(code))}};
  const std::array variants{CodeVariant{.id = 0, .spans = spans}};
  auto result = Core::compile({.identity = "transfer", .variants = variants});
  if (!result) { throw std::runtime_error(result.error().detail); }
  return std::move(*result);
}

NativeTarget lookup(void *owner, std::uint32_t pc) noexcept {
  if (pc != first && pc != second) { return {}; }
  const auto &images = *static_cast<const Images *>(owner);
  return {.image = &images[pc == first ? 0 : 1], .variant = 0};
}

void measure(Images &images, bool borrow, bool check) {
  const std::uint64_t blocks = check ? check_blocks : full_blocks;
  Core core;
  core.reset(first);
  core.install(images.front(), 0);
  const NativeLookup resolver{.owner = &images, .find = lookup, .images_stable_for_run = borrow};
  Counters counters;
  using Clock = std::chrono::steady_clock;
  counters.start();
  const auto start = Clock::now();
  const auto result = core.run_until(block_cycles * blocks, 3 * blocks, resolver);
  const auto elapsed = std::chrono::duration<double>(Clock::now() - start).count();
  const auto counts = counters.stop();
  const auto regs = core.registers();
  if (result.execution != ExecutionState::yielded ||
      result.progress != Progress{.instructions = 2 * blocks, .cycles = block_cycles * blocks} ||
      regs.pc != first || regs.values[static_cast<std::size_t>(Register::r0)] != blocks) {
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
    const bool check = argc == 2 && std::string_view(argv[1]) == "--check";
    if (argc != 1 && !check) { throw std::runtime_error("Usage: blackfin-transfers [--check]"); }
    // R0 += 1 followed by JUMP.S to the other image.
    constexpr Code forward{0x08, 0x64, 0x07, 0x20};
    constexpr Code backward{0x08, 0x64, 0xf7, 0x2f};
    Images images{prepare(first, forward), prepare(second, backward)};
    if (!check) {
      std::cout << "mode,blocks,seconds,host_instructions_per_block,host_cycles_per_block\n";
    }
    for (const bool borrow : {false, true}) { measure(images, borrow, check); }
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}

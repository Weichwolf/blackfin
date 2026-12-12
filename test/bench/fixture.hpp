// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "blackfin/core.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace blackfin::bench {

constexpr std::uint32_t entry = 0x1000;
constexpr std::uint32_t irq_entry = 0x1800;
constexpr std::uint8_t irq_source = 10;
constexpr std::uint32_t ram_start = 0x2000;
constexpr std::uint64_t event_period = 4096;
constexpr std::uint64_t run_period = 256;

constexpr auto cycle_counter_enable = 2U;

enum class Kernel : std::uint8_t { fir, biquads, fft, control, copy, event_fir };

struct Result {
  std::vector<std::int32_t> samples;
  std::vector<std::uint32_t> words;
  std::array<std::int32_t, 8> delays{};
  std::uint32_t checksum{};
  std::uint32_t state{};
  std::uint32_t last_handler{};
  bool operator==(const Result &) const = default;
};

struct Fixture {
  Kernel kernel;
  std::string_view name;
  std::span<const std::uint8_t> program;
  std::uint32_t repetitions{};
  std::uint32_t output{};
  std::uint32_t stack_top{};
  Registers registers;
  std::vector<std::uint32_t> ram;
  std::vector<std::int32_t> input;

  [[nodiscard]] bool events() const noexcept { return kernel == Kernel::event_fir; }

  [[nodiscard]] Result result() const;
  void reference(Result &result) const;
  void validate(std::span<const std::uint32_t> observed,
                const State &state,
                const Result &expected,
                std::uint64_t interrupts) const;
};

Fixture fixture(Kernel kernel, bool short_run);
void validate_q15(const Fixture &fixture, const Result &result);
void set_register(Registers &registers, Register reg, std::uint32_t value) noexcept;
[[nodiscard]] std::uint32_t read_register(const Registers &registers, Register reg) noexcept;

}

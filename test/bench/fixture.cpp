// SPDX-License-Identifier: GPL-3.0-only
#include "fixture.hpp"

#include "blackfin/core.hpp"
#include "fft.hpp"
#include "program.hpp"
#include "reference.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <format>
#include <llvm/ADT/ArrayRef.h>
#include <llvm/Support/SHA256.h>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace blackfin::bench {
namespace {

constexpr std::uint32_t word_bytes = sizeof(std::uint32_t);
constexpr std::uint32_t taps = 64;
constexpr std::uint32_t block_samples = 1024;
constexpr std::uint32_t full_samples = 256 * block_samples;
constexpr std::uint32_t fft_size = 256;
constexpr std::uint32_t copy_words = 4096;
constexpr std::uint32_t seed = 0x243f6a88;
constexpr std::int32_t scale = 32768;
constexpr std::uint32_t sample_input = ram_start;
constexpr std::uint32_t sample_coefficients = 0x110000;
constexpr std::uint32_t sample_delays = 0x111000;
constexpr std::uint32_t sample_stack = 0x113000;
constexpr std::uint32_t sample_output = 0x120000;
constexpr std::uint32_t fft_permutation = 0x2400;
constexpr std::uint32_t fft_schedule = 0x2800;
constexpr std::uint32_t fft_work = 0x6000;
constexpr std::uint32_t fft_output = 0x7000;
constexpr std::uint32_t control_stack = 0x2800;
constexpr std::uint32_t control_state = 3;
constexpr std::uint32_t control_checksum = 0x2468ace0U;
constexpr std::array<std::int32_t, biquad_coefficient_count> filter_coefficients{
    8192, 4096, 2048, -16384, 4096, 16384, -8192, 4096, 8192,   4096,
    4096, 8192, 4096, -24576, 8192, 16384, 8192,  4096, -16384, 8192};
constexpr std::array<std::int32_t, 8> initial_delays{
    32767, -32768, -32768, 32767, 24576, -16384, -24576, 16384};

constexpr auto fir_coefficients = [] {
  std::array<std::int32_t, taps> coefficients{};
  constexpr auto coefficient_step = 17;
  constexpr auto coefficient_period = 31;
  for (std::int32_t index = 0; index < static_cast<std::int32_t>(taps); ++index) {
    coefficients[static_cast<std::size_t>(index)] =
        ((index * coefficient_step) % coefficient_period - (coefficient_period / 2)) * 32;
  }
  return coefficients;
}();

std::size_t at(std::uint32_t address) noexcept {
  return (address - ram_start) / word_bytes;
}

std::uint32_t guest_address(std::uint32_t base, std::uint32_t index) noexcept {
  return base + (index * word_bytes);
}

Fixture make_fixture(Kernel kernel,
                     std::string_view name,
                     std::span<const std::uint8_t> program,
                     std::uint32_t repetitions,
                     std::uint32_t end) {
  Fixture data{.kernel = kernel,
               .name = name,
               .program = program,
               .repetitions = repetitions,
               .registers = {},
               .ram = std::vector<std::uint32_t>(at(end)),
               .input = {}};
  data.registers.pc = entry;
  set_register(data.registers, Register::p3, repetitions);
  return data;
}

void signed_words(std::span<std::uint32_t> output, std::span<const std::int32_t> input) {
  std::ranges::transform(
      input, output.begin(), [](std::int32_t word) { return static_cast<std::uint32_t>(word); });
}

Fixture filter_fixture(Kernel kernel, bool short_run) {
  const auto count = short_run ? block_samples : full_samples;
  const auto biquads = kernel == Kernel::biquads;
  std::string_view name = "K1";
  if (biquads) { name = "K2"; }
  if (kernel == Kernel::event_fir) { name = "K6"; }
  const auto code = biquads ? std::span<const std::uint8_t>(k2_program) : k1_program;
  auto data = make_fixture(kernel, name, code, count, guest_address(sample_output, count));
  data.output = sample_output;
  data.stack_top = sample_stack;
  const auto history = biquads ? 0U : taps - 1;
  data.input.resize(count + history);
  auto random = seed;
  for (std::uint32_t index = 0; index < count; ++index) {
    constexpr auto lcg_multiplier = 1664525U;
    constexpr auto lcg_increment = 1013904223U;
    random = (random * lcg_multiplier) + lcg_increment;
    auto sample = (static_cast<std::int32_t>(random >> 16) - scale) / 2;
    constexpr auto pulse_interval = 97U;
    if (index % pulse_interval == 0) { sample = scale - 1; }
    if (index % pulse_interval == 1) { sample = -scale; }
    data.input[history + index] = sample;
  }
  signed_words(data.ram, data.input);
  auto coefficients = std::span(data.ram).subspan(at(sample_coefficients));
  if (biquads) {
    // The guest streams the coefficients in the order used by its two updates.
    for (std::size_t offset = 0; offset < filter_coefficients.size(); offset += 5) {
      const auto source = std::span(filter_coefficients).subspan(offset, 5);
      const std::array reordered{source[0], source[1], source[3], source[2], source[4]};
      signed_words(coefficients.subspan(offset, 5), reordered);
    }
    signed_words(std::span(data.ram).subspan(at(sample_delays)), initial_delays);
  } else {
    signed_words(coefficients, fir_coefficients);
  }
  set_register(data.registers, Register::p0, guest_address(sample_input, history));
  set_register(data.registers, Register::p1, sample_coefficients);
  set_register(data.registers, Register::p2, sample_output);
  set_register(data.registers, Register::p4, sample_delays);
  set_register(data.registers, Register::sp, data.stack_top);
  return data;
}

std::uint32_t reverse_byte(std::uint32_t value) noexcept {
  constexpr auto alternating_bits = 0x55U;
  constexpr auto alternating_pairs = 0x33U;
  value = ((value & alternating_bits) << 1) | ((value >> 1) & alternating_bits);
  value = ((value & alternating_pairs) << 2) | ((value >> 2) & alternating_pairs);
  return ((value & 0x0fU) << 4) | ((value >> 4) & 0x0fU);
}

Fixture fft_fixture(bool short_run) {
  const auto transforms = short_run ? 2U : 512U;
  auto data = make_fixture(
      Kernel::fft, "K3", k3_program, transforms, guest_address(fft_output, transforms * fft_size));
  data.output = fft_output;
  for (std::uint32_t index = 0; index < fft_size; ++index) {
    const auto real = ((index * 97U + 13U) & 4095U) - 2048U;
    const auto imag = ((index * 53U + 7U) & 4095U) - 2048U;
    constexpr auto low_half = (1U << 16) - 1;
    data.ram[index] = (real & low_half) | (imag << 16);
    data.ram[at(fft_permutation) + index] = guest_address(fft_work, reverse_byte(index));
  }
  auto position = at(fft_schedule);
  for (std::uint32_t width = 2; width <= fft_size; width *= 2) {
    for (std::uint32_t group = 0; group < fft_size; group += width) {
      for (std::uint32_t index = 0; index < width / 2; ++index) {
        data.ram[position++] = guest_address(fft_work, group + index);
        data.ram[position++] = guest_address(fft_work, group + index + (width / 2));
        data.ram[position++] = fft_twiddles[index * fft_size / width];
      }
    }
  }
  set_register(data.registers, Register::p0, ram_start);
  set_register(data.registers, Register::p1, fft_permutation);
  set_register(data.registers, Register::p2, fft_schedule);
  set_register(data.registers, Register::i0, fft_output);
  set_register(data.registers, Register::i1, fft_work);
  return data;
}

Fixture control_fixture(bool short_run) {
  auto data = make_fixture(
      Kernel::control, "K4", k4_program, short_run ? 1024U : 1048576U, control_stack + word_bytes);
  data.stack_top = control_stack;
  constexpr auto first_handler = entry + 0x40U;
  constexpr auto handlers = 8U;
  for (std::uint32_t index = 0; index < handlers; ++index) {
    data.ram[index] = guest_address(first_handler, index);
  }
  set_register(data.registers, Register::p1, ram_start);
  set_register(data.registers, Register::sp, data.stack_top);
  set_register(data.registers, Register::r0, control_state);
  set_register(data.registers, Register::r1, control_checksum);
  return data;
}

Fixture copy_fixture(bool short_run) {
  const auto destination = guest_address(ram_start, copy_words);
  auto data = make_fixture(Kernel::copy,
                           "K5",
                           k5_program,
                           short_run ? 2U : 1024U,
                           guest_address(destination, copy_words));
  data.output = destination;
  constexpr auto word_multiplier = 0x9e3779b9U;
  constexpr auto word_bias = 0x01234567U;
  constexpr auto rotate_mask = (word_bytes * 8) - 1;
  for (std::uint32_t index = 0; index < copy_words; ++index) {
    data.ram[index] = (index * word_multiplier) ^
                      std::rotl(index + word_bias, static_cast<int>(index & rotate_mask));
  }
  set_register(data.registers, Register::p0, ram_start);
  set_register(data.registers, Register::p1, destination);
  set_register(data.registers, Register::p2, copy_words);
  return data;
}

Progress expected_progress(const Fixture &fixture, std::uint64_t interrupts) {
  const auto repetitions = static_cast<std::uint64_t>(fixture.repetitions);
  // Counts follow the authored kernel loops and the core's nominal instruction costs.
  switch (fixture.kernel) {
    case Kernel::fir:
    case Kernel::event_fir: {
      constexpr auto instructions_per_sample = 206U;
      constexpr auto startup_and_idle = 16U;
      constexpr auto interrupt_instructions = 4U;
      constexpr auto interrupt_cycles = 8U;
      constexpr auto startup_extra_cycles = 6U;
      const auto foreground = startup_and_idle + (repetitions * instructions_per_sample);
      return {.instructions = foreground + (interrupts * interrupt_instructions),
              .cycles = foreground + startup_extra_cycles + (interrupts * interrupt_cycles)};
    }
    case Kernel::biquads: {
      constexpr auto startup_and_idle = 10U;
      constexpr auto instructions_per_sample = 207U;
      const auto retired = startup_and_idle + (repetitions * instructions_per_sample);
      return {.instructions = retired, .cycles = retired};
    }
    case Kernel::fft: {
      constexpr auto setup_and_loop_end = 16U;
      constexpr auto permute_and_save = 5U * fft_size;
      constexpr auto instructions_per_butterfly = 29U;
      constexpr auto butterflies = 8U * fft_size / 2;
      const auto retired = 2 + (repetitions * (setup_and_loop_end + permute_and_save +
                                               (instructions_per_butterfly * butterflies)));
      return {.instructions = retired, .cycles = retired};
    }
    case Kernel::control: {
      constexpr auto instructions_per_transition = 26U;
      constexpr auto cycles_per_transition = 46U;
      return {.instructions = 2 + (repetitions * instructions_per_transition),
              .cycles = 2 + (repetitions * cycles_per_transition)};
    }
    case Kernel::copy: {
      constexpr auto instructions_per_word = 3U;
      constexpr auto pass_overhead = 4U;
      const auto retired =
          5 + (repetitions * (pass_overhead + (instructions_per_word * copy_words)));
      return {.instructions = retired, .cycles = retired};
    }
  }
  std::unreachable();
}

void require_digest(std::span<const std::int32_t> words, std::string_view expected) {
  llvm::SHA256 digest;
  for (const auto word : words) {
    auto little = static_cast<std::uint32_t>(word);
    if constexpr (std::endian::native == std::endian::big) { little = std::byteswap(little); }
    digest.update(llvm::ArrayRef(reinterpret_cast<const std::uint8_t *>(&little), word_bytes));
  }
  std::string actual;
  for (const auto byte : digest.final()) { actual += std::format("{:02x}", byte); }
  if (actual != expected) { throw std::runtime_error("Reference violates common Q1.15 digest"); }
}

}

void set_register(Registers &registers, Register reg, std::uint32_t value) noexcept {
  registers.values[static_cast<std::size_t>(reg)] = value;
}

std::uint32_t read_register(const Registers &registers, Register reg) noexcept {
  return registers.values[static_cast<std::size_t>(reg)];
}

Fixture fixture(Kernel kernel, bool short_run) {
  switch (kernel) {
    case Kernel::fir:
    case Kernel::biquads:
    case Kernel::event_fir: return filter_fixture(kernel, short_run);
    case Kernel::fft: return fft_fixture(short_run);
    case Kernel::control: return control_fixture(short_run);
    case Kernel::copy: return copy_fixture(short_run);
  }
  std::unreachable();
}

Result Fixture::result() const {
  Result value;
  switch (kernel) {
    case Kernel::fir:
    case Kernel::biquads:
    case Kernel::event_fir: value.samples.resize(repetitions); break;
    case Kernel::fft: value.words.resize(static_cast<std::size_t>(repetitions) * fft_size); break;
    case Kernel::copy: value.words.resize(copy_words); break;
    case Kernel::control: break;
  }
  return value;
}

void Fixture::reference(Result &result) const {
  switch (kernel) {
    case Kernel::fir:
    case Kernel::event_fir: fir(input, fir_coefficients, result.samples); break;
    case Kernel::biquads:
      result.delays = biquad(input, filter_coefficients, result.samples).delays;
      break;
    case Kernel::fft: fft(ram.data(), fft_twiddles, result.words); break;
    case Kernel::control: {
      const auto value =
          control(repetitions,
                  {.state = control_state, .accumulator = control_checksum, .last_handler = 0});
      result.state = value.state;
      result.checksum = value.accumulator;
      result.last_handler = value.last_handler;
      break;
    }
    case Kernel::copy:
      result.checksum =
          copy(ram.data(), result.words.data(), {.words = copy_words, .repetitions = repetitions});
      break;
  }
}

void Fixture::validate(std::span<const std::uint32_t> observed,
                       const State &state,
                       const Result &expected,
                       std::uint64_t interrupts) const {
  const auto progress = expected_progress(*this, interrupts);
  if (state.progress != progress) {
    throw std::runtime_error(std::format("{} expected {} instructions and {} cycles, got {} and {}",
                                         name,
                                         progress.instructions,
                                         progress.cycles,
                                         state.progress.instructions,
                                         state.progress.cycles));
  }
  if (events()) {
    constexpr auto interrupt_cycles = std::uint64_t{8};
    const auto foreground = expected_progress(*this, 0).cycles;
    const auto scheduled = (foreground - 1) / (event_period - interrupt_cycles);
    if (interrupts != scheduled) { throw std::runtime_error("K6 scheduler event count disagrees"); }
  }
  auto memory = ram;
  if (!expected.samples.empty()) {
    signed_words(std::span(memory).subspan(at(output)), expected.samples);
  }
  if (!expected.words.empty()) {
    std::ranges::copy(expected.words, memory.begin() + static_cast<std::ptrdiff_t>(at(output)));
  }
  if (kernel == Kernel::biquads) {
    signed_words(std::span(memory).subspan(at(sample_delays)), expected.delays);
  } else if (kernel == Kernel::fft) {
    const auto final = std::span(expected.words).last(fft_size);
    std::ranges::copy(final, memory.begin() + static_cast<std::ptrdiff_t>(at(fft_work)));
  } else if (kernel == Kernel::control) {
    constexpr auto transition_return = entry + 0x0c;
    memory[at(stack_top - word_bytes)] = transition_return;
  } else if (events()) {
    // The interrupt saves the ASTAT value of the latest interrupted instruction here.
    memory[at(stack_top - word_bytes)] = observed[at(stack_top - word_bytes)];
  }
  const auto difference = std::ranges::mismatch(memory, observed);
  if (difference.in1 != memory.end() || difference.in2 != observed.end()) {
    const auto offset = static_cast<std::size_t>(difference.in1 - memory.begin());
    throw std::runtime_error(std::format("{} mismatch at {:#x}: expected {:#x}, read {:#x}",
                                         name,
                                         ram_start + (offset * word_bytes),
                                         memory[offset],
                                         observed[offset]));
  }
  const auto &regs = state.registers;
  // The kernels never write CCEN or read CYCLES to refresh the high latch.
  const auto counter = [](const Registers &values) {
    return (std::uint64_t{values.cycles_high} << 32U) | read_register(values, Register::cycles);
  };
  const auto enabled = (read_register(registers, Register::syscfg) & cycle_counter_enable) != 0;
  if (counter(regs) != counter(registers) + (enabled ? progress.cycles : 0) ||
      read_register(regs, Register::cycles2) != read_register(registers, Register::cycles2)) {
    throw std::runtime_error(std::format("{} cycle counter or read latch disagrees", name));
  }
  if ((kernel == Kernel::control || kernel == Kernel::copy) &&
      read_register(regs, Register::r1) != expected.checksum) {
    throw std::runtime_error(std::format("{} checksum disagrees", name));
  }
  if (kernel == Kernel::control && (read_register(regs, Register::r0) != expected.state ||
                                    read_register(regs, Register::r2) != expected.last_handler ||
                                    read_register(regs, Register::sp) != stack_top)) {
    throw std::runtime_error("K4 state, handler or return stack disagrees");
  }
  if (events() && (read_register(regs, Register::r7) != interrupts || state.events.latched != 0)) {
    throw std::runtime_error("K6 interrupt delivery disagrees");
  }
}

void validate_q15(const Fixture &fixture, const Result &result) {
  if (result.samples.size() != full_samples) { return; }
  if (fixture.kernel == Kernel::biquads) {
    require_digest(result.samples,
                   "b598303fc1e7736b8ee0bc5175afe8baf38d6d9ef81f833f79724ab5a0a785ba");
    require_digest(result.delays,
                   "c013f34a4563d1948b54c15f1d7ebc48337af2792c24968c43f1a98e1e063c35");
  } else {
    require_digest(result.samples,
                   "01e342abb432c2b44339220d04d3376c55ec4ae30cb71ca783c7db9d3639c81b");
  }
}

}

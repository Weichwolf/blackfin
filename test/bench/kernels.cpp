// SPDX-License-Identifier: GPL-3.0-only
#include "blackfin/core.hpp"
#include "blackfin/memory.hpp"
#include "fixture.hpp"
#include "measurement.hpp"
#include "program.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <iostream>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace blackfin::bench {
namespace {

using Clock = std::chrono::steady_clock;
constexpr auto variant = 0U;
constexpr auto instruction_limit = std::uint64_t{120'000'000};
constexpr auto minimum_retired = std::uint64_t{10'000'000};

struct Preparation {
  NativeImage image;
  double compile_seconds;
  double load_seconds;
  std::size_t artifact_bytes;
};

struct Sample {
  double seconds{};
  std::optional<Counts> counters;
};

double seconds(Clock::time_point start) {
  return std::chrono::duration<double>(Clock::now() - start).count();
}

Preparation prepare(const Fixture &data) {
  const std::array spans{
      CodeSpan{.address = entry, .bytes = std::as_bytes(data.program)},
      CodeSpan{.address = irq_entry, .bytes = std::as_bytes(std::span(irq_program))}};
  const auto count = data.kernel == Kernel::fir || data.events() ? spans.size() : 1;
  const std::array variants{CodeVariant{.id = variant, .spans = std::span(spans).first(count)}};
  const CodeImage code{.identity = data.name, .variants = variants};
  const CompileOptions options{.stop_before = {}, .retain_artifact = true};
  const auto compile_start = Clock::now();
  auto compiled = Core::compile(code, options);
  const auto compile_time = seconds(compile_start);
  if (!compiled) {
    throw std::runtime_error(std::format("{} preparation at {:#x}: {}",
                                         data.name,
                                         compiled.error().address,
                                         compiled.error().detail));
  }
  const auto artifact = compiled->artifact();
  const auto load_start = Clock::now();
  auto loaded = Core::load(code, options, artifact);
  const auto load_time = seconds(load_start);
  if (!loaded || loaded->report().native_bytes != compiled->report().native_bytes) {
    throw std::runtime_error(std::format("{} could not restore its native artifact", data.name));
  }
  return {.image = std::move(*loaded),
          .compile_seconds = compile_time,
          .load_seconds = load_time,
          .artifact_bytes = artifact.size()};
}

void check_stop(const Fixture &fixture, const RunResult &result) {
  if (result.execution == ExecutionState::waiting) { return; }
  throw std::runtime_error(std::format("{} stopped at {:#x}, state {}, retired {}, cycles {}",
                                       fixture.name,
                                       result.fault.address,
                                       static_cast<unsigned>(result.execution),
                                       result.progress.instructions,
                                       result.progress.cycles));
}

std::uint64_t run(Core &core, const Fixture &fixture) {
  if (!fixture.events()) {
    check_stop(fixture, core.run(instruction_limit));
    return 0;
  }
  auto next_interrupt = event_period;
  std::uint64_t interrupts{};
  for (auto deadline = run_period; core.progress().instructions < instruction_limit;
       deadline += run_period) {
    const auto result = core.run_until(deadline);
    if (result.execution == ExecutionState::waiting) { return interrupts; }
    if (result.execution != ExecutionState::yielded) { check_stop(fixture, result); }
    if (core.progress().cycles >= next_interrupt) {
      core.latch_interrupt(irq_source);
      ++interrupts;
      next_interrupt += event_period;
    }
  }
  throw std::runtime_error("K6 exceeded its instruction limit");
}

void little_endian(std::span<std::uint32_t> storage) {
  if constexpr (std::endian::native == std::endian::big) {
    std::ranges::transform(
        storage, storage.begin(), [](auto value) { return std::byteswap(value); });
  }
}

std::string counter_value(std::optional<double> value) {
  return value ? std::format("{:.3f}", *value) : "NA";
}

void measure(const Fixture &fixture, bool check, bool short_run, Counters *counters) {
  const auto preparation = prepare(fixture);
  auto expected = fixture.result();
  fixture.reference(expected);
  validate_q15(fixture, expected);
  auto actual = fixture.result();
  std::vector<std::uint32_t> memory(fixture.ram.size());
  Core core(
      Memory::window({.first = ram_start, .bytes = std::as_writable_bytes(std::span(memory))}));
  core.install(preparation.image, variant);
  const auto guest = [&] {
    std::ranges::copy(fixture.ram, memory.begin());
    little_endian(memory);
    core.reset(entry);
    core.set_registers(fixture.registers);
    if (counters != nullptr) { counters->start(); }
    const auto start = Clock::now();
    const auto interrupts = run(core, fixture);
    const auto elapsed = seconds(start);
    auto counts = counters == nullptr ? std::nullopt : counters->stop();
    little_endian(memory);
    fixture.validate(memory, core.state(), expected, interrupts);
    return std::pair(Sample{.seconds = elapsed, .counters = counts}, interrupts);
  };

  const auto [warm, interrupts] = guest();
  const auto progress = core.progress();
  if (!short_run && progress.instructions < minimum_retired) {
    throw std::runtime_error(
        std::format("{} retired fewer than ten million guest instructions", fixture.name));
  }
  if (check) {
    std::cout << std::format("{} checked {} instructions, {} cycles, {} interrupts\n",
                             fixture.name,
                             progress.instructions,
                             progress.cycles,
                             interrupts);
    return;
  }

  constexpr auto trials = 3U;
  std::array<Sample, trials> guest_trials;
  std::array<double, trials> reference_trials{};
  for (std::size_t i = 0; i < trials; ++i) {
    const auto [measured, observed_irqs] = guest();
    if (progress != core.progress() || interrupts != observed_irqs) {
      throw std::runtime_error("Guest progress varied between runs");
    }
    guest_trials[i] = measured;
    const auto start = Clock::now();
    fixture.reference(actual);
    reference_trials[i] = seconds(start);
    if (actual != expected) { throw std::runtime_error("Portable result varied between runs"); }
  }
  std::ranges::sort(guest_trials, {}, &Sample::seconds);
  std::ranges::sort(reference_trials);
  const auto &median = guest_trials[trials / 2];
  const auto retired = static_cast<double>(progress.instructions);
  const auto counts = median.counters;
  const auto host_instructions =
      counts ? std::optional(counts->instructions / retired) : std::nullopt;
  const auto host_cycles = counts ? std::optional(counts->cycles / retired) : std::nullopt;
  std::cout << std::format("{},{},{},{},{:.6f},{:.6f},{:.0f},{:.3f},{},{},{:.6f},{:.6f},{},{}\n",
                           fixture.name,
                           progress.instructions,
                           progress.cycles,
                           interrupts,
                           median.seconds,
                           reference_trials[trials / 2],
                           retired / median.seconds,
                           median.seconds / reference_trials[trials / 2],
                           counter_value(host_instructions),
                           counter_value(host_cycles),
                           preparation.compile_seconds,
                           preparation.load_seconds,
                           preparation.image.report().native_bytes,
                           preparation.artifact_bytes);
}

}
}

int main(int argc, char *argv[]) {
  using namespace blackfin::bench;
  constexpr std::array workloads{
      Kernel::fir, Kernel::biquads, Kernel::fft, Kernel::control, Kernel::copy, Kernel::event_fir};
  try {
    std::string_view selected = "all";
    bool check = false;
    bool short_run = false;
    bool count_cycles = false;
    for (auto *argument : std::span(argv, static_cast<std::size_t>(argc)).subspan(1)) {
      const std::string_view option(argument);
      if (option == "--check" || option == "--full-check") {
        check = true;
        short_run = option == "--check";
      } else if (option == "--ccen") {
        count_cycles = true;
      } else {
        selected = option;
      }
    }
    const auto kernel_names = std::to_array<std::string_view>({"K1", "K2", "K3", "K4", "K5", "K6"});
    if (selected != "all" && std::ranges::find(kernel_names, selected) == kernel_names.end()) {
      throw std::runtime_error(
          "Usage: blackfin-kernels [all|K1|K2|K3|K4|K5|K6] [--ccen] [--check|--full-check]");
    }
    std::optional<Counters> counters;
    if (!check) {
      counters.emplace();
      if (!counters->available()) { std::cerr << "Host hardware counters unavailable\n"; }
      std::cout
          << "kernel,guest_instructions,guest_cycles,interrupts,guest_seconds,reference_seconds,"
             "guest_instructions_per_second,guest_over_reference,host_instructions_per_guest,"
             "host_cycles_per_guest,compile_seconds,artifact_load_seconds,native_bytes,artifact_"
             "bytes\n";
    }
    for (std::size_t i = 0; i < workloads.size(); ++i) {
      if (selected == "all" || selected == kernel_names[i]) {
        auto workload = fixture(workloads[i], short_run);
        if (count_cycles) {
          auto &regs = workload.registers;
          set_register(regs,
                       blackfin::Register::syscfg,
                       read_register(regs, blackfin::Register::syscfg) | cycle_counter_enable);
          // Exercise low-word carry even on the short verification workloads.
          constexpr auto initial_low = 0xfffffff0U;
          set_register(regs, blackfin::Register::cycles, initial_low);
        }
        measure(workload, check, short_run, counters ? &*counters : nullptr);
      }
    }
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}

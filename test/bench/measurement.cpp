// SPDX-License-Identifier: GPL-3.0-only
#include "measurement.hpp"

#include <optional>

#if defined(__linux__)
#include <array>
#include <cstdint>
#include <linux/perf_event.h>
#include <stdexcept>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace blackfin::bench {

#if defined(__linux__)
namespace {

struct CounterRead {
  std::uint64_t size;
  std::uint64_t enabled;
  std::uint64_t running;
  std::array<std::uint64_t, 2> values;
};

CounterRead read_group(int descriptor) {
  CounterRead data{};
  if (::read(descriptor, &data, sizeof(data)) != sizeof(data) || data.size != data.values.size()) {
    throw std::runtime_error("Cannot read the hardware-counter group");
  }
  return data;
}

}
#endif

Counters::Counters() {
#if defined(__linux__)
  perf_event_attr event{};
  event.size = sizeof(event);
  event.type = PERF_TYPE_HARDWARE;
  event.config = PERF_COUNT_HW_INSTRUCTIONS;
  event.disabled = 1;
  event.exclude_kernel = 1;
  event.exclude_hv = 1;
  event.read_format =
      PERF_FORMAT_GROUP | PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING;
  instructions_ =
      static_cast<int>(::syscall(SYS_perf_event_open, &event, 0, -1, -1, PERF_FLAG_FD_CLOEXEC));
  if (instructions_ < 0) { return; }
  event.config = PERF_COUNT_HW_CPU_CYCLES;
  cycles_ = static_cast<int>(
      ::syscall(SYS_perf_event_open, &event, 0, -1, instructions_, PERF_FLAG_FD_CLOEXEC));
#endif
}

Counters::~Counters() {
#if defined(__linux__)
  if (cycles_ >= 0) { ::close(cycles_); }
  if (instructions_ >= 0) { ::close(instructions_); }
#endif
}

void Counters::start() {
#if defined(__linux__)
  if (!available()) { return; }
  if (::ioctl(instructions_, PERF_EVENT_IOC_RESET, PERF_IOC_FLAG_GROUP) != 0) {
    throw std::runtime_error("Cannot reset the hardware-counter group");
  }
  const auto before = read_group(instructions_);
  enabled_before_ = before.enabled;
  running_before_ = before.running;
  if (::ioctl(instructions_, PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP) != 0) {
    throw std::runtime_error("Cannot start the hardware-counter group");
  }
#endif
}

std::optional<Counts> Counters::stop() const {
#if defined(__linux__)
  if (!available()) { return std::nullopt; }
  if (::ioctl(instructions_, PERF_EVENT_IOC_DISABLE, PERF_IOC_FLAG_GROUP) != 0) {
    throw std::runtime_error("Cannot stop the hardware-counter group");
  }
  const auto after = read_group(instructions_);
  const auto running = after.running - running_before_;
  if (running == 0) { return std::nullopt; }
  const auto scale =
      static_cast<double>(after.enabled - enabled_before_) / static_cast<double>(running);
  return Counts{.instructions = scale * static_cast<double>(after.values[0]),
                .cycles = scale * static_cast<double>(after.values[1])};
#else
  return std::nullopt;
#endif
}

}

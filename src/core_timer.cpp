// SPDX-License-Identifier: GPL-3.0-only
#include "core_timer.hpp"

#include "blackfin/core.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>

namespace blackfin {
namespace {

constexpr auto power = 1U;
constexpr auto enable = 1U << 1U;
constexpr auto autoreload = 1U << 2U;
constexpr auto expired = 1U << 3U;
constexpr auto control_mask = power | enable | autoreload;
constexpr auto running_mask = power | enable;

std::uint64_t cycles_per_tick(const CoreTimer &timer) noexcept {
  return static_cast<std::uint64_t>(timer.scale) + 1U;
}

std::uint64_t duration(const CoreTimer &timer, std::uint32_t count) noexcept {
  return cycles_per_tick(timer) * std::max(count, 1U);
}

std::uint32_t count_at(const CoreTimer &timer, std::uint64_t cycles) noexcept {
  if (timer.deadline == CoreTimer::stopped) { return timer.count; }
  const auto tick = cycles_per_tick(timer);
  const auto remaining = timer.deadline - cycles;
  return static_cast<std::uint32_t>((remaining + tick - 1U) / tick);
}

void write_control(State &state, std::uint32_t value) noexcept {
  auto &timer = state.timer;
  const auto cycles = state.progress.cycles;
  const bool was_enabled = (timer.control & running_mask) == running_mask;
  timer.control = (value & control_mask) | (timer.control & value & expired);
  const bool enabled = (timer.control & running_mask) == running_mask;
  if (enabled == was_enabled) { return; }
  if (enabled) {
    timer.deadline = cycles + duration(timer, timer.count);
  } else {
    timer.count = count_at(timer, cycles);
    timer.deadline = CoreTimer::stopped;
  }
}

void write_scale(State &state, std::uint8_t scale) noexcept {
  auto &timer = state.timer;
  if (scale == timer.scale) { return; }
  const auto cycles = state.progress.cycles;
  const bool running = timer.deadline != CoreTimer::stopped;
  if (running) { timer.count = count_at(timer, cycles); }
  timer.scale = scale;
  if (running) { timer.deadline = cycles + duration(timer, timer.count); }
}

}

bool timer_address(std::uint32_t address) noexcept {
  return address - static_cast<std::uint32_t>(TimerRegister::control) < 4U * sizeof(std::uint32_t);
}

std::optional<std::uint32_t> read_timer(const State &state, std::uint32_t address) noexcept {
  const auto &timer = state.timer;
  switch (static_cast<TimerRegister>(address)) {
    case TimerRegister::control: return timer.control;
    case TimerRegister::period: return timer.period;
    case TimerRegister::scale: return timer.scale;
    case TimerRegister::count: return count_at(timer, state.progress.cycles);
    default: return std::nullopt;
  }
}

bool write_timer(State &state, TimerRegister reg, std::uint32_t value) noexcept {
  auto &timer = state.timer;
  switch (reg) {
    case TimerRegister::control: write_control(state, value); return true;
    case TimerRegister::scale: write_scale(state, static_cast<std::uint8_t>(value)); return true;
    case TimerRegister::period:
    case TimerRegister::count:
      if (timer.deadline == CoreTimer::stopped) {
        if (reg == TimerRegister::period || !timer.initialized) { timer.period = value; }
        timer.count = value;
        timer.initialized = true;
      }
      return true;
    default: return false;
  }
}

void advance_timer(State &state) noexcept {
  auto &timer = state.timer;
  const auto cycles = state.progress.cycles;
  if (cycles < timer.deadline || timer.deadline == CoreTimer::stopped) { return; }

  timer.control |= expired;
  state.events.latched |= 1U << timer_event;
  if ((timer.control & autoreload) == 0) {
    timer.count = 0;
    timer.deadline = CoreTimer::stopped;
    return;
  }

  const auto period = duration(timer, timer.period);
  timer.deadline = cycles + period - (cycles - timer.deadline) % period;
}

}

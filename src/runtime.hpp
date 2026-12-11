// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "blackfin/core.hpp"
#include "blackfin/memory.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace blackfin {

enum class BusOperation : std::uint8_t {
  write_halfword,
  write_word,
  core_sync,
  write_byte,
  system_sync
};

struct RamReadWindow {
  const std::byte *bytes{};
  std::uint64_t first{};
  std::uint64_t last{};
};

using RamReadWindows = std::array<RamReadWindow, 3>;

struct Bus {
  const RamReadWindows *read_windows{};
  void *context{};
  bool (*access)(void *, BusOperation, std::uint32_t address, std::uint32_t value) noexcept {};
  // Provide the requested little-endian value in the low bits and return true on success.
  bool (*read)(void *, MemoryWidth, std::uint32_t address, std::uint32_t &value) noexcept {};
};

enum class Stop : std::uint8_t {
  completed,
  wrong_entry,
  misaligned_store,
  bus_fault,
  misaligned_target,
  illegal_supervisor_resource,
  misaligned_load,
  idle,
  yielded,
};

enum class RuntimeOperation : std::uint8_t {
  write_halfword,
  write_word,
  core_sync,
  require_supervisor,
  disable_interrupts,
  enable_interrupts,
  raise_interrupt,
  return_interrupt,
  unmask_after_push,
  service_interrupts,
  write_byte,
  system_sync,
  read_byte,
  read_halfword,
  read_word,
  mask_after_pop,
};

struct Runtime {
  State &state;
  const Bus &bus;

  static std::uint64_t dispatch(void *context,
                                std::uint32_t operation,
                                std::uint32_t address,
                                std::uint32_t value) noexcept;
};

[[nodiscard]] inline bool interrupt_service_due(const State &state) noexcept {
  return state.events.latched != 0 || state.progress.cycles >= state.timer.deadline;
}

Stop service_interrupts(State &state) noexcept;

}

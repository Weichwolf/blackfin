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

struct RamWindow {
  std::byte *bytes{};
  const MappedRange *access_range{};
  std::uint32_t first{};
  std::array<std::uint32_t, 3> end_offsets{};
  bool notify_writes{};
};

using RamWindows = std::array<RamWindow, 3>;
static_assert(sizeof(RamWindows) == (sizeof(RamWindow) * RamWindows{}.size()));

constexpr auto native_page_shift = 16U;
using NativePageOffsets = std::array<std::uint8_t, std::size_t{1} << (32 - native_page_shift)>;

struct NativeReads {
  RamWindows windows{};
  std::array<RegisterRead, 3> registers{};
  RamWindow disabled{};
  NativePageOffsets page_offsets{};
};

struct NativeWrites {
  RamWindows windows{};
  const Io *io{};
  RamWindow disabled{};
  NativePageOffsets page_offsets{};
};

struct Bus {
  const NativeReads *native_reads{};
  const NativeWrites *native_writes{};
  const State *native_state{};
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
  // A masked event stays in ILAT. Timer expiry must still update TCOUNT and ILAT.
  return (state.events.latched & state.events.mask) != 0 ||
         state.progress.cycles >= state.timer.deadline;
}

Stop service_interrupts(State &state) noexcept;

}

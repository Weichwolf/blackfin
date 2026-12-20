// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "blackfin/memory.hpp"
#include "runtime.hpp"

namespace blackfin {

class MemoryBus {
public:
  explicit MemoryBus(Memory memory, const Io *io, const State *native_state = nullptr) noexcept;

  [[nodiscard]] Bus bindings() noexcept;

  void set_memory(Memory memory) noexcept;

private:
  [[nodiscard]] const Ram *find(std::uint32_t address, MemoryWidth width) const noexcept;
  void observe_access(const Ram &ram, MemoryWidth width, std::uint32_t address) const noexcept;
  [[nodiscard]] bool
  read(MemoryWidth width, std::uint32_t address, std::uint32_t &value) const noexcept;
  [[nodiscard]] bool
  write(MemoryWidth width, std::uint32_t address, std::uint32_t value) const noexcept;
  [[nodiscard]] bool
  access(BusOperation operation, std::uint32_t address, std::uint32_t value) const noexcept;

  Memory memory_;
  NativeReads native_reads_;
  NativeWrites native_writes_;
  const Io *io_;
  const State *native_state_;
  std::uint32_t first_mapped_{};
  std::uint64_t end_mapped_{};
};

}

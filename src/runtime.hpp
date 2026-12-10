// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "blackfin/execution.hpp"

#include <cstdint>

namespace blackfin {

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
};

struct Runtime {
  State &state;
  const Bus &bus;

  static std::uint32_t dispatch(void *context,
                                std::uint32_t operation,
                                std::uint32_t address,
                                std::uint32_t value) noexcept;
};

Stop service_interrupts(State &state) noexcept;

}

// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "blackfin/core.hpp"

#include <cstdint>
#include <optional>

namespace blackfin {

inline constexpr auto timer_event = 6;

enum class TimerRegister : std::uint32_t {
  control = 0xffe03000,
  period = 0xffe03004,
  scale = 0xffe03008,
  count = 0xffe0300c,
};

[[nodiscard]] constexpr bool timer_address(std::uint32_t address) noexcept {
  return address - static_cast<std::uint32_t>(TimerRegister::control) < 4U * sizeof(std::uint32_t);
}

[[nodiscard]] std::optional<std::uint32_t> read_timer(const State &state,
                                                      std::uint32_t address) noexcept;
bool write_timer(State &state, TimerRegister reg, std::uint32_t value) noexcept;
// The timer must be running and its deadline must have been reached.
void expire_timer(State &state) noexcept;

}

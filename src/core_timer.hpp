// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "blackfin/core.hpp"

#include <cstdint>
#include <optional>

namespace blackfin {

inline constexpr auto timer_event = 6;

[[nodiscard]] bool timer_address(std::uint32_t address) noexcept;
[[nodiscard]] std::optional<std::uint32_t> read_timer(const State &state,
                                                      std::uint32_t address) noexcept;
bool write_timer(State &state, std::uint32_t address, std::uint32_t value) noexcept;
void advance_timer(State &state) noexcept;

}

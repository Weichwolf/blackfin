// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "blackfin/decode.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>

namespace blackfin {

struct CoreEvents {
  static constexpr std::uint32_t reset_mask = 0x1f;
  static constexpr std::uint32_t reset_active = 0x12;

  std::array<std::uint32_t, 16> vectors{};
  std::uint32_t override_to_reset{};
  std::uint32_t mask{reset_mask};
  std::uint32_t active{reset_active};
  std::uint32_t latched{};
  std::uint32_t supervisor_sp{};
};

struct State {
  std::array<std::uint32_t, static_cast<std::size_t>(Register::reti) + 1> registers = [] {
    std::array<std::uint32_t, static_cast<std::size_t>(Register::reti) + 1> values{};
    constexpr auto reset_system_config = 0x30U;
    values[static_cast<std::size_t>(Register::syscfg)] = reset_system_config;
    return values;
  }();
  std::uint32_t pc{};
  CoreEvents events{};
};

enum class BusOperation : std::uint8_t {
  write_halfword,
  write_word,
  core_sync,
  write_byte,
  system_sync
};

struct Bus {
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
};

struct PreparationError {
  std::uint32_t address;
  std::string detail;
};

class PreparedBlock {
public:
  PreparedBlock(PreparedBlock &&) noexcept;
  PreparedBlock &operator=(PreparedBlock &&) noexcept;
  ~PreparedBlock();

  // Prepare and link the instructions in a contiguous guest address range.
  // A transfer outside the prepared instructions returns completed with PC set
  // to the destination. An exit at the end of the range has the same contract.
  [[nodiscard]] static std::expected<PreparedBlock, PreparationError>
  prepare(std::uint32_t address, std::span<const std::byte> bytes);

  // On a fault, PC identifies the instruction and the caller may
  // inspect the architectural effects of the preceding instructions. On IDLE,
  // PC is the continuation. The consumer resumes it after a modeled wakeup.
  [[nodiscard]] Stop run(State &state, const Bus &bus = {}) const noexcept;

private:
  struct Implementation;
  explicit PreparedBlock(std::unique_ptr<Implementation> implementation) noexcept;
  std::unique_ptr<Implementation> implementation_;
};

}

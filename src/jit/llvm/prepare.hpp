// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "blackfin/core.hpp"
#include "runtime.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>

namespace blackfin {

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
  [[nodiscard]] bool contains(std::uint32_t address) const noexcept;
  [[nodiscard]] std::uint64_t native_size() const noexcept;
  [[nodiscard]] Stop run_from(State &state,
                              const Bus &bus,
                              std::uint64_t &remaining,
                              const std::uint8_t &yield,
                              std::uint64_t cycle_budget) const noexcept;
  friend class Core;

  struct Implementation;
  explicit PreparedBlock(std::unique_ptr<Implementation> implementation) noexcept;
  std::unique_ptr<Implementation> implementation_;
};

}

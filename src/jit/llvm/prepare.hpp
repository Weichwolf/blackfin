// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "blackfin/core.hpp"
#include "runtime.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace llvm {
class MemoryBuffer;
}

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
  prepare(std::uint32_t address,
          std::span<const std::byte> bytes,
          std::vector<std::byte> *object_bytes = nullptr);
  [[nodiscard]] static std::expected<PreparedBlock, PreparationError>
  load(CodeSpan code, std::span<const std::byte> object);
  [[nodiscard]] static const std::expected<std::string, std::string> &artifact_target();
  [[nodiscard]] std::uint64_t native_size() const noexcept;
  [[nodiscard]] bool accepts_entry(std::uint32_t address) const noexcept;

  // On a fault, PC identifies the instruction and the caller may
  // inspect the architectural effects of the preceding instructions. On IDLE,
  // PC is the continuation. The consumer resumes it after a modeled wakeup.
  [[nodiscard]] Stop run(State &state, const Bus &bus = {}) const noexcept;

private:
  [[nodiscard]] static std::expected<PreparedBlock, PreparationError>
  link(std::uint32_t address,
       std::vector<std::uint64_t> instruction_starts,
       std::unique_ptr<llvm::MemoryBuffer> object);
  // The core has already checked that PC names a decoded instruction start.
  [[nodiscard]] Stop run_entered(State &state,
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

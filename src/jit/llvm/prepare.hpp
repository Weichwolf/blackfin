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

using Dispatch = decltype(&Runtime::dispatch);
using NativeEntry = std::uint32_t (*)(State *,
                                      Runtime *,
                                      Dispatch,
                                      std::uint64_t *,
                                      const std::uint8_t *,
                                      std::uint64_t,
                                      const NativeReads *,
                                      const NativeWrites *);

struct NativeExecution {
  NativeExecution(State &state, const Bus &bus) noexcept
      : runtime{.state = state, .bus = bus},
        reads(bus.native_reads == nullptr ? &empty_reads : bus.native_reads),
        writes(bus.native_writes == nullptr ? &empty_writes : bus.native_writes) {}

  Runtime runtime;
  const NativeReads *reads;
  const NativeWrites *writes;

private:
  static constexpr NativeReads empty_reads{};
  static constexpr NativeWrites empty_writes{};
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
  [[nodiscard]] Stop run_entered(NativeExecution &execution,
                                 std::uint64_t &remaining,
                                 const std::uint8_t &yield,
                                 std::uint64_t cycle_budget) const noexcept {
    auto &state = execution.runtime.state;
    const auto address = state.registers.pc;
    if (interrupt_service_due(state)) {
      const auto pending = service_interrupts(state);
      if (pending != Stop::completed || state.registers.pc != address) { return pending; }
    }
    const auto stop = static_cast<Stop>(entry_(&state,
                                               &execution.runtime,
                                               &Runtime::dispatch,
                                               &remaining,
                                               &yield,
                                               cycle_budget,
                                               execution.reads,
                                               execution.writes));
    if (stop == Stop::idle && state.progress.cycles >= state.timer.deadline) {
      const auto continuation = state.registers.pc;
      const auto active = state.events.active;
      const auto result = service_interrupts(state);
      if (result != Stop::completed || state.events.active != active ||
          state.registers.pc != continuation) {
        return result;
      }
    }
    return stop;
  }
  friend class Core;

  struct Implementation;
  PreparedBlock(std::unique_ptr<Implementation> implementation, NativeEntry entry) noexcept;
  std::unique_ptr<Implementation> implementation_;
  NativeEntry entry_;
};

}

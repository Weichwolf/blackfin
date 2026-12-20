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

struct NativeBindings {
  Runtime *runtime;
  Dispatch dispatch;
  const NativeReads *reads;
  const NativeWrites *writes;
};

using NativeEntry = std::uint32_t (*)(
    State *, const NativeBindings *, std::uint64_t *, const std::uint8_t *, std::uint64_t);

struct NativeExecution {
  NativeExecution(State &state, const Bus &bus) noexcept
      : runtime{.state = state, .bus = bus},
        bindings{
            .runtime = &runtime,
            .dispatch = Runtime::dispatch,
            .reads = bus.native_state == &state && bus.native_reads != nullptr ? bus.native_reads
                                                                               : &empty_reads,
            .writes = bus.native_state == &state && bus.native_writes != nullptr ? bus.native_writes
                                                                                 : &empty_writes} {}

  NativeExecution(const NativeExecution &) = delete;
  NativeExecution &operator=(const NativeExecution &) = delete;

  Runtime runtime;
  const NativeBindings bindings;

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
          bool use_ram_page_table = false,
          std::vector<std::byte> *object_bytes = nullptr);
  [[nodiscard]] static std::expected<PreparedBlock, PreparationError>
  load(CodeSpan code, std::span<const std::byte> object);
  [[nodiscard]] static std::expected<std::vector<PreparedBlock>, PreparationError>
  prepare_region(std::span<const CodeSpan> spans,
                 bool use_ram_page_table,
                 std::vector<std::byte> *object_bytes);
  [[nodiscard]] static std::expected<std::vector<PreparedBlock>, PreparationError>
  load_region(std::span<const CodeSpan> spans, std::span<const std::byte> object);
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
  [[nodiscard]] static std::expected<std::vector<PreparedBlock>, PreparationError>
  link_region(std::span<const CodeSpan> spans,
              std::vector<std::vector<std::uint64_t>> instruction_starts,
              std::unique_ptr<llvm::MemoryBuffer> object);

  // The core has already checked that PC names a decoded instruction start.
  [[nodiscard, gnu::always_inline]] Stop
  run_entered(NativeExecution &execution,
              std::uint64_t &remaining,
              const std::uint8_t &yield,
              std::uint64_t cycle_budget,
              bool check_entry_events = true) const noexcept {
    auto &state = execution.runtime.state;
    if (check_entry_events && interrupt_service_due(state)) {
      const auto address = state.registers.pc;
      const auto pending = service_interrupts(state);
      if (pending != Stop::completed || state.registers.pc != address) { return pending; }
    }
    const auto stop =
        static_cast<Stop>(entry_(&state, &execution.bindings, &remaining, &yield, cycle_budget));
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

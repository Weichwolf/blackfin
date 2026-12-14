// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "blackfin/memory.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace blackfin {

enum class Register : std::uint8_t {
  r0,
  r1,
  r2,
  r3,
  r4,
  r5,
  r6,
  r7,
  p0,
  p1,
  p2,
  p3,
  p4,
  p5,
  sp,
  fp,
  i0,
  i1,
  i2,
  i3,
  m0,
  m1,
  m2,
  m3,
  b0,
  b1,
  b2,
  b3,
  l0,
  l1,
  l2,
  l3,
  lc0,
  lc1,
  lt0,
  lt1,
  lb0,
  lb1,
  rets,
  astat,
  usp,
  syscfg,
  reti,
  cycles,
  cycles2,
  a0x,
  a0w,
  a1x,
  a1w,
};

struct Registers {
  // Accumulator extensions hold their raw eight bits. Guest moves sign-extend them.
  std::array<std::uint32_t, static_cast<std::size_t>(Register::a1w) + 1> values = [] {
    std::array<std::uint32_t, static_cast<std::size_t>(Register::a1w) + 1> initial{};
    constexpr auto reset_system_config = 0x30U;
    initial[static_cast<std::size_t>(Register::syscfg)] = reset_system_config;
    return initial;
  }();
  std::uint32_t pc{};
  // Live high word of the cycle counter. CYCLES2 in values holds the read latch.
  std::uint32_t cycles_high{};
  bool operator==(const Registers &) const = default;
};

struct CoreEvents {
  static constexpr std::uint32_t reset_mask = 0x1f;
  static constexpr std::uint32_t reset_active = 0x12;

  std::array<std::uint32_t, 16> vectors{};
  std::uint32_t override_to_reset{};
  std::uint32_t mask{reset_mask};
  std::uint32_t active{reset_active};
  std::uint32_t latched{};
  std::uint32_t supervisor_sp{};
  bool operator==(const CoreEvents &) const = default;
};

enum class ExecutionState : std::uint8_t { ready, waiting, yielded, transfer, fault };

enum class FaultReason : std::uint8_t {
  none,
  memory,
  misaligned_load,
  misaligned_store,
  misaligned_target,
  illegal_supervisor_resource,
  unprepared_entry,
};

struct Fault {
  FaultReason reason{FaultReason::none};
  std::uint32_t address{};
  bool operator==(const Fault &) const = default;
};

struct Progress {
  std::uint64_t instructions{};
  // Nominal executed core cycles, independent of the guest's writable counter.
  std::uint64_t cycles{};
  bool operator==(const Progress &) const = default;
};

struct CoreTimer {
  static constexpr auto stopped = std::numeric_limits<std::uint64_t>::max();

  std::uint64_t deadline{stopped};
  std::uint32_t control{};
  std::uint32_t period{};
  std::uint32_t count{};
  std::uint8_t scale{};
  bool initialized{};
  bool operator==(const CoreTimer &) const = default;
};

struct State {
  Registers registers{};
  CoreEvents events{};
  Progress progress{};
  ExecutionState execution{ExecutionState::ready};
  Fault fault{};
  CoreTimer timer{};
  bool operator==(const State &) const = default;
};

struct RunResult {
  ExecutionState execution;
  // Progress in this call. State holds the cumulative counts.
  Progress progress;
  Fault fault;
};

struct CodeSpan {
  std::uint32_t address;
  std::span<const std::byte> bytes;
};

struct CodeVariant {
  std::uint32_t id;
  std::span<const CodeSpan> spans;
};

struct CodeImage {
  std::string_view identity;
  std::span<const CodeVariant> variants;
};

enum class CodeSelection : std::uint8_t { complete_spans, basic_blocks, extended_blocks };

struct CompileOptions {
  CodeSelection selection{CodeSelection::complete_spans};
  // The block modes stop before unsupported instructions. Extended blocks
  // include conditional fallthrough and forward targets across intervening transfers.
  std::size_t block_instruction_limit{64};
  std::optional<std::uint32_t> stop_before;
  // Retain the encoded artifact alongside the linked native code.
  bool retain_artifact{};
  // Use one address lookup per 64 KiB guest page to select a native RAM window.
  // Pages shared by multiple eligible windows use the scalar memory bus.
  bool use_ram_page_table{};
  // Prepare the disjoint spans of each variant as one native function. The
  // consumer must keep all spans of the installed variant valid until yield.
  bool link_spans{};
};

struct PreparationError {
  std::uint32_t address;
  std::string detail;
};

struct PreparationReport {
  std::string identity;
  std::uint64_t native_bytes{};
};

struct CodeLocation {
  std::uint32_t variant;
  std::uint32_t address;
};

class NativeImage {
public:
  NativeImage() = default;
  [[nodiscard]] PreparationReport report() const;
  // A default image or compilation without retain_artifact has an empty view.
  // The view stays valid for the lifetime of the shared image.
  [[nodiscard]] std::span<const std::byte> artifact() const noexcept;
  // True for decoded instruction starts, including entries inside a prepared span.
  [[nodiscard]] bool accepts_entry(CodeLocation location) const noexcept;
  // Returns zero when no prepared span starts at this location.
  [[nodiscard]] std::size_t prepared_span_size(CodeLocation location) const noexcept;

private:
  struct Impl;
  std::shared_ptr<const Impl> impl_;
  friend class Core;
};

struct NativeTarget {
  const NativeImage *image{};
  std::uint32_t variant{};
};

struct NativeLookup {
  void *owner{};
  // The returned image must be prepared for this address and remain alive
  // until the core has retained it. Return an empty target to stop on transfer.
  NativeTarget (*find)(void *owner, std::uint32_t address) noexcept {};
  // The consumer can keep all returned image handles stable until run_until returns.
  // In that case the core borrows intermediate images and retains the final one.
  bool images_stable_for_run{};
};

class Snapshot {
public:
  Snapshot() = default;

private:
  State state_;
  NativeImage image_;
  std::uint32_t variant_{};
  friend class Core;
};

// One owner thread. Compile performs all native preparation before install.
// Invoke mutators while stopped. A synchronous Io callback can request_yield.
class Core {
public:
  explicit Core(Memory memory = Memory::external(), const Io *io = nullptr);
  ~Core();
  Core(const Core &) = delete;
  Core &operator=(const Core &) = delete;
  Core(Core &&) = delete;
  Core &operator=(Core &&) = delete;

  [[nodiscard]] static std::string_view compiler_identity() noexcept;
  [[nodiscard]] static std::expected<NativeImage, PreparationError>
  compile(const CodeImage &image, const CompileOptions &options = {});
  [[nodiscard]] static std::expected<NativeImage, PreparationError>
  load(const CodeImage &image, const CompileOptions &options, std::span<const std::byte> artifact);
  void install(const NativeImage &image, std::uint32_t variant);

  [[nodiscard]] const State &state() const noexcept;
  [[nodiscard]] Registers registers() const noexcept;
  [[nodiscard]] Progress progress() const noexcept;
  void set_registers(const Registers &registers) noexcept;
  void set_memory(Memory memory);
  [[nodiscard]] Snapshot save() const;
  // Restore CPU state and the prepared variant. Memory belongs to the caller.
  void restore(const Snapshot &snapshot);
  void reset(std::uint32_t address = 0) noexcept;

  [[nodiscard]] RunResult run(std::uint64_t instruction_budget);
  // Yield at the instruction boundary at or immediately after the absolute
  // nominal cycle deadline. The instruction budget and earlier stops still apply.
  [[nodiscard]] RunResult
  run_until(std::uint64_t cycle,
            std::uint64_t instruction_budget = std::numeric_limits<std::uint64_t>::max());
  // Resolve transfers within the same budget and deadline. The lookup must
  // validate the instruction bytes and must not run or mutate the core.
  [[nodiscard]] RunResult
  run_until(std::uint64_t cycle, std::uint64_t instruction_budget, NativeLookup lookup);
  void request_yield() noexcept;
  void resume_from_stop() noexcept;
  void latch_interrupt(std::uint8_t source) noexcept;

private:
  [[nodiscard]] RunResult run_with_limit(std::uint64_t instruction_budget,
                                         std::optional<std::uint64_t> cycle,
                                         NativeLookup lookup = {});
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}

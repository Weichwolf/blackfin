// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace blackfin {

enum class MemoryWidth : std::uint8_t { byte = 1, halfword = 2, word = 4 };

// Half-open guest byte range. An empty or reversed range matches no accesses.
struct MappedRange {
  std::uint32_t first{};
  std::uint64_t end{};

  [[nodiscard]] constexpr bool overlaps(std::uint32_t address, MemoryWidth width) const noexcept {
    return address < end && first < end &&
           first < std::uint64_t{address} + static_cast<std::uint32_t>(width);
  }
};

using MappedWriteRange = MappedRange;

// Addresses and sizes are byte based. The owner keeps the region descriptors
// and backing storage alive while they are bound to a Core. Guest ranges are
// disjoint. Aliases can refer to overlapping host spans.
struct Ram {
  std::uint32_t first{};
  std::span<std::byte> bytes;
  bool readable{true};
  bool writable{true};
  // Set to false for regions whose writes never need Io::on_mapped_write.
  bool notify_writes{true};
  // Optional live range for Io::before_mapped_access. Keep the range alive
  // while this mapping is bound and update its bounds on the Core owner thread.
  const MappedRange *access_range{};
};

class Memory {
public:
  [[nodiscard]] static constexpr Memory external() noexcept { return Memory(Ram{}); }

  [[nodiscard]] static Memory unified(std::span<std::byte> bytes);
  [[nodiscard]] static Memory window(Ram ram);
  [[nodiscard]] static Memory mapped(std::span<const Ram> regions);
  // Fixed mappings lend descriptors whose addresses, spans, permissions and write notification
  // policy and access-range pointers stay fixed until the owner binds another Memory.
  [[nodiscard]] static Memory fixed_mapped(std::span<const Ram> regions);
  [[nodiscard]] std::span<const Ram> regions() const noexcept;

private:
  friend class MemoryBus;

  explicit constexpr Memory(Ram ram) noexcept : ram_(ram) {}

  explicit constexpr Memory(std::span<const Ram> regions) noexcept : regions_(regions) {}

  Ram ram_{};
  std::span<const Ram> regions_;
  bool fixed_regions_{};
};

// The owner keeps both pointer targets alive and updates them on the Core thread.
struct RegisterRead {
  std::uint32_t address{};
  const std::uint32_t *value{};
  const std::uint64_t *valid_until{};
};

enum class Synchronization : std::uint8_t { core, system };

// Callbacks run synchronously on the Core owner thread. External reads and
// writes return false on fault. Values use guest integer significance. For
// byte and halfword transfers only the low bits are used.
struct Io {
  void *owner{};
  bool (*read)(void *, std::uint32_t, MemoryWidth, std::uint32_t &) noexcept {};
  bool (*write)(void *, std::uint32_t, MemoryWidth, std::uint32_t) noexcept {};
  bool (*synchronize)(void *, Synchronization) noexcept {};
  // Runs after a successful mapped RAM write with Ram::notify_writes enabled,
  // with the new bytes in place.
  void (*on_mapped_write)(void *, std::uint32_t, MemoryWidth) noexcept {};
  // One optional side-effect-free external read for each width, ordered by
  // byte, halfword and word. The value must equal the callback result before
  // the exclusive core-cycle deadline. At the deadline the callback runs.
  std::array<RegisterRead, 3> register_reads{};
  // If present, notify only when a mapped write overlaps this live range.
  // The owner keeps it alive and updates it on the Core thread.
  const MappedWriteRange *mapped_write_range{};
  // Runs before a valid mapped RAM access overlapping Ram::access_range.
  // May update the backing bytes and live bounds before execution continues.
  void (*before_mapped_access)(void *, std::uint32_t, MemoryWidth) noexcept {};
};

}

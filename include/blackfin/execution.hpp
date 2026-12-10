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

struct State {
  std::array<std::uint32_t, static_cast<std::size_t>(Register::lc1) + 1> registers{};
  std::uint32_t pc{};
};

enum class BusOperation : std::uint8_t { write_halfword, write_word, core_sync };

struct Bus {
  void *context{};
  bool (*access)(void *, BusOperation, std::uint32_t address, std::uint32_t value) noexcept {};
};

enum class Stop : std::uint8_t { completed, wrong_entry, misaligned_store, bus_fault };

struct PreparationError {
  std::uint32_t address;
  std::string detail;
};

class PreparedBlock {
public:
  PreparedBlock(PreparedBlock &&) noexcept;
  PreparedBlock &operator=(PreparedBlock &&) noexcept;
  ~PreparedBlock();

  // Prepare and link exactly one linear region. The caller supplies the guest
  // context with no active loop endpoint inside the region.
  [[nodiscard]] static std::expected<PreparedBlock, PreparationError>
  prepare(std::uint32_t address, std::span<const std::byte> bytes);

  // On a rejected access, PC identifies the instruction and the caller may
  // inspect the architectural effects of the preceding instructions.
  [[nodiscard]] Stop run(State &state, const Bus &bus = {}) const noexcept;

private:
  struct Implementation;
  explicit PreparedBlock(std::unique_ptr<Implementation> implementation) noexcept;
  std::unique_ptr<Implementation> implementation_;
};

}

// SPDX-License-Identifier: GPL-3.0-only
#include "decode.hpp"
#include "jit/llvm/prepare.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <span>

namespace {

using blackfin::BusOperation;
using blackfin::Register;
using blackfin::Stop;

constexpr std::uint32_t entry = 0x1000;
constexpr auto fixture = std::to_array<std::uint8_t>(
    {0xcb, 0x63, 0x0a, 0xe1, 0x48, 0x23, 0x4a, 0xe1, 0x34, 0x12, 0xd2, 0x8c,
     0xf2, 0x6f, 0xd2, 0x8a, 0x03, 0x3c, 0xa8, 0x31, 0x13, 0xe1, 0x28, 0x41,
     0x53, 0xe1, 0xcd, 0xab, 0x1d, 0x9f, 0x23, 0x00, 0x00, 0x00});

struct Access {
  BusOperation operation;
  std::uint32_t address;
  std::uint32_t value;
  bool operator==(const Access &) const = default;
};

constexpr std::array expected{
    Access{.operation = BusOperation::write_halfword, .address = 0x12342348, .value = 0xffff},
    Access{.operation = BusOperation::write_halfword, .address = 0x12342346, .value = 0xfff9},
    Access{.operation = BusOperation::write_word, .address = 0xabcd4128, .value = 0xfffffff9},
    Access{.operation = BusOperation::core_sync, .address = 0, .value = 0}};

struct Recorder {
  std::array<Access, expected.size()> accesses{};
  std::size_t accepted{};
  std::size_t maximum{expected.size()};

  static bool access(void *context,
                     BusOperation operation,
                     std::uint32_t address,
                     std::uint32_t value) noexcept {
    auto &recorder = *static_cast<Recorder *>(context);
    if (recorder.accepted == recorder.maximum) { return false; }
    recorder.accesses[recorder.accepted++] = {
        .operation = operation, .address = address, .value = value};
    return true;
  }
};

std::uint32_t &reg(blackfin::State &state, Register name) noexcept {
  return state.registers.values[static_cast<std::size_t>(name)];
}

}

int main() try {
  const auto bytes = std::as_bytes(std::span(fixture));
  auto prepared = blackfin::PreparedBlock::prepare(entry, bytes);
  if (!prepared) {
    std::cerr << prepared.error().address << ' ' << prepared.error().detail << '\n';
    return EXIT_FAILURE;
  }

  blackfin::State state{.registers = {.pc = entry}};
  Recorder recorder;
  const blackfin::Bus bus{.context = &recorder, .access = Recorder::access};
  if (prepared->run(state, bus) != Stop::completed || state.registers.pc != entry + bytes.size() ||
      recorder.accepted != expected.size() || recorder.accesses != expected ||
      reg(state, Register::p2) != expected[1].address ||
      reg(state, Register::lc0) != expected[2].value ||
      reg(state, Register::r5) != expected[2].value) {
    std::cerr << "Wrong startup register or bus result\n";
    return EXIT_FAILURE;
  }
  if (prepared->run(state, bus) != Stop::wrong_entry ||
      state.registers.pc != entry + bytes.size() || recorder.accepted != expected.size()) {
    std::cerr << "Block executed at the wrong guest PC\n";
    return EXIT_FAILURE;
  }

  state = {.registers = {.pc = entry}};
  recorder = {.maximum = 1};
  if (prepared->run(state, bus) != Stop::bus_fault || state.registers.pc != entry + 0xe ||
      recorder.accepted != 1 || reg(state, Register::p2) != expected[1].address ||
      reg(state, Register::lc0) != 0) {
    std::cerr << "Bus failure did not preserve the fault PC and preceding effects\n";
    return EXIT_FAILURE;
  }

  constexpr std::size_t store_offset = 0xa;
  auto unaligned =
      blackfin::PreparedBlock::prepare(entry + store_offset, bytes.subspan(store_offset, 2));
  state = {.registers = {.pc = entry + store_offset}};
  reg(state, Register::p2) = 3;
  recorder = {};
  if (!unaligned || unaligned->run(state, bus) != Stop::misaligned_store ||
      state.registers.pc != entry + store_offset || recorder.accepted != 0) {
    std::cerr << "Misaligned word reached the bus\n";
    return EXIT_FAILURE;
  }
  const auto truncated = blackfin::PreparedBlock::prepare(entry, bytes.first(3));
  if (truncated || truncated.error().address != entry + 2) {
    std::cerr << "Truncated instruction did not preserve the decode PC\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
} catch (...) { return EXIT_FAILURE; }

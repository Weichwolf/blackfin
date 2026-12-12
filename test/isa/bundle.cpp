// SPDX-License-Identifier: GPL-3.0-only
#include "blackfin/core.hpp"
#include "blackfin/memory.hpp"
#include "decode.hpp"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <span>

namespace {

using blackfin::ExecutionState;
using blackfin::MemoryWidth;
using blackfin::Register;
using blackfin::Registers;

constexpr auto entry = 0x1000U;
constexpr auto p0 = 0x300000U;
constexpr auto p1 = 0x300004U;
constexpr auto i0 = 0x301000U;
constexpr auto i1 = 0x301004U;
constexpr auto bundle_size = 8U;
constexpr auto first_dag_word = 0x11223344U;
constexpr auto second_dag_word = 0x80000001U;
constexpr auto addend = 0x7fffffffU;
constexpr auto old_rotate_destination = 0x98765432U;

// GNU as 2.42, -mcpu=bf531, from bundle.s. The final alignment NOP is omitted.
constexpr auto code = std::to_array<std::uint8_t>(
    {0x04, 0xcc, 0x0a, 0x00, 0x02, 0x92, 0x03, 0x9d, 0x82, 0xce, 0x08, 0xc8, 0x0c, 0x93, 0x0d,
     0x9d, 0x03, 0xc8, 0x00, 0x18, 0x09, 0x93, 0x01, 0x9d, 0x00, 0xcc, 0x35, 0x6e, 0x0c, 0x91,
     0x00, 0x00, 0x82, 0xc6, 0xef, 0xc5, 0x00, 0x03, 0x80, 0xce, 0x03, 0x98, 0x04, 0x93, 0x00,
     0x00, 0x07, 0xcc, 0x30, 0x88, 0x04, 0x93, 0x00, 0x00, 0x06, 0xce, 0x06, 0xc8, 0x04, 0x93,
     0x00, 0x00, 0x0a, 0xce, 0x21, 0x82, 0x04, 0x91, 0x00, 0x00, 0x08, 0xcb, 0x21, 0x20, 0x04,
     0x91, 0x00, 0x00, 0x01, 0xcc, 0x0a, 0x02, 0x0a, 0x91, 0x00, 0x00});

constexpr auto byte_align_packet =
    std::to_array<std::uint8_t>({0x0d, 0xce, 0x11, 0x40, 0x02, 0x91, 0x00, 0x00});

// Two R0 increments, then R0 = R1 + R2 (NS) || R2 = [P0] || R3 = [I0].
constexpr auto guarded_load_packet = std::to_array<std::uint8_t>(
    {0x08, 0x64, 0x08, 0x64, 0x04, 0xcc, 0x0a, 0x00, 0x02, 0x91, 0x03, 0x9d});

struct Access {
  bool write;
  std::uint32_t address;
  std::uint32_t value;
  bool operator==(const Access &) const = default;
};

// The original packets use GNU BF531 bus traces. The later packets check that
// DSP and memory slots read registers before either slot writes them.
constexpr std::array expected_accesses{
    Access{.write = true, .address = p0, .value = 1},
    Access{.write = false, .address = i0, .value = first_dag_word},
    Access{.write = true, .address = p1, .value = old_rotate_destination},
    Access{.write = false, .address = i1, .value = second_dag_word},
    Access{.write = true, .address = p1, .value = addend},
    Access{.write = false, .address = i0, .value = first_dag_word},
    Access{.write = false, .address = p1, .value = addend},
    Access{.write = true, .address = p1, .value = addend},
    Access{.write = true, .address = p1, .value = 0x7fff1122U},
    Access{.write = true, .address = p1, .value = 0x7fffffffU},
    Access{.write = false, .address = p1, .value = old_rotate_destination},
    Access{.write = false, .address = p1, .value = first_dag_word},
    Access{.write = false, .address = p1, .value = addend}};

struct Bus {
  std::size_t next{};
  bool reject_load{};

  bool accept(const Access &access) noexcept {
    if (next == expected_accesses.size() || access != expected_accesses[next]) { return false; }
    ++next;
    return true;
  }

  static bool
  read(void *owner, std::uint32_t address, MemoryWidth width, std::uint32_t &value) noexcept {
    auto &bus = *static_cast<Bus *>(owner);
    if (bus.reject_load || bus.next >= expected_accesses.size() || width != MemoryWidth::word) {
      return false;
    }
    value = expected_accesses[bus.next].value;
    return bus.accept({.write = false, .address = address, .value = value});
  }

  static bool
  write(void *owner, std::uint32_t address, MemoryWidth width, std::uint32_t value) noexcept {
    auto &bus = *static_cast<Bus *>(owner);
    return width == MemoryWidth::word &&
           bus.accept({.write = true, .address = address, .value = value});
  }
};

std::uint32_t &reg(Registers &registers, Register name) noexcept {
  return registers.values[static_cast<std::size_t>(name)];
}

Registers initial_registers() noexcept {
  Registers registers{.pc = entry};
  reg(registers, Register::r1) = addend;
  reg(registers, Register::r2) = 1;
  reg(registers, Register::r4) = old_rotate_destination;
  reg(registers, Register::r6) = second_dag_word;
  reg(registers, Register::p0) = p0;
  reg(registers, Register::p1) = p1;
  reg(registers, Register::i0) = i0;
  reg(registers, Register::i1) = i1;
  reg(registers, Register::astat) = 0x20U;
  return registers;
}

bool run_bundles(const blackfin::NativeImage &image) {
  Bus bus;
  const blackfin::Io io{.owner = &bus, .read = Bus::read, .write = Bus::write};
  blackfin::Core core(blackfin::Memory::external(), &io);
  core.set_registers(initial_registers());
  core.install(image, 0);
  const auto first = core.run(1);
  if (first.execution != ExecutionState::yielded || first.progress.instructions != 1 ||
      core.registers().pc != entry + bundle_size || bus.next != 2) {
    return false;
  }

  const auto remaining = core.run(10);
  auto expected = initial_registers();
  constexpr auto rotated_packed_result = 0x30000000U;
  constexpr auto deposited_result = 0x11223347U;
  constexpr auto multiplied_result = 0x10dd4fdeU;
  constexpr auto final_status = 0x02002020U;
  expected.pc += code.size() - bundle_size;
  reg(expected, Register::r0) = multiplied_result;
  reg(expected, Register::r1) = deposited_result;
  reg(expected, Register::r2) = rotated_packed_result;
  reg(expected, Register::r3) = first_dag_word;
  reg(expected, Register::r4) = first_dag_word;
  reg(expected, Register::r5) = second_dag_word;
  reg(expected, Register::r7) = 0x80000000U;
  reg(expected, Register::p0) = p1;
  reg(expected, Register::astat) = final_status;
  if (remaining.execution != ExecutionState::yielded || remaining.progress.instructions != 10 ||
      core.progress().instructions != 11 || bus.next != expected_accesses.size() - 1 ||
      core.registers() != expected) {
    return false;
  }
  const auto quad = core.run(2);
  constexpr auto quad_sum = 0x41223347U;
  constexpr auto quad_difference = 0xe1223347U;
  constexpr auto quad_status = 0x02002022U;
  expected.pc += bundle_size;
  reg(expected, Register::r0) = quad_sum;
  reg(expected, Register::r1) = quad_difference;
  reg(expected, Register::r2) = addend;
  reg(expected, Register::astat) = quad_status;
  return quad.execution == ExecutionState::transfer && quad.progress.instructions == 1 &&
         bus.next == expected_accesses.size() && core.registers() == expected;
}

bool reject_load(const blackfin::NativeImage &image) {
  Bus bus{.reject_load = true};
  const blackfin::Io io{.owner = &bus, .read = Bus::read, .write = Bus::write};
  blackfin::Core core(blackfin::Memory::external(), &io);
  const auto initial = initial_registers();
  core.set_registers(initial);
  core.install(image, 0);
  const auto fault = core.run(1);
  return fault.execution == ExecutionState::fault && fault.progress.instructions == 0 &&
         fault.fault ==
             blackfin::Fault{.reason = blackfin::FaultReason::memory, .address = entry} &&
         bus.next == 1 && core.registers() == initial;
}

bool reject_packet(std::span<const std::byte> bytes, blackfin::DecodeError expected) noexcept {
  const auto decoded = blackfin::decode(bytes);
  return !decoded && decoded.error() == expected;
}

bool malformed_packets() noexcept {
  constexpr auto pointer_store_prefix = 0x93U;
  constexpr auto dag_store_prefix = 0x9fU;
  auto broken = code;
  broken[6] = 0x00; // The DSP add and DAG load both write R0.
  const auto duplicate = reject_packet(std::as_bytes(std::span(broken)).first(bundle_size),
                                       blackfin::DecodeError::invalid_encoding);
  broken[7] = pointer_store_prefix; // A pointer transfer cannot occupy group 2.
  const auto slot = reject_packet(std::as_bytes(std::span(broken)).first(bundle_size),
                                  blackfin::DecodeError::invalid_encoding);
  broken[7] = dag_store_prefix; // Two stores in one packet are illegal.
  return duplicate && slot &&
         reject_packet(std::as_bytes(std::span(broken)).first(bundle_size),
                       blackfin::DecodeError::invalid_encoding) &&
         reject_packet(std::as_bytes(std::span(code)).first(4), blackfin::DecodeError::truncated);
}

auto little_bytes(std::uint32_t word) {
  if constexpr (std::endian::native == std::endian::big) { word = std::byteswap(word); }
  return std::bit_cast<std::array<std::byte, sizeof(word)>>(word);
}

bool byte_alignment() {
  constexpr auto left = 0xf123ab81U;
  constexpr auto right = 0x40002000U;
  constexpr auto initial_status = 0x0103302fU;
  constexpr auto aligned = 0xab814000U;
  constexpr auto loaded = 0x12345678U;
  constexpr auto reserved_width = 0xc0;
  constexpr auto reserved_bits = 0x50;
  const auto bytes = std::as_bytes(std::span(byte_align_packet));
  const std::array spans{blackfin::CodeSpan{.address = entry, .bytes = bytes}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image =
      blackfin::Core::compile({.identity = "byte-align-bundle", .variants = variants});
  if (!image) { return false; }

  auto word = little_bytes(loaded);
  blackfin::Core core(blackfin::Memory::window({.first = p0, .bytes = word}));
  auto expected = initial_registers();
  reg(expected, Register::r1) = left;
  reg(expected, Register::r2) = right;
  reg(expected, Register::astat) = initial_status;
  core.set_registers(expected);
  core.install(*image, 0);
  const auto result = core.run(2);

  expected.pc += bundle_size;
  reg(expected, Register::r0) = aligned;
  reg(expected, Register::r2) = loaded;
  auto invalid = byte_align_packet;
  invalid[4] = 0x00; // The DSP and load would both write R0.
  const auto duplicate =
      reject_packet(std::as_bytes(std::span(invalid)), blackfin::DecodeError::invalid_encoding);
  invalid = byte_align_packet;
  invalid[3] = reserved_width; // Only the 8-, 16- and 24-bit forms are defined.
  const auto reserved_mode =
      reject_packet(std::as_bytes(std::span(invalid)), blackfin::DecodeError::invalid_encoding);
  invalid[3] = reserved_bits; // Table C-20 requires bits 12 and 13 to be zero.
  return result.execution == ExecutionState::transfer && result.progress.instructions == 1 &&
         core.registers() == expected && duplicate && reserved_mode &&
         reject_packet(std::as_bytes(std::span(invalid)), blackfin::DecodeError::invalid_encoding);
}

bool malformed_quad_arithmetic() noexcept {
  auto packet = code;
  const auto quad = std::as_bytes(std::span(packet)).last(bundle_size);
  const auto load_register = packet.size() - 4;
  packet[load_register] = 0x08; // Load also writes the DSP sum destination, R0.
  const auto duplicate_sum = reject_packet(quad, blackfin::DecodeError::invalid_encoding);
  packet[load_register] = 0x09; // Load also writes the DSP difference destination, R1.
  const auto duplicate_difference = reject_packet(quad, blackfin::DecodeError::invalid_encoding);
  packet[load_register] = 0x0a;
  packet[packet.size() - 5] = 0x00; // Both DSP results would write R0.
  return duplicate_sum && duplicate_difference &&
         reject_packet(quad, blackfin::DecodeError::invalid_encoding);
}

// Two increments followed by the last two packets in bundle.s.
bool guarded_bundle_stores() {
  constexpr auto bytes =
      std::to_array<std::uint8_t>({0x08, 0x64, 0x08, 0x64, 0x04, 0xcc, 0x0a, 0x00, 0x00, 0x92,
                                   0x00, 0x00, 0x04, 0xcc, 0x0a, 0x00, 0x02, 0x91, 0x02, 0x9e});
  constexpr auto last_packet = entry + 4U + bundle_size;
  constexpr auto sum = 0x80000000U;
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(bytes))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "bundle-stores", .variants = variants});
  if (!image) { return false; }

  std::array<std::byte, 8> ram{};
  ram[4] = std::byte{7};
  std::array<std::byte, 4> dag{};
  const std::array windows{blackfin::Ram{.first = p0, .bytes = ram},
                           blackfin::Ram{.first = i0, .bytes = dag}};
  blackfin::Core mapped(blackfin::Memory::fixed_mapped(windows));
  mapped.set_registers(initial_registers());
  mapped.install(*image, 0);
  const auto done = mapped.run_until(5, 16);
  auto registers = mapped.registers();
  if (done.execution != ExecutionState::transfer ||
      done.progress != blackfin::Progress{.instructions = 4, .cycles = 4} ||
      ram.front() != std::byte{2} || dag.front() != std::byte{1} ||
      reg(registers, Register::p0) != p1 || reg(registers, Register::i0) != i1 ||
      reg(registers, Register::r0) != sum || reg(registers, Register::r2) != 7) {
    return false;
  }

  struct Observer {
    blackfin::Core *core{};
    unsigned writes{};
    bool saw_prefix{};
  } observer;

  const blackfin::Io watched_io{
      .owner = &observer,
      .on_mapped_write = [](void *owner, std::uint32_t address, MemoryWidth width) noexcept {
        auto &seen = *static_cast<Observer *>(owner);
        auto before = seen.core->registers();
        ++seen.writes;
        seen.saw_prefix = address == p0 && width == MemoryWidth::word && before.pc == entry + 4U &&
                          seen.core->progress().cycles == 2 && reg(before, Register::p0) == p0 &&
                          reg(before, Register::r0) == 2;
        seen.core->request_yield();
      }};
  ram.front() = std::byte{};
  dag.front() = std::byte{};
  blackfin::Core watched(blackfin::Memory::fixed_mapped(windows), &watched_io);
  observer.core = &watched;
  watched.set_registers(initial_registers());
  watched.install(*image, 0);
  const auto stop = watched.run_until(5, 16);
  registers = watched.registers();
  if (stop.execution != ExecutionState::yielded ||
      stop.progress != blackfin::Progress{.instructions = 3, .cycles = 3} ||
      registers.pc != last_packet || reg(registers, Register::p0) != p1 ||
      reg(registers, Register::r0) != sum || observer.writes != 1 || !observer.saw_prefix ||
      ram.front() != std::byte{2} || dag.front() != std::byte{}) {
    return false;
  }

  observer = {};
  const blackfin::Io io{
      .owner = &observer,
      .write =
          [](void *owner, std::uint32_t address, MemoryWidth width, std::uint32_t value) noexcept {
            auto &seen = *static_cast<Observer *>(owner);
            auto before = seen.core->registers();
            ++seen.writes;
            seen.saw_prefix = address == i0 && width == MemoryWidth::word && value == 1 &&
                              before.pc == last_packet && seen.core->progress().cycles == 3 &&
                              reg(before, Register::p0) == p1 && reg(before, Register::r0) == sum &&
                              reg(before, Register::r2) == 1;
            return false;
          }};
  blackfin::Core faulting(blackfin::Memory::fixed_mapped(std::span(windows).first<1>()), &io);
  observer.core = &faulting;
  faulting.set_registers(initial_registers());
  faulting.install(*image, 0);
  const auto fault = faulting.run_until(5, 16);
  registers = faulting.registers();
  return fault.execution == ExecutionState::fault &&
         fault.progress == blackfin::Progress{.instructions = 3, .cycles = 3} &&
         fault.fault ==
             blackfin::Fault{.reason = blackfin::FaultReason::memory, .address = last_packet} &&
         observer.writes == 1 && observer.saw_prefix && reg(registers, Register::i0) == i0 &&
         reg(registers, Register::r2) == 1;
}

bool guarded_bundle_loads() {
  constexpr auto packet = entry + 4U;
  constexpr blackfin::Progress prefix{.instructions = 2, .cycles = 2};
  constexpr auto first_value = 0x78563412U;
  constexpr auto wrapped_sum = 0x80000000U;
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(guarded_load_packet))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "bundle-guard", .variants = variants});
  if (!image) { return false; }

  auto first_ram = little_bytes(first_value);
  auto second_ram = little_bytes(first_dag_word);
  const std::array windows{blackfin::Ram{.first = p0, .bytes = first_ram},
                           blackfin::Ram{.first = i0, .bytes = second_ram}};

  blackfin::Core mapped(blackfin::Memory::fixed_mapped(windows));
  mapped.set_registers(initial_registers());
  mapped.install(*image, 0);
  const auto completed = mapped.run_until(4, 16);
  auto registers = mapped.registers();
  if (completed.execution != ExecutionState::transfer ||
      completed.progress != blackfin::Progress{.instructions = 3, .cycles = 3} ||
      reg(registers, Register::r0) != wrapped_sum || reg(registers, Register::r2) != first_value ||
      reg(registers, Register::r3) != first_dag_word || reg(registers, Register::i0) != i0) {
    return false;
  }

  struct Observer {
    blackfin::Core *core{};
    bool saw_prefix{};
    unsigned reads{};
  } observer;

  const blackfin::Io io{
      .owner = &observer,
      .read = [](void *owner, std::uint32_t address, MemoryWidth width, std::uint32_t &) noexcept {
        auto &seen = *static_cast<Observer *>(owner);
        auto registers_at_read = seen.core->registers();
        ++seen.reads;
        seen.saw_prefix = address == i0 && width == MemoryWidth::word &&
                          registers_at_read.pc == packet && seen.core->progress().cycles == 2 &&
                          reg(registers_at_read, Register::r0) == 2 &&
                          reg(registers_at_read, Register::r2) == 1;
        return false;
      }};
  blackfin::Core faulting(blackfin::Memory::fixed_mapped(std::span(windows).first<1>()), &io);
  observer.core = &faulting;
  faulting.set_registers(initial_registers());
  faulting.install(*image, 0);
  const auto fault = faulting.run_until(4, 16);
  registers = faulting.registers();
  return fault.execution == ExecutionState::fault && fault.progress == prefix &&
         fault.fault ==
             blackfin::Fault{.reason = blackfin::FaultReason::memory, .address = packet} &&
         observer.reads == 1 && observer.saw_prefix && reg(registers, Register::i0) == i0 &&
         reg(registers, Register::r0) == 2 && reg(registers, Register::r2) == 1;
}

}

int main() {
  const std::array spans{
      blackfin::CodeSpan{.address = entry, .bytes = std::as_bytes(std::span(code))}};
  const std::array variants{blackfin::CodeVariant{.id = 0, .spans = spans}};
  const auto image = blackfin::Core::compile({.identity = "bundle", .variants = variants});
  if (!image || !run_bundles(*image) || !reject_load(*image) || !malformed_packets() ||
      !malformed_quad_arithmetic() || !byte_alignment() || !guarded_bundle_loads() ||
      !guarded_bundle_stores()) {
    std::cerr << "Blackfin multi-issue instruction test failed\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}

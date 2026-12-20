// SPDX-License-Identifier: GPL-3.0-only
#include "blackfin/memory.hpp"

#include "memory_bus.hpp"
#include "runtime.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <stdexcept>
#include <utility>

namespace blackfin {
namespace {

constexpr auto address_space = std::uint64_t{1} << 32U;

template <typename Word> Word little_endian(Word value) noexcept {
  if constexpr (std::endian::native == std::endian::big) { return std::byteswap(value); }
  return value;
}

template <typename Word> Word load(const std::byte *source) noexcept {
  Word value{};
  std::memcpy(&value, source, sizeof(value));
  return little_endian(value);
}

template <typename Word> void store(std::byte *destination, Word value) noexcept {
  value = little_endian(value);
  std::memcpy(destination, &value, sizeof(value));
}

std::uint64_t end_of(const Ram &region) noexcept {
  return std::uint64_t{region.first} + region.bytes.size();
}

void validate(const Ram &region) {
  if (region.bytes.empty() || region.bytes.size() > address_space - region.first) {
    throw std::invalid_argument("Blackfin RAM window is empty or exceeds its address space");
  }
}

}

Memory Memory::unified(std::span<std::byte> bytes) {
  return window({.bytes = bytes});
}

Memory Memory::window(Ram ram) {
  validate(ram);
  return Memory(ram);
}

Memory Memory::mapped(std::span<const Ram> regions) {
  if (regions.empty()) { throw std::invalid_argument("Blackfin mapped memory requires windows"); }
  for (std::size_t index = 0; index < regions.size(); ++index) {
    const auto &region = regions[index];
    validate(region);
    for (const auto &prior : regions.first(index)) {
      if (region.first < end_of(prior) && prior.first < end_of(region)) {
        throw std::invalid_argument("Blackfin RAM windows overlap");
      }
    }
  }
  return Memory(regions);
}

Memory Memory::fixed_mapped(std::span<const Ram> regions) {
  auto memory = mapped(regions);
  memory.fixed_regions_ = true;
  return memory;
}

std::span<const Ram> Memory::regions() const noexcept {
  if (!regions_.empty()) { return regions_; }
  if (ram_.bytes.empty()) { return {}; }
  return {&ram_, 1};
}

MemoryBus::MemoryBus(Memory memory, const Io *io, const State *native_state) noexcept
    : memory_(memory), io_(io), native_state_(native_state) {
  native_writes_.io = io_;
  set_memory(memory);
}

void MemoryBus::set_memory(Memory memory) noexcept {
  constexpr auto unused_page = std::numeric_limits<std::uint8_t>::max();
  constexpr auto read_miss = static_cast<std::uint8_t>(offsetof(NativeReads, disabled));
  constexpr auto write_miss = static_cast<std::uint8_t>(offsetof(NativeWrites, disabled));
  static_assert(offsetof(NativeReads, disabled) < unused_page);
  static_assert(offsetof(NativeWrites, disabled) < unused_page);

  memory_ = memory;
  native_reads_.windows = {};
  native_reads_.registers = {};
  native_writes_.windows = {};
  if (!memory_.regions_.empty() && !memory_.fixed_regions_) {
    native_reads_.page_offsets.fill(read_miss);
    native_writes_.page_offsets.fill(write_miss);
    first_mapped_ = 0;
    end_mapped_ = address_space;
    return;
  }
  native_reads_.page_offsets.fill(unused_page);
  native_writes_.page_offsets.fill(unused_page);
  first_mapped_ = std::numeric_limits<std::uint32_t>::max();
  end_mapped_ = 0;
  // Core registers take precedence over consumer RAM in the architecture's MMR window.
  constexpr auto first_core_mmr = std::uint64_t{0xffe00000U};
  std::size_t read_index{};
  std::size_t write_index{};
  const auto state_base = reinterpret_cast<std::uintptr_t>(native_state_);
  const auto overlaps_state = [state_base](const void *bytes, std::size_t size) {
    if (state_base == 0 || bytes == nullptr || size == 0) { return false; }
    const auto host_base = reinterpret_cast<std::uintptr_t>(bytes);
    return host_base <= state_base ? state_base - host_base < size
                                   : host_base - state_base < sizeof(State);
  };
  const bool write_watch_overlaps_state =
      io_ != nullptr && overlaps_state(io_->mapped_write_range, sizeof(MappedWriteRange));
  for (const auto &region : memory_.regions()) {
    const auto end = end_of(region);
    first_mapped_ = std::min(first_mapped_, region.first);
    end_mapped_ = std::max(end_mapped_, end);
    if (region.first >= first_core_mmr) { continue; }
    // Keep mappings that overlap the architectural state on the scalar bus.
    if (overlaps_state(region.bytes.data(), region.bytes.size()) ||
        overlaps_state(region.access_range, sizeof(MappedRange))) {
      continue;
    }
    const auto native_end = std::min(end, first_core_mmr);
    const auto length = static_cast<std::uint32_t>(native_end - region.first);
    const RamWindow window{
        .bytes = region.bytes.data(),
        .access_range =
            io_ != nullptr && io_->before_mapped_access != nullptr ? region.access_range : nullptr,
        .first = region.first,
        .end_offsets = {length, length >= 2 ? length - 1 : 0, length >= 4 ? length - 3 : 0},
        .notify_writes = region.notify_writes};
    const auto index_pages = [&](NativePageOffsets &pages, std::size_t slot, std::uint8_t miss) {
      const auto first = region.first >> native_page_shift;
      const auto last = (native_end - 1) >> native_page_shift;
      const auto offset = static_cast<std::uint8_t>(slot * sizeof(RamWindow));
      for (std::size_t page = first; page <= last; ++page) {
        auto &entry = pages[page];
        entry = entry == unused_page ? offset : miss;
      }
    };
    if (region.readable && read_index < native_reads_.windows.size()) {
      index_pages(native_reads_.page_offsets, read_index, read_miss);
      native_reads_.windows[read_index++] = window;
    }
    if (region.writable && !write_watch_overlaps_state &&
        write_index < native_writes_.windows.size()) {
      index_pages(native_writes_.page_offsets, write_index, write_miss);
      native_writes_.windows[write_index++] = window;
    }
  }
  std::ranges::replace(native_reads_.page_offsets, unused_page, read_miss);
  std::ranges::replace(native_writes_.page_offsets, unused_page, write_miss);
  if (io_ == nullptr || io_->read == nullptr) { return; }
  constexpr std::array widths{MemoryWidth::byte, MemoryWidth::halfword, MemoryWidth::word};
  for (std::size_t i = 0; i < widths.size(); ++i) {
    const auto &view = io_->register_reads[i];
    const auto width = widths[i];
    const auto mask = static_cast<std::uint32_t>(width) - 1U;
    if (view.value != nullptr && view.valid_until != nullptr && view.address < first_core_mmr &&
        (view.address & mask) == 0 && find(view.address, width) == nullptr &&
        !overlaps_state(view.value, sizeof(*view.value)) &&
        !overlaps_state(view.valid_until, sizeof(*view.valid_until))) {
      native_reads_.registers[i] = view;
    }
  }
}

const Ram *MemoryBus::find(std::uint32_t address, MemoryWidth width) const noexcept {
  const auto end = std::uint64_t{address} + static_cast<std::size_t>(width);
  if (address >= end_mapped_ || end <= first_mapped_) { return nullptr; }
  for (const auto &region : memory_.regions()) {
    if (address < end_of(region) && region.first < end) { return &region; }
  }
  return nullptr;
}

void MemoryBus::observe_access(const Ram &ram,
                               MemoryWidth width,
                               std::uint32_t address) const noexcept {
  if (ram.access_range != nullptr && ram.access_range->overlaps(address, width) && io_ != nullptr &&
      io_->before_mapped_access != nullptr) {
    io_->before_mapped_access(io_->owner, address, width);
  }
}

bool MemoryBus::read(MemoryWidth width,
                     std::uint32_t address,
                     std::uint32_t &value) const noexcept {
  const auto *region = find(address, width);
  if (region == nullptr) {
    return io_ != nullptr && io_->read != nullptr && io_->read(io_->owner, address, width, value);
  }
  if (!region->readable || address < region->first) { return false; }
  const auto offset = static_cast<std::size_t>(address - region->first);
  const auto size = static_cast<std::size_t>(width);
  if (size > region->bytes.size() - offset) { return false; }
  observe_access(*region, width, address);
  const auto *const source = region->bytes.data() + offset;
  switch (width) {
    case MemoryWidth::byte: value = std::to_integer<std::uint8_t>(*source); break;
    case MemoryWidth::halfword: value = load<std::uint16_t>(source); break;
    case MemoryWidth::word: value = load<std::uint32_t>(source); break;
  }
  return true;
}

bool MemoryBus::write(MemoryWidth width,
                      std::uint32_t address,
                      std::uint32_t value) const noexcept {
  const auto *region = find(address, width);
  if (region == nullptr) {
    return io_ != nullptr && io_->write != nullptr && io_->write(io_->owner, address, width, value);
  }
  if (!region->writable || address < region->first) { return false; }
  const auto offset = static_cast<std::size_t>(address - region->first);
  const auto size = static_cast<std::size_t>(width);
  if (size > region->bytes.size() - offset) { return false; }
  observe_access(*region, width, address);
  auto *const destination = region->bytes.data() + offset;
  switch (width) {
    case MemoryWidth::byte: *destination = static_cast<std::byte>(value); break;
    case MemoryWidth::halfword: store(destination, static_cast<std::uint16_t>(value)); break;
    case MemoryWidth::word: store(destination, value); break;
  }
  if (region->notify_writes && io_ != nullptr && io_->on_mapped_write != nullptr &&
      (io_->mapped_write_range == nullptr || io_->mapped_write_range->overlaps(address, width))) {
    io_->on_mapped_write(io_->owner, address, width);
  }
  return true;
}

bool MemoryBus::access(BusOperation operation,
                       std::uint32_t address,
                       std::uint32_t value) const noexcept {
  switch (operation) {
    case BusOperation::write_byte: return write(MemoryWidth::byte, address, value);
    case BusOperation::write_halfword: return write(MemoryWidth::halfword, address, value);
    case BusOperation::write_word: return write(MemoryWidth::word, address, value);
    case BusOperation::core_sync:
    case BusOperation::system_sync:
      return io_ == nullptr || io_->synchronize == nullptr ||
             io_->synchronize(io_->owner,
                              operation == BusOperation::core_sync ? Synchronization::core
                                                                   : Synchronization::system);
  }
  std::unreachable();
}

Bus MemoryBus::bindings() noexcept {
  return {
      .native_reads = &native_reads_,
      .native_writes = &native_writes_,
      .native_state = native_state_,
      .context = this,
      .access =
          [](void *owner, auto operation, auto address, auto value) noexcept {
            return static_cast<MemoryBus *>(owner)->access(operation, address, value);
          },
      .read =
          [](void *owner, MemoryWidth width, std::uint32_t address, std::uint32_t &value) noexcept {
            return static_cast<MemoryBus *>(owner)->read(width, address, value);
          }};
}

}

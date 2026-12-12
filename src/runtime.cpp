// SPDX-License-Identifier: GPL-3.0-only
#include "runtime.hpp"

#include "blackfin/core.hpp"
#include "blackfin/memory.hpp"
#include "core_timer.hpp"

#include <bit>
#include <cstddef>
#include <cstdint>

namespace blackfin {
namespace {

constexpr auto interrupt_disable = 1U << 4U;
constexpr auto interrupt_mask_bits = 0xffe0U;
constexpr auto implemented_interrupts = 0xffc0U;
constexpr auto override_bits = 0xff80U;
constexpr auto active_event_bits = 0xffffU & ~interrupt_disable;
constexpr auto reset_event = 1;
constexpr auto self_nesting = 1U << 2U;
constexpr auto evt_base = 0xffe02000U;
constexpr auto evt_override = 0xffe02100U;
constexpr auto imask = 0xffe02104U;
constexpr auto ipend = 0xffe02108U;
constexpr auto ilat = 0xffe0210cU;

std::uint32_t &reg(State &state, Register name) noexcept {
  return state.registers.values[static_cast<std::size_t>(name)];
}

bool supervisor(const State &state) noexcept {
  return (state.events.active & active_event_bits) != 0;
}

void write_interrupt_mask(CoreEvents &events, std::uint32_t value) noexcept {
  events.mask = (value & interrupt_mask_bits) | CoreEvents::reset_mask;
}

Stop return_from_interrupt(State &state) noexcept {
  auto &events = state.events;
  const auto current = std::countr_zero(events.active & active_event_bits);
  if (current != reset_event && (current < timer_event || current >= 16)) {
    return Stop::illegal_supervisor_resource;
  }
  if (current == reset_event || (reg(state, Register::reti) & 1U) == 0) {
    events.active &= ~(1U << current);
  }
  events.active &= ~interrupt_disable;
  if (!supervisor(state)) {
    events.supervisor_sp = reg(state, Register::sp);
    reg(state, Register::sp) = reg(state, Register::usp);
    reg(state, Register::lb0) &= ~1U;
    reg(state, Register::lb1) &= ~1U;
  }
  return Stop::completed;
}

bool vector_address(std::uint32_t address) noexcept {
  return address - evt_base < 16U * sizeof(std::uint32_t);
}

bool event_address(std::uint32_t address) noexcept {
  return vector_address(address) ||
         (address >= evt_override && address < ilat + sizeof(std::uint32_t));
}

Stop bus_write(Runtime &runtime,
               BusOperation operation,
               std::uint32_t address,
               std::uint32_t value) noexcept {
  auto &events = runtime.state.events;
  if (timer_address(address)) {
    if (!supervisor(runtime.state)) { return Stop::illegal_supervisor_resource; }
    return operation == BusOperation::write_word &&
                   write_timer(runtime.state, static_cast<TimerRegister>(address), value)
               ? Stop::completed
               : Stop::bus_fault;
  }
  if (event_address(address)) {
    if (!supervisor(runtime.state)) { return Stop::illegal_supervisor_resource; }
    if (operation != BusOperation::write_word) { return Stop::bus_fault; }
    if (vector_address(address)) {
      events.vectors[(address - evt_base) / sizeof(std::uint32_t)] = value;
    } else {
      switch (address) {
        case evt_override: events.override_to_reset = value & override_bits; break;
        case imask: write_interrupt_mask(events, value); break;
        case ipend: break;
        case ilat: events.latched &= ~(value & implemented_interrupts); break;
        default: return Stop::bus_fault;
      }
    }
    return Stop::completed;
  }
  const auto &bus = runtime.bus;
  if (bus.access == nullptr || !bus.access(bus.context, operation, address, value)) {
    return Stop::bus_fault;
  }
  return Stop::completed;
}

Stop bus_read(Runtime &runtime,
              MemoryWidth width,
              std::uint32_t address,
              std::uint32_t &value) noexcept {
  if (timer_address(address)) {
    if (!supervisor(runtime.state)) { return Stop::illegal_supervisor_resource; }
    if (width != MemoryWidth::word) { return Stop::bus_fault; }
    const auto result = read_timer(runtime.state, address);
    if (!result) { return Stop::bus_fault; }
    value = *result;
    return Stop::completed;
  }
  if (event_address(address)) {
    if (!supervisor(runtime.state)) { return Stop::illegal_supervisor_resource; }
    if (width != MemoryWidth::word) { return Stop::bus_fault; }
    const auto &events = runtime.state.events;
    if (vector_address(address)) {
      value = events.vectors[(address - evt_base) / sizeof(std::uint32_t)];
    } else {
      switch (address) {
        case evt_override: value = events.override_to_reset; break;
        case imask: value = events.mask; break;
        case ipend: value = events.active; break;
        case ilat: value = events.latched; break;
        default: return Stop::bus_fault;
      }
    }
    return Stop::completed;
  }
  const auto &bus = runtime.bus;
  if (bus.read == nullptr || !bus.read(bus.context, width, address, value)) {
    return Stop::bus_fault;
  }
  return Stop::completed;
}

Stop apply(Runtime &runtime,
           RuntimeOperation operation,
           std::uint32_t address,
           std::uint32_t &value) noexcept {
  auto &state = runtime.state;
  auto &events = state.events;
  switch (operation) {
    case RuntimeOperation::write_byte:
      return bus_write(runtime, BusOperation::write_byte, address, value);
    case RuntimeOperation::write_halfword:
      return bus_write(runtime, BusOperation::write_halfword, address, value);
    case RuntimeOperation::write_word:
      return bus_write(runtime, BusOperation::write_word, address, value);
    case RuntimeOperation::core_sync:
      return bus_write(runtime, BusOperation::core_sync, address, value);
    case RuntimeOperation::system_sync:
      return bus_write(runtime, BusOperation::system_sync, address, value);
    case RuntimeOperation::read_byte: return bus_read(runtime, MemoryWidth::byte, address, value);
    case RuntimeOperation::read_halfword:
      return bus_read(runtime, MemoryWidth::halfword, address, value);
    case RuntimeOperation::read_word: return bus_read(runtime, MemoryWidth::word, address, value);
    case RuntimeOperation::service_interrupts: return service_interrupts(state);
    default: break;
  }
  if (!supervisor(state)) { return Stop::illegal_supervisor_resource; }
  switch (operation) {
    case RuntimeOperation::disable_interrupts:
      reg(state, static_cast<Register>(address)) = events.mask;
      write_interrupt_mask(events, 0);
      break;
    case RuntimeOperation::enable_interrupts: write_interrupt_mask(events, value); break;
    case RuntimeOperation::raise_interrupt: events.latched |= 1U << address; break;
    case RuntimeOperation::return_interrupt: return return_from_interrupt(state);
    case RuntimeOperation::unmask_after_push: events.active &= ~interrupt_disable; break;
    case RuntimeOperation::mask_after_pop: events.active |= interrupt_disable; break;
    default: break;
  }
  return Stop::completed;
}

}

Stop service_interrupts(State &state) noexcept {
  if (state.progress.cycles >= state.timer.deadline && state.timer.deadline != CoreTimer::stopped) {
    expire_timer(state);
  }
  auto &events = state.events;
  const auto candidates = events.latched & events.mask & implemented_interrupts;
  if (candidates == 0 || (events.active & interrupt_disable) != 0) { return Stop::completed; }
  const auto event = std::countr_zero(candidates);
  const auto current = std::countr_zero(events.active & active_event_bits);
  const bool nested = event == current;
  if (event > current || (nested && (reg(state, Register::syscfg) & self_nesting) == 0)) {
    return Stop::completed;
  }
  const auto bit = 1U << event;
  const auto vector = (events.override_to_reset & bit) != 0 ? reset_event : event;
  const auto target = events.vectors[static_cast<std::size_t>(vector)];
  if ((target & 1U) != 0) { return Stop::misaligned_target; }
  if (!supervisor(state)) {
    reg(state, Register::usp) = reg(state, Register::sp);
    reg(state, Register::sp) = events.supervisor_sp;
    reg(state, Register::lb0) |= 1U;
    reg(state, Register::lb1) |= 1U;
  }
  reg(state, Register::reti) = state.registers.pc | static_cast<std::uint32_t>(nested);
  state.registers.pc = target;
  events.active |= bit | interrupt_disable;
  events.latched &= ~bit;
  return Stop::completed;
}

std::uint64_t Runtime::dispatch(void *context,
                                std::uint32_t operation,
                                std::uint32_t address,
                                std::uint32_t value) noexcept {
  auto &runtime = *static_cast<Runtime *>(context);
  const auto status = apply(runtime, static_cast<RuntimeOperation>(operation), address, value);
  constexpr auto value_shift = 32U;
  return (static_cast<std::uint64_t>(value) << value_shift) | static_cast<std::uint32_t>(status);
}

}

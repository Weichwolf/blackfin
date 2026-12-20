// SPDX-License-Identifier: GPL-3.0-only
#include "blackfin/core.hpp"

#include "blackfin/memory.hpp"
#include "decode.hpp"
#include "identity.hpp"
#include "jit/llvm/artifact.hpp"
#include "jit/llvm/prepare.hpp"
#include "memory_bus.hpp"
#include "runtime.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace blackfin {
namespace {

bool is_transfer(const Instruction &instruction) {
  const auto *control = std::get_if<Control>(&instruction.operation);
  return std::holds_alternative<Branch>(instruction.operation) ||
         std::holds_alternative<ConditionalBranch>(instruction.operation) ||
         (control != nullptr &&
          (*control == Control::return_subroutine || *control == Control::return_interrupt ||
           *control == Control::idle));
}

std::string_view decode_detail(DecodeError error) noexcept {
  switch (error) {
    case DecodeError::invalid_encoding: return "invalid instruction encoding";
    case DecodeError::truncated: return "truncated instruction encoding";
    case DecodeError::unsupported: return "unsupported instruction encoding";
  }
  std::unreachable();
}

std::string describe_decode_failure(DecodeError error, std::span<const std::byte> bytes) {
  std::string detail(decode_detail(error));
  detail += " (bytes";
  constexpr auto display_bytes = 4U;
  for (const auto byte : bytes.first(std::min<std::size_t>(display_bytes, bytes.size()))) {
    detail += std::format(" {:02x}", std::to_integer<unsigned>(byte));
  }
  detail += ')';
  return detail;
}

std::size_t forward_conditional_displacement(const ConditionalBranch *branch,
                                             std::size_t remaining) noexcept {
  if (branch == nullptr || branch->displacement <= 0) { return 0; }
  const auto displacement = static_cast<std::size_t>(branch->displacement);
  return displacement < remaining ? displacement : 0;
}

std::expected<CodeSpan, PreparationError> select_block(CodeSpan span,
                                                       const CompileOptions &options) {
  auto limit = span.bytes.size();
  if (options.stop_before && *options.stop_before >= span.address) {
    limit = std::min<std::size_t>(limit, *options.stop_before - span.address);
  }
  const auto basic = options.selection == CodeSelection::basic_blocks;
  std::size_t size{};
  std::size_t forward_target{};
  for (std::size_t instruction = 0; instruction < options.block_instruction_limit && size < limit;
       ++instruction) {
    const auto tail = span.bytes.subspan(size);
    const auto decoded = decode(tail);
    if (!decoded) {
      if (size != 0) { break; }
      return std::unexpected(PreparationError{
          .address = span.address, .detail = describe_decode_failure(decoded.error(), tail)});
    }
    if (decoded->size_bytes > limit - size) {
      if (size != 0) { break; }
      return std::unexpected(PreparationError{.address = span.address,
                                              .detail = "requested address splits an instruction"});
    }
    const auto *const conditional =
        basic ? nullptr : std::get_if<ConditionalBranch>(&decoded->operation);
    if (const auto displacement = forward_conditional_displacement(conditional, limit - size)) {
      forward_target = std::max(forward_target, size + displacement);
    }
    const bool boundary = is_transfer(*decoded) && conditional == nullptr;
    if (basic && boundary && size != 0) { break; }
    size += decoded->size_bytes;
    // A forward conditional may skip one or more intervening transfers.
    if (boundary && size > forward_target) { break; }
  }
  span.bytes = span.bytes.first(size);
  return span;
}

FaultReason fault_reason(Stop stop) noexcept {
  switch (stop) {
    case Stop::bus_fault: return FaultReason::memory;
    case Stop::misaligned_load: return FaultReason::misaligned_load;
    case Stop::misaligned_store: return FaultReason::misaligned_store;
    case Stop::misaligned_target: return FaultReason::misaligned_target;
    case Stop::illegal_supervisor_resource: return FaultReason::illegal_supervisor_resource;
    case Stop::wrong_entry: return FaultReason::unprepared_entry;
    case Stop::completed:
    case Stop::idle:
    case Stop::yielded: return FaultReason::none;
  }
  std::unreachable();
}

bool redirect_uncovered_entry(State &state) noexcept {
  if (interrupt_service_due(state)) {
    const auto address = state.registers.pc;
    const auto pending = service_interrupts(state);
    if (pending != Stop::completed) {
      state.fault = {.reason = fault_reason(pending), .address = address};
      state.execution = ExecutionState::fault;
      return false;
    }
    if (state.registers.pc != address) { return true; }
  }
  state.execution = ExecutionState::transfer;
  return false;
}

struct NativeSpan {
  std::uint32_t first;
  std::uint32_t end;
  PreparedBlock block;

  [[nodiscard]] bool accepts_entry(std::uint32_t address) const noexcept {
    return address == first || block.accepts_entry(address);
  }
};

// Linked spans often cluster in two guest memory areas. Index each halfword
// within those areas and keep the sorted lookup for sparse layouts.
struct NativeSpanIndex {
  struct Band {
    std::uint32_t first{};
    std::uint32_t bytes{};
    std::vector<std::uint8_t> spans;
  };

  std::array<Band, 2> bands;

  [[nodiscard]] static std::unique_ptr<NativeSpanIndex> create(std::span<const NativeSpan> rest) {
    constexpr auto maximum_extent = 0x10000U;
    if (rest.size() < 2 || rest.size() > std::numeric_limits<std::uint8_t>::max()) { return {}; }
    auto split = rest.size();
    if (rest.back().end - rest.front().first > maximum_extent) {
      std::uint32_t largest_gap{};
      for (std::size_t i = 1; i < rest.size(); ++i) {
        const auto gap = rest[i].first - rest[i - 1].end;
        if (gap > largest_gap) {
          split = i;
          largest_gap = gap;
        }
      }
    }
    const std::array groups{rest.first(split), rest.subspan(split)};
    auto index = std::make_unique<NativeSpanIndex>();
    std::size_t ordinal{};
    for (std::size_t i = 0; i < groups.size(); ++i) {
      const auto group = groups[i];
      if (group.empty()) { continue; }
      auto &band = index->bands[i];
      band.first = group.front().first;
      band.bytes = group.back().end - band.first;
      if (band.bytes > maximum_extent) { return {}; }
      band.spans.resize(band.bytes / 2U);
      for (const auto &span : group) {
        const auto start = (span.first - band.first) / 2U;
        const auto length = (span.end - span.first) / 2U;
        std::ranges::fill(std::span(band.spans).subspan(start, length),
                          static_cast<std::uint8_t>(++ordinal));
      }
    }
    return index;
  }

  [[nodiscard]] std::uint8_t span_at(std::uint32_t address) const noexcept {
    const auto first_offset = address - bands[0].first;
    if (first_offset < bands[0].bytes) { return bands[0].spans[first_offset / 2U]; }
    const auto second_offset = address - bands[1].first;
    return second_offset < bands[1].bytes ? bands[1].spans[second_offset / 2U] : 0;
  }
};

struct NativeVariant {
  std::uint32_t id;
  CodeSelection selection;
  // Single-block images need no second allocation or pointer chase on entry.
  NativeSpan primary;
  std::uint32_t end;
  std::vector<NativeSpan> rest;
  std::unique_ptr<NativeSpanIndex> index;

  [[nodiscard]] const NativeSpan *find(std::uint32_t address) const noexcept {
    if (address < primary.first || address >= end) { return nullptr; }
    if (address < primary.end) { return &primary; }
    if (index != nullptr) {
      const auto ordinal = index->span_at(address);
      return ordinal == 0 ? nullptr : &rest[ordinal - 1U];
    }
    const auto position = std::ranges::partition_point(
        rest, [address](const NativeSpan &span) { return span.first <= address; });
    if (position == rest.begin()) { return nullptr; }
    const auto &span = *std::prev(position);
    return address < span.end ? &span : nullptr;
  }
};

template <typename Prepare>
std::expected<NativeVariant, PreparationError>
prepare_variant(const CodeVariant &specification, const CompileOptions &options, Prepare &prepare) {
  auto spans = std::vector(specification.spans.begin(), specification.spans.end());
  std::ranges::sort(spans, {}, &CodeSpan::address);
  std::optional<NativeVariant> variant;
  for (auto span : spans) {
    if (options.selection != CodeSelection::complete_spans) {
      const auto selected = select_block(span, options);
      if (!selected) { return std::unexpected(selected.error()); }
      span = *selected;
    }
    if (variant && span.address < variant->end) {
      return std::unexpected(
          PreparationError{.address = span.address, .detail = "Blackfin code spans overlap"});
    }
    auto block = prepare(span.address, span.bytes);
    if (!block) { return std::unexpected(block.error()); }
    const auto end = span.address + static_cast<std::uint32_t>(span.bytes.size());
    NativeSpan prepared{.first = span.address, .end = end, .block = std::move(*block)};
    if (!variant) {
      variant.emplace(specification.id, options.selection, std::move(prepared), end);
      variant->rest.reserve(spans.size() - 1);
    } else {
      variant->rest.push_back(std::move(prepared));
      variant->end = end;
    }
  }
  if (!variant) {
    return std::unexpected(
        PreparationError{.address = 0, .detail = "Blackfin code variant requires a span"});
  }
  return std::move(*variant);
}

template <typename PrepareRegion>
std::expected<NativeVariant, PreparationError> prepare_linked_variant(
    const CodeVariant &specification, const CompileOptions &options, PrepareRegion &prepare) {
  auto spans = std::vector(specification.spans.begin(), specification.spans.end());
  std::ranges::sort(spans, {}, &CodeSpan::address);
  std::uint32_t end{};
  for (auto &span : spans) {
    if (options.selection != CodeSelection::complete_spans) {
      const auto selected = select_block(span, options);
      if (!selected) { return std::unexpected(selected.error()); }
      span = *selected;
    }
    if (span.address < end) {
      return std::unexpected(
          PreparationError{.address = span.address, .detail = "Blackfin code spans overlap"});
    }
    if (span.bytes.size() > std::numeric_limits<std::uint32_t>::max() - span.address) {
      return std::unexpected(PreparationError{
          .address = span.address, .detail = "Blackfin code span exceeds address space"});
    }
    end = span.address + static_cast<std::uint32_t>(span.bytes.size());
  }
  auto blocks = prepare(spans);
  if (!blocks) { return std::unexpected(std::move(blocks.error())); }

  const auto make_span = [&](std::size_t index) {
    const auto span = spans[index];
    return NativeSpan{.first = span.address,
                      .end = span.address + static_cast<std::uint32_t>(span.bytes.size()),
                      .block = std::move((*blocks)[index])};
  };
  NativeVariant variant(specification.id, options.selection, make_span(0), end);
  variant.rest.reserve(spans.size() - 1);
  for (std::size_t index = 1; index < spans.size(); ++index) {
    variant.rest.push_back(make_span(index));
  }
  variant.index = NativeSpanIndex::create(variant.rest);
  return variant;
}

template <typename Prepare, typename PrepareRegion>
std::expected<std::vector<NativeVariant>, PreparationError>
prepare_variants(const CodeImage &image,
                 const CompileOptions &options,
                 Prepare prepare,
                 PrepareRegion prepare_region) {
  if (image.variants.empty()) {
    return std::unexpected(
        PreparationError{.address = 0, .detail = "Blackfin code image requires a variant"});
  }
  std::vector<NativeVariant> variants;
  variants.reserve(image.variants.size());
  for (const auto &specification : image.variants) {
    if (std::ranges::find(variants, specification.id, &NativeVariant::id) != variants.end()) {
      return std::unexpected(
          PreparationError{.address = 0, .detail = "Duplicate Blackfin code variant"});
    }
    auto variant = options.link_spans && specification.spans.size() > 1
                       ? prepare_linked_variant(specification, options, prepare_region)
                       : prepare_variant(specification, options, prepare);
    if (!variant) { return std::unexpected(std::move(variant.error())); }
    variants.push_back(std::move(*variant));
  }
  return variants;
}

}

struct NativeImage::Impl {
  Impl(std::string_view identity, std::vector<NativeVariant> prepared, std::vector<std::byte> bytes)
      : report{.identity = std::string(identity)},
        variants(std::move(prepared)),
        artifact(std::move(bytes)) {
    for (const auto &variant : variants) {
      report.native_bytes += variant.primary.block.native_size();
      for (const auto &span : variant.rest) { report.native_bytes += span.block.native_size(); }
    }
  }

  PreparationReport report;
  std::vector<NativeVariant> variants;
  std::vector<std::byte> artifact;
};

struct Core::Impl {
  Impl(Memory mapped_memory, const Io *io) noexcept : memory(mapped_memory, io, &state) {}

  [[nodiscard]] bool
  resolve_entry(std::uint32_t address, const NativeLookup &lookup, const NativeSpan *&span) {
    // Only extended blocks may overlap another instruction at an even halfword.
    if (span != nullptr &&
        ((address & 1U) != 0 || installed->selection != CodeSelection::extended_blocks)) {
      state.fault = {.reason = FaultReason::unprepared_entry, .address = address};
      state.execution = ExecutionState::fault;
      return false;
    }
    if (redirect_uncovered_entry(state)) {
      span = nullptr;
      return true;
    }
    if (state.execution != ExecutionState::transfer || lookup.find == nullptr) { return false; }
    span = select_target(lookup.find(lookup.owner, address), address, lookup.images_stable_for_run);
    if (span == nullptr) { return false; }
    state.execution = ExecutionState::yielded;
    // A resolver may request a yield even when it supplies a valid target.
    return yield == 0;
  }

  [[nodiscard]] const NativeSpan *
  select_target(NativeTarget target, std::uint32_t address, bool borrow);

  void retain_image() noexcept {
    if (const auto *pending = std::exchange(borrowed_image, nullptr)) { image = *pending; }
  }

  State state{};
  MemoryBus memory;
  const Bus bus{memory.bindings()};
  NativeImage image;
  const NativeImage *borrowed_image{};
  const NativeVariant *installed{};
  std::uint8_t yield{};
};

PreparationReport NativeImage::report() const {
  return impl_ ? impl_->report : PreparationReport{};
}

std::span<const std::byte> NativeImage::artifact() const noexcept {
  return impl_ ? std::span(impl_->artifact) : std::span<const std::byte>{};
}

bool NativeImage::accepts_entry(CodeLocation location) const noexcept {
  if (!impl_) { return false; }
  const auto selected = std::ranges::find(impl_->variants, location.variant, &NativeVariant::id);
  if (selected == impl_->variants.end()) { return false; }
  const auto *span = selected->find(location.address);
  return span != nullptr && span->accepts_entry(location.address);
}

std::size_t NativeImage::prepared_span_size(CodeLocation location) const noexcept {
  if (!impl_) { return 0; }
  const auto selected = std::ranges::find(impl_->variants, location.variant, &NativeVariant::id);
  if (selected == impl_->variants.end()) { return 0; }
  const auto *span = selected->find(location.address);
  return span != nullptr && span->first == location.address ? span->end - span->first : 0;
}

Core::Core(Memory memory, const Io *io) : impl_(std::make_unique<Impl>(memory, io)) {}

Core::~Core() = default;

std::string_view Core::compiler_identity() noexcept {
  return native_compiler_identity;
}

std::expected<NativeImage, PreparationError> Core::compile(const CodeImage &image,
                                                           const CompileOptions &options) {
  std::vector<std::byte> artifact;
  if (options.retain_artifact) {
    const auto &target = PreparedBlock::artifact_target();
    if (!target) {
      return std::unexpected(PreparationError{.address = 0, .detail = target.error()});
    }
    artifact = begin_artifact(image, options, *target);
  }
  auto variants = prepare_variants(
      image,
      options,
      [&](std::uint32_t address, auto bytes) {
        std::vector<std::byte> object;
        auto block = PreparedBlock::prepare(address,
                                            bytes,
                                            options.use_ram_page_table,
                                            options.retain_artifact ? &object : nullptr);
        if (block && options.retain_artifact) { append_artifact_object(artifact, object); }
        return block;
      },
      [&](std::span<const CodeSpan> spans) {
        std::vector<std::byte> object;
        auto blocks = PreparedBlock::prepare_region(
            spans, options.use_ram_page_table, options.retain_artifact ? &object : nullptr);
        if (blocks && options.retain_artifact) { append_artifact_object(artifact, object); }
        return blocks;
      });
  if (!variants) { return std::unexpected(std::move(variants.error())); }
  if (options.retain_artifact) { finish_artifact(artifact); }

  NativeImage result;
  result.impl_ = std::make_shared<NativeImage::Impl>(
      image.identity, std::move(*variants), std::move(artifact));
  return result;
}

std::expected<NativeImage, PreparationError> Core::load(const CodeImage &image,
                                                        const CompileOptions &options,
                                                        std::span<const std::byte> artifact) {
  const auto &target = PreparedBlock::artifact_target();
  if (!target) { return std::unexpected(PreparationError{.address = 0, .detail = target.error()}); }
  auto payload = read_artifact(image, options, *target, artifact);
  if (!payload) {
    return std::unexpected(PreparationError{
        .address = 0, .detail = "Invalid or incompatible Blackfin native artifact"});
  }
  auto variants = prepare_variants(
      image,
      options,
      [&](std::uint32_t address, auto bytes) -> std::expected<PreparedBlock, PreparationError> {
        const auto object = take_artifact_object(*payload);
        if (!object) {
          return std::unexpected(
              PreparationError{.address = address, .detail = "Missing Blackfin native object"});
        }
        return PreparedBlock::load({.address = address, .bytes = bytes}, *object);
      },
      [&](std::span<const CodeSpan> spans)
          -> std::expected<std::vector<PreparedBlock>, PreparationError> {
        const auto object = take_artifact_object(*payload);
        if (!object) {
          return std::unexpected(PreparationError{.address = spans.front().address,
                                                  .detail = "Missing Blackfin native region"});
        }
        return PreparedBlock::load_region(spans, *object);
      });
  if (!variants) { return std::unexpected(std::move(variants.error())); }
  if (!payload->empty()) {
    return std::unexpected(
        PreparationError{.address = 0, .detail = "Unexpected data after Blackfin native objects"});
  }

  NativeImage result;
  result.impl_ =
      std::make_shared<NativeImage::Impl>(image.identity,
                                          std::move(*variants),
                                          std::vector<std::byte>(artifact.begin(), artifact.end()));
  return result;
}

void Core::install(const NativeImage &image, std::uint32_t variant) {
  if (!image.impl_) { throw std::invalid_argument("Empty Blackfin native image"); }
  const auto &variants = image.impl_->variants;
  const auto selected = std::ranges::find(variants, variant, &NativeVariant::id);
  if (selected == variants.end()) { throw std::invalid_argument("Unknown Blackfin code variant"); }
  impl_->image = image;
  impl_->borrowed_image = nullptr;
  impl_->installed = &*selected;
}

const State &Core::state() const noexcept {
  return impl_->state;
}

Registers Core::registers() const noexcept {
  return impl_->state.registers;
}

Progress Core::progress() const noexcept {
  return impl_->state.progress;
}

void Core::set_registers(const Registers &registers) noexcept {
  impl_->state.registers = registers;
  impl_->state.fault = {};
  impl_->state.execution = ExecutionState::ready;
}

void Core::set_memory(Memory memory) {
  impl_->memory.set_memory(memory);
}

Snapshot Core::save() const {
  Snapshot snapshot;
  snapshot.state_ = impl_->state;
  snapshot.image_ = impl_->borrowed_image == nullptr ? impl_->image : *impl_->borrowed_image;
  if (impl_->installed != nullptr) { snapshot.variant_ = impl_->installed->id; }
  return snapshot;
}

void Core::restore(const Snapshot &snapshot) {
  if (snapshot.image_.impl_) {
    install(snapshot.image_, snapshot.variant_);
  } else {
    impl_->installed = nullptr;
    impl_->borrowed_image = nullptr;
    impl_->image = {};
  }
  impl_->state = snapshot.state_;
  impl_->yield = 0;
}

void Core::reset(std::uint32_t address) noexcept {
  impl_->state = {.registers = {.pc = address}};
  impl_->yield = 0;
}

RunResult Core::run(std::uint64_t instruction_budget) {
  return run_with_limit(instruction_budget, std::nullopt);
}

RunResult Core::run_until(std::uint64_t cycle, std::uint64_t instruction_budget) {
  return run_with_limit(instruction_budget, cycle);
}

RunResult
Core::run_until(std::uint64_t cycle, std::uint64_t instruction_budget, NativeLookup lookup) {
  return run_with_limit(instruction_budget, cycle, lookup);
}

const NativeSpan *
Core::Impl::select_target(NativeTarget target, std::uint32_t address, bool borrow) {
  if (target.image == nullptr || !target.image->impl_) { return nullptr; }
  const auto &variants = target.image->impl_->variants;
  const auto *selected = &variants.front();
  if (selected->id != target.variant) {
    const auto match =
        std::ranges::find(variants.begin() + 1, variants.end(), target.variant, &NativeVariant::id);
    if (match == variants.end()) { return nullptr; }
    selected = &*match;
  }
  const auto *span = &selected->primary;
  if (span->first != address) {
    span = selected->find(address);
    if (span == nullptr || !span->accepts_entry(address)) { return nullptr; }
  }
  if (borrow) {
    borrowed_image = target.image;
  } else {
    image = *target.image;
    borrowed_image = nullptr;
  }
  installed = &*selected;
  return span;
}

RunResult Core::run_with_limit(std::uint64_t instruction_budget,
                               std::optional<std::uint64_t> cycle,
                               NativeLookup lookup) {
  auto &core = *impl_;
  auto &state = core.state;
  if (state.execution == ExecutionState::waiting || state.execution == ExecutionState::fault) {
    return {.execution = state.execution, .progress = {}, .fault = state.fault};
  }
  auto remaining = instruction_budget;
  const auto initial_cycles = state.progress.cycles;
  auto cycle_budget = std::numeric_limits<std::uint64_t>::max();
  if (cycle) { cycle_budget = *cycle > initial_cycles ? *cycle - initial_cycles : 0; }
  state.execution = ExecutionState::yielded;
  NativeExecution execution(state, core.bus);
  while (remaining != 0 && core.yield == 0 &&
         state.progress.cycles - initial_cycles < cycle_budget) {
    const auto address = state.registers.pc;
    const auto *span = core.installed == nullptr ? nullptr : core.installed->find(address);
    const bool preinstalled = span != nullptr && span->accepts_entry(address);
    if (!preinstalled) {
      if (!core.resolve_entry(address, lookup, span)) { break; }
      if (span == nullptr) { continue; } // An interrupt redirected the PC.
    }
    const auto cycles_left = cycle_budget - (state.progress.cycles - initial_cycles);
    // Resolving an uncovered entry already checks events at this boundary.
    const auto stop =
        span->block.run_entered(execution, remaining, core.yield, cycles_left, preinstalled);
    if (stop == Stop::completed) { continue; }
    if (stop == Stop::idle) {
      state.execution = ExecutionState::waiting;
    } else if (stop != Stop::yielded) {
      state.fault = {.reason = fault_reason(stop), .address = state.registers.pc};
      state.execution = ExecutionState::fault;
    }
    break;
  }
  core.retain_image();
  core.yield = 0;
  const Progress completed{.instructions = instruction_budget - remaining,
                           .cycles = state.progress.cycles - initial_cycles};
  state.progress.instructions += completed.instructions;
  return {.execution = state.execution, .progress = completed, .fault = state.fault};
}

void Core::request_yield() noexcept {
  impl_->yield = 1;
}

void Core::resume_from_stop() noexcept {
  if (impl_->state.execution == ExecutionState::waiting) {
    impl_->state.execution = ExecutionState::ready;
  }
}

void Core::latch_interrupt(std::uint8_t source) noexcept {
  if (source >= 6U && source < 16U) { impl_->state.events.latched |= 1U << source; }
}

}

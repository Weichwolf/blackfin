// SPDX-License-Identifier: GPL-3.0-only
#include "jit/llvm/prepare.hpp"

#include "blackfin/core.hpp"
#include "blackfin/memory.hpp"
#include "decode.hpp"
#include "runtime.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <llvm/ADT/StringRef.h>
#include <llvm/Analysis/CGSCCPassManager.h>
#include <llvm/Analysis/LoopAnalysisManager.h>
#include <llvm/Config/llvm-config.h>
#include <llvm/ExecutionEngine/Orc/CompileUtils.h>
#include <llvm/ExecutionEngine/Orc/IRCompileLayer.h>
#include <llvm/ExecutionEngine/Orc/JITTargetMachineBuilder.h>
#include <llvm/ExecutionEngine/Orc/LLJIT.h>
#include <llvm/IR/Attributes.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Dominators.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/MDBuilder.h>
#include <llvm/IR/Metadata.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/PassManager.h>
#include <llvm/IR/Value.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Support/Alignment.h>
#include <llvm/Support/Casting.h>
#include <llvm/Support/Error.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/Transforms/InstCombine/InstCombine.h>
#include <llvm/Transforms/Scalar/DeadStoreElimination.h>
#include <llvm/Transforms/Scalar/EarlyCSE.h>
#include <llvm/Transforms/Scalar/SimplifyCFG.h>
#include <llvm/Transforms/Utils/PromoteMemToReg.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace blackfin {
namespace {

constexpr auto low_mask = 0x0000ffffU;
constexpr auto byte_mask = 0xffU;
constexpr auto astat_mask = 0x030f316fU;
constexpr auto zero_flag = 1U;
constexpr auto negative_flag = 1U << 1U;
constexpr auto carry_flags = (1U << 12U) | (1U << 2U);
constexpr auto high_carry_flag = 1U << 13U;
constexpr auto overflow_flags = (1U << 24U) | (1U << 3U);
constexpr auto overflow_sticky = 1U << 25U;
constexpr auto accumulator_0_overflow = 1U << 16U;
constexpr auto quotient_flag = 1U << 6U;
constexpr auto biased_rounding = 1U << 8U;
constexpr auto word_bits = 32U;
constexpr auto halfword_bits = 16U;
constexpr auto halfword_bytes = 2U;
constexpr auto starts_per_word = static_cast<unsigned>(std::numeric_limits<std::uint64_t>::digits);
constexpr auto accumulator_bits = 40U;
constexpr auto condition_flag = 1U << 5U;
constexpr auto cycle_counter_enable = 1U << 1U;
constexpr std::size_t standard_guarded_run = 8;
constexpr std::size_t maximum_guarded_run = 12;
constexpr auto mispredicted_cycles = 9U;
constexpr auto entry_symbol = "blackfin_block";

bool requires_supervisor(Register reg) noexcept {
  return reg >= Register::usp && reg <= Register::reti;
}

std::uint32_t nominal_cycles(const Instruction &decoded) noexcept {
  const auto &operation = decoded.operation;
  if (std::holds_alternative<Branch>(operation)) { return 5; }
  if (const auto *control = std::get_if<Control>(&operation)) {
    switch (*control) {
      case Control::return_subroutine:
      case Control::return_interrupt: return 5;
      case Control::core_sync:
      case Control::system_sync: return 10;
      default: return 1;
    }
  }
  if (const auto *interrupt = std::get_if<InterruptControl>(&operation)) {
    return interrupt->operation == InterruptOperation::disable ? 1U : 3U;
  }
  if (const auto *data = std::get_if<DataBinary>(&operation)) {
    return data->operation == BinaryOperation::multiply ? 3U : 1U;
  }
  if (const auto *stack = std::get_if<StackRegisters>(&operation)) {
    return stack->push ? 14U : 11U;
  }
  if (const auto *frame = std::get_if<StackFrame>(&operation)) { return frame->link ? 3U : 2U; }
  return 1;
}

bool plain_register(Register reg) noexcept {
  return reg <= Register::fp;
}

bool groupable_move_register(Register reg) noexcept {
  // Loop state, supervisor checks and the cycle latch require scalar retirement.
  return reg <= Register::l3 || reg == Register::rets || reg == Register::astat ||
         (reg >= Register::a0x && reg <= Register::a1w);
}

bool is_stack_transfer(const Instruction &decoded) noexcept {
  return std::holds_alternative<StackRegister>(decoded.operation) ||
         std::holds_alternative<StackRegisters>(decoded.operation) ||
         std::holds_alternative<StackFrame>(decoded.operation);
}

bool can_group(const Instruction &decoded) noexcept {
  if (decoded.memory_slots) {
    // A retry replays the whole packet. A store must be its last memory access.
    const auto &[first, second] = *decoded.memory_slots;
    if (std::endian::native != std::endian::little ||
        (std::holds_alternative<Store>(first) && std::holds_alternative<Load>(second))) {
      return false;
    }
  }
  // These operations leave the loop registers and event state untouched.
  const auto &op = decoded.operation;
  if (const auto *control = std::get_if<Control>(&op)) { return *control == Control::nop; }
  if (const auto *load = std::get_if<ImmediateLoad>(&op)) {
    return load->destination <= Register::l3;
  }
  if (const auto *load = std::get_if<Load>(&op)) {
    const auto address = load->address;
    return std::endian::native == std::endian::little && plain_register(load->destination) &&
           (plain_register(address) || (address >= Register::i0 && address <= Register::i3));
  }
  if (const auto *store = std::get_if<Store>(&op)) {
    const auto address = store->address;
    return std::endian::native == std::endian::little && plain_register(store->source) &&
           (plain_register(address) || (address >= Register::i0 && address <= Register::i3));
  }
  if (const auto *stack = std::get_if<StackRegister>(&op)) {
    return std::endian::native == std::endian::little && groupable_move_register(stack->reg);
  }
  if (is_stack_transfer(decoded)) { return std::endian::native == std::endian::little; }
  if (const auto *move = std::get_if<RegisterMove>(&op)) {
    return groupable_move_register(move->source) && groupable_move_register(move->destination);
  }
  return std::holds_alternative<PointerAdd>(op) || std::holds_alternative<DataAdd>(op) ||
         std::holds_alternative<DataAddShift>(op) || std::holds_alternative<DataBinary>(op) ||
         std::holds_alternative<DataUnary>(op) || std::holds_alternative<PointerCompute>(op) ||
         std::holds_alternative<DataShift>(op) || std::holds_alternative<RegisterShift>(op) ||
         std::holds_alternative<PointerSum>(op) || std::holds_alternative<Compare>(op) ||
         std::holds_alternative<StatusBit>(op) || std::holds_alternative<ConditionTransfer>(op) ||
         std::holds_alternative<LogicalImmediate>(op) || std::holds_alternative<PackHalves>(op) ||
         std::holds_alternative<ByteAlign>(op) || std::holds_alternative<BitField>(op) ||
         std::holds_alternative<SignBits>(op) || std::holds_alternative<DagModify>(op) ||
         std::holds_alternative<HalfwordArithmetic>(op) ||
         std::holds_alternative<HalfwordShift>(op) ||
         std::holds_alternative<PackedLogicalShift>(op) ||
         std::holds_alternative<DspWordShift>(op) || std::holds_alternative<PackedArithmetic>(op) ||
         std::holds_alternative<QuadArithmetic>(op) ||
         std::holds_alternative<AccumulatorClear>(op) ||
         std::holds_alternative<AccumulatorLoad>(op) ||
         std::holds_alternative<AccumulatorShift>(op) ||
         std::holds_alternative<AccumulatorAdd>(op) || std::holds_alternative<DspMac>(op) ||
         std::holds_alternative<DspMultiply>(op) || std::holds_alternative<Rotate>(op);
}

bool can_end_group(const Instruction &decoded) noexcept {
  const auto *control = std::get_if<Control>(&decoded.operation);
  return std::holds_alternative<Branch>(decoded.operation) ||
         std::holds_alternative<ConditionalBranch>(decoded.operation) ||
         (control != nullptr && *control == Control::return_subroutine);
}

std::size_t guarded_run_size(std::span<const Instruction> decoded, std::size_t limit) {
  const auto prefix = decoded.first(std::min(decoded.size(), maximum_guarded_run));
  const auto boundary = std::ranges::find_if_not(prefix, can_group);
  auto count = static_cast<std::size_t>(boundary - prefix.begin());
  if (boundary != prefix.end() && can_end_group(*boundary)) { ++count; }
  if (count <= limit) { return count; }

  // A transfer immediately after a full prefix can share its retirement.
  if (count == limit + 1 && can_end_group(prefix[count - 1])) { return count; }

  // Keep a nearby forward conditional with the operations computing its condition.
  const auto *branch = std::get_if<ConditionalBranch>(&prefix[count - 1].operation);
  return branch != nullptr && branch->displacement > 0 ? count : limit;
}

bool reads_loop_cycle_counter(const Instruction &instruction) noexcept {
  const auto *move = std::get_if<RegisterMove>(&instruction.operation);
  return move != nullptr && !instruction.memory_slots && move->condition == MoveCondition::always &&
         plain_register(move->destination) &&
         (move->source == Register::cycles || move->source == Register::cycles2);
}

std::span<const Instruction> loop_body(std::uint32_t address,
                                       std::span<const Instruction> decoded,
                                       std::uint32_t bottom) noexcept {
  constexpr std::size_t max_body = 32;
  auto pc = address;
  std::size_t count{};
  for (const auto &op : decoded.first(std::min(decoded.size(), max_body))) {
    const bool conditional_exit =
        pc == bottom && std::holds_alternative<ConditionalBranch>(op.operation);
    if (pc > bottom || (!can_group(op) && !conditional_exit && !reads_loop_cycle_counter(op)) ||
        is_stack_transfer(op)) {
      return {};
    }
    if (op.memory_slots && std::holds_alternative<Store>((*op.memory_slots)[0]) &&
        !std::holds_alternative<std::monostate>((*op.memory_slots)[1])) {
      return {};
    }
    ++count;
    if (pc == bottom) { return decoded.first(count); }
    pc += static_cast<std::uint32_t>(op.size_bytes);
  }
  return {};
}

std::uint32_t guard_cycle_bound(std::span<const Instruction> decoded) noexcept {
  // The condition can depend on earlier effects in the run. Guard both paths.
  const bool conditional = std::holds_alternative<ConditionalBranch>(decoded.back().operation);
  auto cycles = conditional ? mispredicted_cycles : 0U;
  const auto fixed = conditional ? decoded.first(decoded.size() - 1) : decoded;
  for (const auto &op : fixed) { cycles += nominal_cycles(op); }
  return cycles;
}

constexpr std::uint32_t conditional_cycles(const ConditionalBranch &branch, bool taken) noexcept {
  if (taken) { return branch.predict_taken ? 5U : mispredicted_cycles; }
  return branch.predict_taken ? mispredicted_cycles : 1U;
}

std::uint32_t sign_extend(std::uint16_t immediate) noexcept {
  return static_cast<std::uint32_t>(
      static_cast<std::int32_t>(std::bit_cast<std::int16_t>(immediate)));
}

Register loop_register(Register first, unsigned index) noexcept {
  return static_cast<Register>(static_cast<unsigned>(first) + index);
}

constexpr auto reduction_turns = 16U;
constexpr auto reduction_word_bytes = static_cast<unsigned>(MemoryWidth::word);
constexpr auto reduction_span = reduction_turns * reduction_word_bytes;

struct MacReduction {
  std::array<Load, 2> streams;
  unsigned index;
  MacLane lane;
};

struct ReductionStream {
  llvm::Value *position;
  llvm::Value *cursor;
};

std::optional<MacReduction> mac_reduction(std::span<const Instruction> body) {
  if (body.size() != 3 || std::ranges::any_of(body, [](const Instruction &instruction) {
        return instruction.memory_slots.has_value();
      })) {
    return {};
  }
  const auto *const first = std::get_if<Load>(&body[0].operation);
  const auto *const second = std::get_if<Load>(&body[1].operation);
  const auto *const mac = std::get_if<DspMac>(&body[2].operation);
  const auto linear = [](const Load *load) {
    return load != nullptr && load->address >= Register::p0 && load->address <= Register::fp &&
           load->destination <= Register::r7 && load->displacement == 0 &&
           load->width == MemoryWidth::word && load->part == LoadPart::word &&
           (load->update == PointerUpdate::increment || load->update == PointerUpdate::decrement);
  };
  if (!linear(first) || !linear(second) || mac == nullptr || first->address == second->address ||
      first->destination == second->destination) {
    return {};
  }
  const bool ordered = mac->left == first->destination && mac->right == second->destination;
  const bool reversed = mac->left == second->destination && mac->right == first->destination;
  if (!ordered && !reversed) { return {}; }
  for (unsigned index = 0; index < mac->lanes.size(); ++index) {
    auto lane = mac->lanes[index];
    const auto &other = mac->lanes[1U - index];
    if (lane.operation != MacOperation::add || lane.mode != MultiplyMode::signed_integer ||
        lane.mixed || lane.writeback || other.operation != MacOperation::read || other.writeback) {
      continue;
    }
    if (reversed) { std::swap(lane.left_high, lane.right_high); }
    return MacReduction{.streams = {*first, *second}, .index = index, .lane = lane};
  }
  return {};
}

struct ArithmeticResult {
  llvm::Value *value;
  llvm::Value *carry;
  llvm::Value *overflow;
};

struct SaturationResult {
  llvm::Value *value;
  llvm::Value *overflow;
};

struct BranchDecision {
  llvm::Value *next_pc;
  llvm::ConstantInt *target;
  llvm::Value *cycles;
};

struct MacStatus {
  std::uint32_t mask;
  llvm::Value *bits;
};

constexpr bool integer_multiply(MultiplyMode mode) noexcept {
  return mode == MultiplyMode::signed_integer || mode == MultiplyMode::unsigned_integer;
}

constexpr bool signed_multiply(MultiplyMode mode, bool mixed) noexcept {
  return mixed || (mode != MultiplyMode::unsigned_fractional &&
                   mode != MultiplyMode::truncated_unsigned_fractional &&
                   mode != MultiplyMode::unsigned_integer);
}

constexpr std::array accumulator_words{Register::a0w, Register::a1w};
constexpr std::array accumulator_extensions{Register::a0x, Register::a1x};

// Signed widths include the sign bit even when the product is unsigned.
unsigned signed_product_width(MultiplyMode mode, bool mixed) noexcept {
  if (mixed) { return word_bits; }
  return signed_multiply(mode, false) && integer_multiply(mode) ? word_bits : word_bits + 1U;
}

bool accumulator_extension(Register reg) noexcept {
  return reg == Register::a0x || reg == Register::a1x;
}

class Lowering {
public:
  Lowering(llvm::Module &module, std::uint32_t first_address, bool use_ram_page_table);
  void instructions(std::uint32_t address, std::span<const Instruction> decoded);
  void next_span();
  void finish();

private:
  void
  instruction(std::uint32_t address, const Instruction &decoded, llvm::BasicBlock *entry = nullptr);
  std::uint32_t guarded_run(std::uint32_t address,
                            std::span<const Instruction> decoded,
                            llvm::BasicBlock *entry_override = nullptr);
  void guard_loop_bottom(unsigned index,
                         std::uint32_t address,
                         std::uint32_t length,
                         llvm::BasicBlock *next,
                         llvm::BasicBlock *scalar);
  llvm::Value *location(Register reg);
  llvm::Value *read(Register reg);
  void write(Register reg, llvm::Value *value);
  void latch_cycle_high(Register source);
  void flush_counter(llvm::IRBuilder<> &path);
  void publish_progress(llvm::IRBuilder<> &path);
  llvm::Value *reload_progress();
  llvm::Value *advance_cycles(llvm::Value *elapsed);
  void
  retire_run(llvm::Value &next_pc, llvm::Value *remaining, std::size_t count, llvm::Value *elapsed);
  llvm::Value *unmasked_interrupts();
  llvm::Value *poll_events(llvm::Value &cycle, llvm::Value *next_pc, bool check_interrupts);
  bool memory_slot(const MemorySlot &slot, llvm::BasicBlock *retry, std::uint32_t prefix_cycles);
  bool parallel(std::uint32_t address,
                const Instruction &decoded,
                const std::array<MemorySlot, 2> &slots,
                llvm::BasicBlock *retry = nullptr,
                std::uint32_t prefix_cycles = 0);
  void load(const ImmediateLoad &operation);
  void
  load(const Load &operation, llvm::BasicBlock *retry = nullptr, std::uint32_t prefix_cycles = 0);
  void logical(const LogicalImmediate &operation);
  bool move(const RegisterMove &operation);
  void write_register_move(Register destination, llvm::Value *value);
  bool control_effects(Control operation);
  bool stack_effects(const Instruction &decoded,
                     llvm::BasicBlock *retry = nullptr,
                     std::uint32_t prefix_cycles = 0);
  bool dsp_effects(const Instruction &decoded);
  void compare(const Compare &operation);
  void add(const DataAdd &operation);
  void add_shift(const DataAddShift &operation);
  void divide_step(const DivisionStep &operation);
  void binary(const DataBinary &operation);
  void unary(const DataUnary &operation);
  void count_sign_bits(const SignBits &operation);
  void dsp_negate(const DataUnary &operation, llvm::Value *source);
  void vector_negate(const DataUnary &operation, llvm::Value *source);
  SaturationResult saturating_absolute(llvm::Value *source);
  void vector_absolute(const DataUnary &operation, llvm::Value *source);
  void pack_halves(const PackHalves &operation);
  void bit_field(const BitField &operation);
  llvm::Value *field_mask(llvm::Value *length);
  void pointer_compute(const PointerCompute &operation);
  llvm::Value *add_reverse_carry(llvm::Value *left, llvm::Value *right);
  void modify_dag(const DagModify &operation);
  llvm::Value *half(llvm::Value *value, bool high);
  llvm::Value *replace_half(llvm::Value *word, bool high, llvm::Value *value);
  void write_half(Register destination, llvm::Value *value, bool high);
  void halfword(const HalfwordArithmetic &operation);
  void half_shift(const HalfwordShift &operation);
  void packed_shift(const PackedLogicalShift &operation);
  void packed(const PackedArithmetic &operation);
  void quad(const QuadArithmetic &operation);
  SaturationResult scaled_arithmetic(
      llvm::Value *left, llvm::Value *right, bool subtract, PackedScale scale, bool saturating);
  void clear_accumulators(const AccumulatorClear &operation);
  void load_accumulator(const AccumulatorLoad &operation);
  llvm::Value *read_accumulator(unsigned index);
  void write_accumulator(unsigned index, llvm::Value *value, unsigned bits = accumulator_bits);
  SaturationResult
  saturate(llvm::Value *value, unsigned result_bits, bool signed_result, unsigned source_width = 0);
  void shift_accumulator(const AccumulatorShift &operation);
  void add_accumulators(const AccumulatorAdd &operation);
  llvm::Value *
  multiply_halves(const std::array<llvm::Value *, 2> &halves, MultiplyMode mode, bool mixed);
  llvm::Value *mac_accumulate(const MacLane &lane,
                              const std::array<llvm::Value *, 2> &sources,
                              unsigned index,
                              MacStatus &status);
  llvm::Value *product_writeback(
      llvm::Value *value, bool fullword, MultiplyMode mode, bool mixed, MacStatus &status);
  void multiply_accumulate(const DspMac &operation);
  void multiply(const DspMultiply &operation);
  void rotate(const Rotate &operation);
  void status_bit(const StatusBit &operation);
  void condition_transfer(const ConditionTransfer &operation);
  void shift(const DataShift &operation);
  void shift(const RegisterShift &operation);
  void shift(const DspWordShift &operation);
  llvm::Value *signed_shift_count(const std::variant<std::int32_t, Register> &source);
  ArithmeticResult
  compute_arithmetic(llvm::Value *left, llvm::Value *right, bool subtract, bool saturate);
  llvm::Value *arithmetic(llvm::Value *left, llvm::Value *right, bool subtract, bool saturate);
  llvm::Value *negative(llvm::Value *value);
  llvm::Value *nz(llvm::Value *value);
  llvm::Value *flag(llvm::Value *condition, std::uint32_t bits);
  void update_status(std::uint32_t mask, llvm::Value *bits);
  void store(const Store &operation, llvm::BasicBlock *retry = nullptr);
  void store_at(llvm::Value *address,
                llvm::Value *value,
                StorePart part,
                llvm::BasicBlock *retry = nullptr);
  void store_memory(llvm::Value *address,
                    MemoryWidth width,
                    llvm::Value *value,
                    llvm::BasicBlock *retry);
  void
  require_aligned(llvm::Value *address, MemoryWidth width, Stop fault, llvm::BasicBlock *retry);
  llvm::Value *ram_position(llvm::Value *windows,
                            std::uint32_t size,
                            llvm::Value *address,
                            llvm::BasicBlock &hit,
                            llvm::PHINode **notify = nullptr);
  llvm::Value *load_at(llvm::Value *address,
                       MemoryWidth width,
                       bool sign_extend = false,
                       llvm::BasicBlock *retry = nullptr,
                       std::uint32_t prefix_cycles = 0);
  llvm::Value *load_memory(llvm::Value *address,
                           MemoryWidth width,
                           llvm::BasicBlock *retry,
                           std::uint32_t prefix_cycles);
  llvm::Value *
  read_register_view(llvm::Value *address, MemoryWidth width, std::uint32_t prefix_cycles);
  llvm::Value *modified_index(Register reg, llvm::Value *position, llvm::Value *delta);
  void update_pointer(
      Register reg, llvm::Value *base, PointerUpdate action, MemoryWidth width, Register modifier);
  void stack_register(const StackRegister &operation,
                      llvm::BasicBlock *retry = nullptr,
                      std::uint32_t prefix_cycles = 0);
  void stack_registers(const StackRegisters &operation, llvm::BasicBlock *retry = nullptr);
  void stack_registers_scalar(const StackRegisters &operation);
  void stack_frame(const StackFrame &operation, llvm::BasicBlock *retry = nullptr);
  void stack_frame_scalar(const StackFrame &operation);
  llvm::Value *
  mapped_stack(llvm::Value *first, std::uint32_t bytes, bool push, llvm::BasicBlock *fallback);
  void interrupt_control(const InterruptControl &operation);

  struct LoopEdge {
    std::uint32_t bottom;
    std::uint32_t top;
    unsigned index;
  };

  struct LoopBudget {
    llvm::Value *instructions;
    llvm::Value *cycles;
    llvm::Value *timer;
    llvm::Value *turns;
  };

  llvm::BasicBlock *loop_grant(std::uint32_t address, std::span<const Instruction> decoded);
  llvm::Value *active_loop(const LoopEdge &edge, std::uint32_t next, llvm::Value *count);
  llvm::Value *loop_ram_disjoint_from_state(llvm::Value *windows);
  llvm::Value *turn_quota(LoopBudget budget,
                          std::span<const Instruction> body,
                          std::uint32_t cycles,
                          std::uint32_t exit_extra_cycles);
  ReductionStream reduction_stream(const Load &stream, llvm::BasicBlock *retry);
  void reduce_mac(const MacReduction &reduction, llvm::BasicBlock *retry);
  const LoopEdge *loop_edge(std::uint32_t address) const;
  llvm::ConstantInt *loop_target(std::uint32_t address);
  void setup_loop(std::uint32_t address, const LoopSetup &operation);
  llvm::Value *next_address(std::uint32_t address, std::uint32_t sequential);
  void dispatch_group(llvm::Value &next_pc,
                      std::uint32_t sequential,
                      llvm::ConstantInt *target,
                      bool unconditional,
                      bool retires_loop,
                      llvm::ConstantInt *loop_head);
  llvm::Value *guarded_target(std::uint32_t address,
                              const Instruction &op,
                              llvm::Value *remaining,
                              std::size_t count,
                              std::uint32_t cycles);
  llvm::Value *branch_target(std::uint32_t address, const Branch &operation);
  llvm::Value *branch_taken(const ConditionalBranch &branch);
  BranchDecision
  decide_branch(std::uint32_t address, const ConditionalBranch &branch, llvm::Value *fallthrough);
  void dispatch_next(llvm::Value &next_pc,
                     std::uint32_t sequential,
                     llvm::ConstantInt *known_target,
                     bool has_fallthrough);
  bool effects(std::uint32_t address, const Instruction &decoded);
  llvm::Value *runtime_call(RuntimeOperation operation,
                            llvm::Value *address = nullptr,
                            llvm::Value *value = nullptr);
  llvm::BasicBlock *fault_block(llvm::Value *condition);
  void
  probable_branch(llvm::Value *condition, llvm::BasicBlock *likely, llvm::BasicBlock *unlikely);
  void fail_if(llvm::Value *condition, Stop stop);
  void return_with_progress(llvm::IRBuilder<> &path, llvm::Value *stop);

  // Architectural writes are emitted after both memory slots have executed.
  std::optional<std::vector<std::pair<Register, llvm::Value *>>> pending_writes_;
  llvm::IRBuilder<> builder_;
  const bool use_ram_page_table_;
  llvm::FunctionType *dispatch_type_;
  llvm::Function *function_;
  llvm::Value *registers_;
  llvm::AllocaInst *pc_;
  llvm::Value *state_pc_;
  llvm::Value *runtime_;
  llvm::Value *dispatch_;
  llvm::AllocaInst *remaining_;
  llvm::AllocaInst *counter_cycle_anchor_;
  llvm::Value *remaining_output_;
  llvm::Value *yield_;
  llvm::Value *cycles_high_;
  llvm::Value *cycles_low_;
  llvm::Value *counter_config_;
  llvm::AllocaInst *elapsed_cycles_;
  llvm::Value *state_cycles_;
  llvm::Value *timer_deadline_;
  llvm::Value *latched_interrupts_;
  llvm::Value *interrupt_mask_;
  llvm::Value *cycle_budget_;
  llvm::Value *native_reads_;
  llvm::Value *read_windows_;
  llvm::Value *native_writes_;
  llvm::Value *entry_cycles_;
  llvm::BasicBlock *resume_;
  llvm::BasicBlock *exit_;
  llvm::BasicBlock *next_;
  llvm::SwitchInst *targets_;
  std::vector<LoopEdge> loop_edges_;
  // Bounds hold within one guarded instruction run or one loop turn.
  std::array<unsigned, 2> accumulator_widths_{accumulator_bits, accumulator_bits};
  bool loop_ram_only_{};
  std::vector<std::pair<llvm::SwitchInst *, llvm::ConstantInt *>> static_edges_;
};

Lowering::Lowering(llvm::Module &module, std::uint32_t first_address, bool use_ram_page_table)
    : builder_(module.getContext()), use_ram_page_table_(use_ram_page_table) {
  auto *const pointer = builder_.getPtrTy();
  auto *const word = builder_.getInt32Ty();
  dispatch_type_ =
      llvm::FunctionType::get(builder_.getInt64Ty(), {pointer, word, word, word}, false);
  auto *const entry_type = llvm::FunctionType::get(
      word, {pointer, pointer, pointer, pointer, builder_.getInt64Ty()}, false);
  function_ =
      llvm::Function::Create(entry_type, llvm::Function::ExternalLinkage, entry_symbol, module);
  auto *const state = function_->getArg(0);
  auto *const bindings = function_->getArg(1);
  remaining_output_ = function_->getArg(2);
  yield_ = function_->getArg(3);
  cycle_budget_ = function_->getArg(4);
  const auto new_block = [&module, this](const char *name) {
    return llvm::BasicBlock::Create(module.getContext(), name, function_);
  };
  auto *const entry = new_block("entry");
  resume_ = new_block("resume");
  next_ = new_block("guest");
  exit_ = new_block("exit");
  builder_.SetInsertPoint(entry);
  remaining_ = builder_.CreateAlloca(builder_.getInt64Ty());
  builder_.CreateStore(builder_.CreateLoad(builder_.getInt64Ty(), remaining_output_), remaining_);
  counter_cycle_anchor_ = builder_.CreateAlloca(builder_.getInt64Ty());
  // Only the pointers are immutable. Callbacks still see the live bus and state.
  const auto binding = [this, bindings, pointer](std::size_t offset) {
    auto *const field =
        builder_.CreateInBoundsGEP(builder_.getInt8Ty(), bindings, builder_.getInt64(offset));
    auto *const value = builder_.CreateLoad(pointer, field);
    value->setMetadata(llvm::LLVMContext::MD_invariant_load,
                       llvm::MDNode::get(builder_.getContext(), {}));
    return value;
  };
  runtime_ = binding(offsetof(NativeBindings, runtime));
  dispatch_ = binding(offsetof(NativeBindings, dispatch));
  native_reads_ = binding(offsetof(NativeBindings, reads));
  native_writes_ = binding(offsetof(NativeBindings, writes));
  read_windows_ = builder_.CreateInBoundsGEP(
      builder_.getInt8Ty(), native_reads_, builder_.getInt64(offsetof(NativeReads, windows)));
  const auto state_member = [this, state](std::size_t offset) {
    return builder_.CreateInBoundsGEP(builder_.getInt8Ty(), state, builder_.getInt64(offset));
  };
  registers_ = state_member(offsetof(State, registers) + offsetof(Registers, values));
  state_pc_ = state_member(offsetof(State, registers) + offsetof(Registers, pc));
  pc_ = builder_.CreateAlloca(word);
  cycles_high_ = state_member(offsetof(State, registers) + offsetof(Registers, cycles_high));
  cycles_low_ = location(Register::cycles);
  counter_config_ = location(Register::syscfg);
  state_cycles_ = state_member(offsetof(State, progress) + offsetof(Progress, cycles));
  elapsed_cycles_ = builder_.CreateAlloca(builder_.getInt64Ty());
  timer_deadline_ = state_member(offsetof(State, timer) + offsetof(CoreTimer, deadline));
  interrupt_mask_ = state_member(offsetof(State, events) + offsetof(CoreEvents, mask));
  latched_interrupts_ = state_member(offsetof(State, events) + offsetof(CoreEvents, latched));
  entry_cycles_ = reload_progress();
  auto *const entry_pc = builder_.CreateLoad(word, pc_);
  probable_branch(
      builder_.CreateICmpEQ(entry_pc, builder_.getInt32(first_address)), next_, resume_);
  builder_.SetInsertPoint(resume_);
  targets_ = builder_.CreateSwitch(builder_.CreateLoad(word, pc_), exit_);
  builder_.SetInsertPoint(exit_);
  return_with_progress(builder_, builder_.getInt32(static_cast<std::uint32_t>(Stop::completed)));
}

llvm::Value *Lowering::location(Register reg) {
  return builder_.CreateInBoundsGEP(
      builder_.getInt32Ty(), registers_, builder_.getInt32(static_cast<std::uint32_t>(reg)));
}

llvm::Value *Lowering::read(Register reg) {
  if (reg == Register::cycles) { flush_counter(builder_); }
  auto *const value = builder_.CreateLoad(builder_.getInt32Ty(), location(reg));
  if (accumulator_extension(reg)) {
    return builder_.CreateSExt(builder_.CreateTrunc(value, builder_.getInt8Ty()),
                               builder_.getInt32Ty());
  }
  return value;
}

void Lowering::write(Register reg, llvm::Value *value) {
  if (reg == Register::cycles || reg == Register::syscfg) { flush_counter(builder_); }
  if (accumulator_extension(reg)) { value = builder_.CreateAnd(value, byte_mask); }
  for (unsigned i = 0; i < accumulator_widths_.size(); ++i) {
    if (reg == accumulator_words[i] || reg == accumulator_extensions[i]) {
      accumulator_widths_[i] = accumulator_bits;
    }
  }
  if (pending_writes_) {
    pending_writes_->emplace_back(reg, value);
  } else {
    builder_.CreateStore(value, location(reg));
  }
}

void Lowering::latch_cycle_high(Register source) {
  if (source == Register::cycles) {
    write(Register::cycles2, builder_.CreateLoad(builder_.getInt32Ty(), cycles_high_));
  }
}

void Lowering::flush_counter(llvm::IRBuilder<> &path) {
  auto *const wide = path.getInt64Ty();
  auto *const word = path.getInt32Ty();
  auto *const now = path.CreateLoad(wide, elapsed_cycles_);
  auto *const anchor = path.CreateLoad(wide, counter_cycle_anchor_);
  auto *const config = path.CreateLoad(word, counter_config_);
  auto *const enabled = path.CreateIsNotNull(path.CreateAnd(config, cycle_counter_enable));
  auto *const elapsed = path.CreateSub(now, anchor);
  auto *const delta = path.CreateSelect(enabled, elapsed, path.getInt64(0));
  auto *const low = path.CreateZExt(path.CreateLoad(word, cycles_low_), wide);
  auto *const high = path.CreateZExt(path.CreateLoad(word, cycles_high_), wide);
  auto *const combined = path.CreateOr(path.CreateShl(high, word_bits), low);
  auto *const counter = path.CreateAdd(combined, delta);
  path.CreateStore(path.CreateTrunc(counter, word), cycles_low_);
  path.CreateStore(path.CreateTrunc(path.CreateLShr(counter, word_bits), word), cycles_high_);
  path.CreateStore(now, counter_cycle_anchor_);
}

void Lowering::publish_progress(llvm::IRBuilder<> &path) {
  auto *const pc = path.CreateLoad(path.getInt32Ty(), pc_);
  auto *const cycles = path.CreateLoad(path.getInt64Ty(), elapsed_cycles_);
  path.CreateStore(pc, state_pc_);
  path.CreateStore(cycles, state_cycles_);
  flush_counter(path);
}

llvm::Value *Lowering::reload_progress() {
  // Interrupt delivery can change the PC. A consumer callback can also
  // update nominal progress through its State or memory binding.
  auto *const pc = builder_.CreateLoad(builder_.getInt32Ty(), state_pc_);
  auto *const now = builder_.CreateLoad(builder_.getInt64Ty(), state_cycles_);
  builder_.CreateStore(pc, pc_);
  builder_.CreateStore(now, elapsed_cycles_);
  builder_.CreateStore(now, counter_cycle_anchor_);
  return now;
}

llvm::Value *Lowering::advance_cycles(llvm::Value *elapsed) {
  auto *const wide = builder_.getInt64Ty();
  auto *const elapsed_wide = builder_.CreateZExt(elapsed, wide);
  auto *const total = builder_.CreateLoad(wide, elapsed_cycles_);
  auto *const cycle = builder_.CreateAdd(total, elapsed_wide);
  builder_.CreateStore(cycle, elapsed_cycles_);
  return cycle;
}

void Lowering::retire_run(llvm::Value &next_pc,
                          llvm::Value *remaining,
                          std::size_t count,
                          llvm::Value *elapsed) {
  if (count == 0) { return; }
  advance_cycles(elapsed);
  builder_.CreateStore(&next_pc, pc_);
  builder_.CreateStore(builder_.CreateSub(remaining, builder_.getInt64(count)), remaining_);
}

llvm::Value *Lowering::unmasked_interrupts() {
  // Reload both fields after callbacks and IMASK writes. A newly enabled
  // interrupt must be visible at the retirement of the unmasking instruction.
  auto *const latched = builder_.CreateLoad(builder_.getInt32Ty(), latched_interrupts_);
  auto *const mask = builder_.CreateLoad(builder_.getInt32Ty(), interrupt_mask_);
  return builder_.CreateAnd(latched, mask);
}

llvm::Value *
Lowering::poll_events(llvm::Value &cycle, llvm::Value *next_pc, bool check_interrupts) {
  auto *const initial = builder_.GetInsertBlock();
  auto *const due = llvm::BasicBlock::Create(builder_.getContext(), "events", function_, exit_);
  auto *const resume =
      llvm::BasicBlock::Create(builder_.getContext(), "after.events", function_, exit_);
  auto *const deadline = builder_.CreateLoad(builder_.getInt64Ty(), timer_deadline_);
  auto *pending = builder_.CreateICmpUGE(&cycle, deadline);
  if (check_interrupts) {
    pending = builder_.CreateOr(pending, builder_.CreateIsNotNull(unmasked_interrupts()));
  }
  builder_.CreateCondBr(pending, due, resume);

  builder_.SetInsertPoint(due);
  runtime_call(RuntimeOperation::service_interrupts);
  auto *const dispatched_pc = builder_.CreateLoad(builder_.getInt32Ty(), pc_);
  auto *const dispatched = builder_.GetInsertBlock();
  builder_.CreateBr(resume);

  builder_.SetInsertPoint(resume);
  auto *const result = builder_.CreatePHI(builder_.getInt32Ty(), 2);
  result->addIncoming(next_pc, initial);
  result->addIncoming(dispatched_pc, dispatched);
  return result;
}

void Lowering::load(const ImmediateLoad &operation) {
  auto *const immediate = builder_.getInt32(operation.immediate);
  auto *const destination = location(operation.destination);
  llvm::Value *result = immediate;
  constexpr auto high_mask = 0xffff0000U;
  switch (operation.write) {
    case ImmediateWrite::low_half:
      result =
          builder_.CreateOr(builder_.CreateAnd(read(operation.destination), high_mask), immediate);
      break;
    case ImmediateWrite::high_half:
      result = builder_.CreateOr(
          builder_.CreateAnd(read(operation.destination), low_mask),
          builder_.getInt32(static_cast<std::uint32_t>(operation.immediate) << 16U));
      break;
    case ImmediateWrite::sign_extended:
      result = builder_.getInt32(sign_extend(operation.immediate));
      break;
    case ImmediateWrite::zero_extended: break;
  }
  builder_.CreateStore(result, destination);
}

void Lowering::logical(const LogicalImmediate &operation) {
  const auto kind = operation.operation;
  if (kind >= LogicalOperation::arithmetic_right) {
    const auto amount = static_cast<std::int32_t>(operation.immediate);
    shift(DataShift{.destination = operation.destination,
                    .source = operation.destination,
                    .amount = kind == LogicalOperation::shift_left ? amount : -amount,
                    .arithmetic_right = kind == LogicalOperation::arithmetic_right,
                    .check_overflow = false});
    return;
  }
  auto *const operand = read(operation.destination);
  const auto mask = 1U << operation.immediate;
  if (kind == LogicalOperation::test_clear || kind == LogicalOperation::test_set) {
    auto *const bits = builder_.CreateAnd(operand, mask);
    auto *const condition = kind == LogicalOperation::test_clear ? builder_.CreateIsNull(bits)
                                                                 : builder_.CreateIsNotNull(bits);
    update_status(condition_flag, flag(condition, condition_flag));
    return;
  }
  llvm::Value *result = nullptr;
  switch (kind) {
    case LogicalOperation::set_bit: result = builder_.CreateOr(operand, mask); break;
    case LogicalOperation::toggle_bit: result = builder_.CreateXor(operand, mask); break;
    case LogicalOperation::clear_bit: result = builder_.CreateAnd(operand, ~mask); break;
    default: std::unreachable();
  }
  update_status(zero_flag | negative_flag | overflow_flags | carry_flags, nz(result));
  builder_.CreateStore(result, location(operation.destination));
}

llvm::Value *Lowering::negative(llvm::Value *value) {
  return builder_.CreateICmpSLT(value, llvm::ConstantInt::get(value->getType(), 0));
}

llvm::Value *Lowering::nz(llvm::Value *value) {
  return builder_.CreateOr(flag(negative(value), negative_flag),
                           flag(builder_.CreateIsNull(value), zero_flag));
}

llvm::Value *Lowering::flag(llvm::Value *condition, std::uint32_t bits) {
  return builder_.CreateSelect(condition, builder_.getInt32(bits), builder_.getInt32(0));
}

void Lowering::update_status(std::uint32_t mask, llvm::Value *bits) {
  auto *const saved = builder_.CreateAnd(read(Register::astat), ~mask);
  write(Register::astat, builder_.CreateOr(saved, bits));
}

void Lowering::compare(const Compare &operation) {
  auto *const left = read(operation.left);
  const auto *immediate = std::get_if<std::int32_t>(&operation.right);
  auto *const right = immediate == nullptr
                          ? read(std::get<Register>(operation.right))
                          : builder_.getInt32(static_cast<std::uint32_t>(*immediate));
  const bool signed_operation = operation.operation < Comparison::unsigned_less;
  auto *const less =
      signed_operation ? builder_.CreateICmpSLT(left, right) : builder_.CreateICmpULT(left, right);
  auto *const equal = builder_.CreateICmpEQ(left, right);
  llvm::Value *condition = less;
  switch (operation.operation) {
    case Comparison::equal: condition = equal; break;
    case Comparison::signed_at_most:
    case Comparison::unsigned_at_most: condition = builder_.CreateOr(less, equal); break;
    case Comparison::signed_less:
    case Comparison::unsigned_less: break;
  }
  auto *const cc = flag(condition, condition_flag);
  if (operation.left >= Register::p0) {
    update_status(condition_flag, cc);
    return;
  }
  auto *const zero = flag(equal, zero_flag);
  auto *const negative = flag(less, negative_flag);
  auto *const carry = flag(builder_.CreateICmpUGE(left, right), carry_flags);
  update_status(condition_flag | zero_flag | negative_flag | carry_flags,
                builder_.CreateOr(builder_.CreateOr(cc, zero), builder_.CreateOr(negative, carry)));
}

void Lowering::add(const DataAdd &operation) {
  auto *const left = read(operation.destination);
  auto *const right = builder_.getInt32(static_cast<std::uint32_t>(operation.immediate));
  builder_.CreateStore(arithmetic(left, right, false, false), location(operation.destination));
}

void Lowering::add_shift(const DataAddShift &operation) {
  auto *const left = builder_.CreateSExt(read(operation.destination), builder_.getInt64Ty());
  auto *const right = builder_.CreateSExt(read(operation.source), builder_.getInt64Ty());
  auto *const full = builder_.CreateShl(builder_.CreateAdd(left, right), operation.shift);
  auto *const result = builder_.CreateTrunc(full, builder_.getInt32Ty());
  auto *const overflowed =
      builder_.CreateICmpNE(full, builder_.CreateSExt(result, builder_.getInt64Ty()));
  auto *const overflow = flag(overflowed, overflow_flags | overflow_sticky);
  update_status(zero_flag | negative_flag | overflow_flags,
                builder_.CreateOr(nz(result), overflow));
  write(operation.destination, result);
}

ArithmeticResult
Lowering::compute_arithmetic(llvm::Value *left, llvm::Value *right, bool subtract, bool saturate) {
  auto *result = subtract ? builder_.CreateSub(left, right) : builder_.CreateAdd(left, right);
  auto *const from_left = builder_.CreateXor(left, result);
  auto *const other_sign = builder_.CreateXor(right, subtract ? left : result);
  auto *const overflowed = negative(builder_.CreateAnd(from_left, other_sign));
  auto *const carry =
      subtract ? builder_.CreateICmpUGE(left, right) : builder_.CreateICmpULT(result, left);
  if (saturate) {
    const auto width = left->getType()->getIntegerBitWidth();
    const auto limit = 1U << (width - 1U);
    auto *const saturated = builder_.CreateSelect(
        negative(left), builder_.getIntN(width, limit), builder_.getIntN(width, limit - 1U));
    result = builder_.CreateSelect(overflowed, saturated, result);
  }
  return {.value = result, .carry = carry, .overflow = overflowed};
}

llvm::Value *
Lowering::arithmetic(llvm::Value *left, llvm::Value *right, bool subtract, bool saturate) {
  const auto result = compute_arithmetic(left, right, subtract, saturate);
  auto *const overflow = flag(result.overflow, overflow_flags | overflow_sticky);
  auto *const carry = flag(result.carry, carry_flags);
  update_status(zero_flag | negative_flag | carry_flags | overflow_flags,
                builder_.CreateOr(nz(result.value), builder_.CreateOr(carry, overflow)));
  return result.value;
}

void Lowering::binary(const DataBinary &operation) {
  auto *const left = read(operation.left);
  auto *const right = read(operation.right);
  const auto kind = operation.operation;
  llvm::Value *result = nullptr;
  switch (kind) {
    case BinaryOperation::add:
    case BinaryOperation::subtract:
      result = arithmetic(left, right, kind == BinaryOperation::subtract, operation.saturate);
      break;
    case BinaryOperation::and_bits: result = builder_.CreateAnd(left, right); break;
    case BinaryOperation::or_bits: result = builder_.CreateOr(left, right); break;
    case BinaryOperation::xor_bits: result = builder_.CreateXor(left, right); break;
    case BinaryOperation::multiply: result = builder_.CreateMul(left, right); break;
    case BinaryOperation::minimum:
    case BinaryOperation::maximum:
      result = builder_.CreateBinaryIntrinsic(
          kind == BinaryOperation::minimum ? llvm::Intrinsic::smin : llvm::Intrinsic::smax,
          left,
          right);
      update_status(zero_flag | negative_flag | overflow_flags, nz(result));
      break;
  }
  if (kind >= BinaryOperation::and_bits && kind <= BinaryOperation::xor_bits) {
    update_status(zero_flag | negative_flag | carry_flags | overflow_flags, nz(result));
  }
  write(operation.destination, result);
}

void Lowering::divide_step(const DivisionStep &operation) {
  auto *const dividend = read(operation.dividend);
  auto *const divisor = half(read(operation.divisor), false);
  auto *remainder = half(dividend, true);
  if (!operation.initialize) {
    auto *const aq =
        builder_.CreateIsNotNull(builder_.CreateAnd(read(Register::astat), quotient_flag));
    auto *const adjustment = builder_.CreateSelect(aq, divisor, builder_.CreateNeg(divisor));
    remainder = builder_.CreateAdd(remainder, adjustment);
  }
  auto *const aq = builder_.CreateIsNeg(builder_.CreateXor(remainder, divisor));
  auto *const next_bit = operation.initialize ? aq : builder_.CreateNot(aq);
  auto *const shifted_quotient = builder_.CreateShl(builder_.CreateAnd(dividend, low_mask), 1U);
  auto *const shifted_remainder =
      builder_.CreateShl(builder_.CreateZExt(remainder, builder_.getInt32Ty()), halfword_bits + 1U);
  auto *const shifted = builder_.CreateOr(shifted_quotient, shifted_remainder);
  update_status(quotient_flag, flag(aq, quotient_flag));
  write(operation.dividend,
        builder_.CreateOr(shifted, builder_.CreateZExt(next_bit, builder_.getInt32Ty())));
}

void Lowering::dsp_negate(const DataUnary &operation, llvm::Value *source) {
  constexpr auto sign_bit = 1U << (word_bits - 1U);
  auto *result = builder_.CreateNeg(source);
  auto *const overflow = builder_.CreateICmpEQ(source, builder_.getInt32(sign_bit));
  llvm::Value *overflow_bits = builder_.getInt32(0);
  if (operation.operation == UnaryOperation::dsp_saturating_negate) {
    result = builder_.CreateSelect(overflow, builder_.getInt32(sign_bit - 1U), result);
    overflow_bits = flag(overflow, overflow_flags | overflow_sticky);
  }
  update_status(zero_flag | negative_flag, builder_.CreateOr(nz(result), overflow_bits));
  write(operation.destination, result);
}

void Lowering::pack_halves(const PackHalves &operation) {
  auto *const high = half(read(operation.high_source), operation.select_high_from_high);
  auto *const low = half(read(operation.low_source), operation.select_high_from_low);
  auto *const word = builder_.CreateZExt(low, builder_.getInt32Ty());
  write(operation.destination, replace_half(word, true, high));
}

llvm::Value *Lowering::field_mask(llvm::Value *length) {
  auto *const one = builder_.getInt32(1);
  return builder_.CreateSub(builder_.CreateShl(one, length), one);
}

void Lowering::bit_field(const BitField &operation) {
  auto *const pattern = read(operation.pattern);
  auto *const source = read(operation.source);
  auto *const length = builder_.CreateAnd(pattern, word_bits - 1U);
  auto *const position = builder_.CreateAnd(builder_.CreateLShr(pattern, 8U), word_bits - 1U);
  auto *result_width = length;
  llvm::Value *result = nullptr;
  if (operation.deposit) {
    auto *const width = builder_.CreateBinaryIntrinsic(
        llvm::Intrinsic::umin, length, builder_.getInt32(halfword_bits));
    auto *const mask = field_mask(width);
    auto *const foreground = builder_.CreateAnd(builder_.CreateLShr(pattern, halfword_bits), mask);
    auto *const preserve_mask = operation.sign_extend
                                    ? field_mask(position)
                                    : builder_.CreateNot(builder_.CreateShl(mask, position));
    auto *const preserved = builder_.CreateAnd(source, preserve_mask);
    result = builder_.CreateOr(preserved, builder_.CreateShl(foreground, position));
    if (operation.sign_extend) {
      result_width = builder_.CreateBinaryIntrinsic(
          llvm::Intrinsic::umin, builder_.CreateAdd(width, position), builder_.getInt32(word_bits));
    }
  } else {
    result = builder_.CreateAnd(builder_.CreateLShr(source, position), field_mask(length));
  }
  if (operation.sign_extend) {
    // Both an empty field and a full word need no shift. The empty field is zero.
    auto *const shift = builder_.CreateAnd(
        builder_.CreateSub(builder_.getInt32(word_bits), result_width), word_bits - 1U);
    result = builder_.CreateAShr(builder_.CreateShl(result, shift), shift);
  }
  update_status(zero_flag | negative_flag | carry_flags | overflow_flags, nz(result));
  write(operation.destination, result);
}

void Lowering::unary(const DataUnary &operation) {
  auto *const source = read(operation.source);
  const auto kind = operation.operation;
  if (kind == UnaryOperation::vector_negate) {
    vector_negate(operation, source);
    return;
  }
  if (kind == UnaryOperation::vector_absolute) {
    vector_absolute(operation, source);
    return;
  }
  if (kind == UnaryOperation::dsp_negate || kind == UnaryOperation::dsp_saturating_negate) {
    dsp_negate(operation, source);
    return;
  }
  if (kind == UnaryOperation::ones || kind == UnaryOperation::move_low_half) {
    auto *const value = kind == UnaryOperation::ones
                            ? builder_.CreateUnaryIntrinsic(llvm::Intrinsic::ctpop, source)
                            : source;
    write_half(operation.destination, builder_.CreateTrunc(value, builder_.getInt16Ty()), false);
    return;
  }
  if (kind == UnaryOperation::absolute) {
    const auto result = saturating_absolute(source);
    auto *const overflow = flag(result.overflow, overflow_flags | overflow_sticky);
    update_status(zero_flag | negative_flag | overflow_flags,
                  builder_.CreateOr(nz(result.value), overflow));
    write(operation.destination, result.value);
    return;
  }
  llvm::Value *result = nullptr;
  if (kind == UnaryOperation::negate) {
    result = arithmetic(builder_.getInt32(0), source, true, false);
  } else {
    if (kind == UnaryOperation::invert) {
      result = builder_.CreateNot(source);
    } else {
      const bool byte =
          kind == UnaryOperation::signed_byte || kind == UnaryOperation::unsigned_byte;
      const bool sign = kind == UnaryOperation::signed_byte || kind == UnaryOperation::signed_half;
      auto *const narrowed =
          builder_.CreateTrunc(source, byte ? builder_.getInt8Ty() : builder_.getInt16Ty());
      result = sign ? builder_.CreateSExt(narrowed, builder_.getInt32Ty())
                    : builder_.CreateZExt(narrowed, builder_.getInt32Ty());
    }
    update_status(zero_flag | negative_flag | carry_flags | overflow_flags, nz(result));
  }
  write(operation.destination, result);
}

SaturationResult Lowering::saturating_absolute(llvm::Value *source) {
  const auto width = source->getType()->getIntegerBitWidth();
  const auto sign_bit = std::uint64_t{1} << (width - 1U);
  auto *const overflow = builder_.CreateICmpEQ(source, builder_.getIntN(width, sign_bit));
  auto *const magnitude =
      builder_.CreateSelect(negative(source), builder_.CreateNeg(source), source);
  return {.value =
              builder_.CreateSelect(overflow, builder_.getIntN(width, sign_bit - 1U), magnitude),
          .overflow = overflow};
}

void Lowering::vector_absolute(const DataUnary &operation, llvm::Value *source) {
  const auto high = saturating_absolute(half(source, true));
  const auto low = saturating_absolute(half(source, false));
  auto *const overflow =
      flag(builder_.CreateOr(high.overflow, low.overflow), overflow_flags | overflow_sticky);
  auto *const zero =
      flag(builder_.CreateOr(builder_.CreateIsNull(high.value), builder_.CreateIsNull(low.value)),
           zero_flag);
  update_status(zero_flag | negative_flag | overflow_flags, builder_.CreateOr(zero, overflow));
  auto *const lower = builder_.CreateZExt(low.value, builder_.getInt32Ty());
  write(operation.destination, replace_half(lower, true, high.value));
}

void Lowering::vector_negate(const DataUnary &operation, llvm::Value *source) {
  auto *const zero = builder_.getInt16(0);
  const auto high = compute_arithmetic(zero, half(source, true), true, true);
  const auto low = compute_arithmetic(zero, half(source, false), true, true);
  // Vector negate combines both carries in AC0 and preserves AC1 (see pp. 19-46/19-47).
  auto *const carry = flag(builder_.CreateOr(high.carry, low.carry), carry_flags);
  auto *const overflow =
      flag(builder_.CreateOr(high.overflow, low.overflow), overflow_flags | overflow_sticky);
  auto *const signs = builder_.CreateOr(nz(high.value), nz(low.value));
  update_status(zero_flag | negative_flag | carry_flags | overflow_flags,
                builder_.CreateOr(signs, builder_.CreateOr(carry, overflow)));
  auto *const lower = builder_.CreateZExt(low.value, builder_.getInt32Ty());
  write(operation.destination, replace_half(lower, true, high.value));
}

void Lowering::count_sign_bits(const SignBits &operation) {
  const bool accumulator = operation.input == SignBitsInput::accumulator;
  auto *source = accumulator ? read_accumulator(operation.source == Register::a1w ? 1U : 0U)
                             : read(operation.source);
  if (operation.input == SignBitsInput::low_half || operation.input == SignBitsInput::high_half) {
    source = half(source, operation.input == SignBitsInput::high_half);
  }
  const auto width = source->getType()->getIntegerBitWidth();
  auto *const sign = builder_.CreateAShr(source, width - 1U);
  auto *const differing = builder_.CreateXor(source, sign);
  auto *const leading =
      builder_.CreateBinaryIntrinsic(llvm::Intrinsic::ctlz, differing, builder_.getFalse());
  auto *const count = builder_.CreateTruncOrBitCast(leading, builder_.getInt16Ty());
  // Accumulator counts are relative to a 32-bit signed result and can be negative.
  constexpr auto accumulator_extension_bits = accumulator_bits - word_bits;
  const auto excluded = accumulator ? 1U + accumulator_extension_bits : 1U;
  write_half(operation.destination,
             builder_.CreateSub(count, builder_.getIntN(halfword_bits, excluded)),
             false);
}

void Lowering::pointer_compute(const PointerCompute &operation) {
  auto *const source = read(operation.source);
  llvm::Value *result = nullptr;
  switch (operation.operation) {
    case PointerOperation::subtract:
      result = builder_.CreateSub(read(operation.destination), source);
      break;
    case PointerOperation::left_two: result = builder_.CreateShl(source, 2U); break;
    case PointerOperation::right_two: result = builder_.CreateLShr(source, 2U); break;
    case PointerOperation::right_one: result = builder_.CreateLShr(source, 1U); break;
    case PointerOperation::reverse_carry_add:
      result = add_reverse_carry(read(operation.destination), source);
      break;
    case PointerOperation::sum_left_one:
    case PointerOperation::sum_left_two:
      result = builder_.CreateShl(builder_.CreateAdd(read(operation.destination), source),
                                  operation.operation == PointerOperation::sum_left_one ? 1U : 2U);
      break;
  }
  builder_.CreateStore(result, location(operation.destination));
}

llvm::Value *Lowering::add_reverse_carry(llvm::Value *left, llvm::Value *right) {
  const auto reverse = [this](llvm::Value *value) {
    return builder_.CreateUnaryIntrinsic(llvm::Intrinsic::bitreverse, value);
  };
  return reverse(builder_.CreateAdd(reverse(left), reverse(right)));
}

void Lowering::modify_dag(const DagModify &operation) {
  auto *const index = read(operation.index);
  const auto *source = std::get_if<Register>(&operation.operand);
  auto *delta = source == nullptr ? builder_.getInt32(std::get<std::uint32_t>(operation.operand))
                                  : read(*source);
  if (operation.arithmetic == DagArithmetic::reverse_carry_add) {
    write(operation.index, add_reverse_carry(index, delta));
    return;
  }
  if (operation.arithmetic == DagArithmetic::subtract) { delta = builder_.CreateNeg(delta); }
  write(operation.index, modified_index(operation.index, index, delta));
}

llvm::Value *Lowering::half(llvm::Value *value, bool high) {
  return builder_.CreateTrunc(high ? builder_.CreateLShr(value, 16U) : value,
                              builder_.getInt16Ty());
}

void Lowering::write_half(Register destination, llvm::Value *value, bool high) {
  write(destination, replace_half(read(destination), high, value));
}

llvm::Value *Lowering::replace_half(llvm::Value *word, bool high, llvm::Value *value) {
  auto *const extended = builder_.CreateZExt(value, builder_.getInt32Ty());
  const auto shift = high ? halfword_bits : 0U;
  auto *const preserved = builder_.CreateAnd(word, ~(low_mask << shift));
  return builder_.CreateOr(preserved, builder_.CreateShl(extended, shift));
}

void Lowering::halfword(const HalfwordArithmetic &operation) {
  auto *const result = arithmetic(half(read(operation.left), operation.left_high),
                                  half(read(operation.right), operation.right_high),
                                  operation.subtract,
                                  operation.saturate);
  write_half(operation.destination, result, operation.destination_high);
}

void Lowering::half_shift(const HalfwordShift &operation) {
  auto *const source = half(read(operation.source), operation.source_high);
  const bool right = operation.amount < 0;
  const auto magnitude = static_cast<unsigned>(right ? -operation.amount : operation.amount);
  const auto amount = std::min(magnitude, halfword_bits);
  auto *const extended = operation.arithmetic ? builder_.CreateSExt(source, builder_.getInt32Ty())
                                              : builder_.CreateZExt(source, builder_.getInt32Ty());
  llvm::Value *shifted = nullptr;
  if (right) {
    shifted = operation.arithmetic ? builder_.CreateAShr(extended, amount)
                                   : builder_.CreateLShr(extended, amount);
  } else {
    shifted = builder_.CreateShl(extended, amount);
  }
  auto *result = builder_.CreateTrunc(shifted, builder_.getInt16Ty());
  llvm::Value *overflow = builder_.getInt32(0);
  if (!right && operation.arithmetic) {
    auto *const over =
        builder_.CreateICmpNE(shifted, builder_.CreateSExt(result, builder_.getInt32Ty()));
    overflow = flag(over, overflow_flags | overflow_sticky);
    if (operation.saturate) {
      constexpr auto signed_min = 0x8000;
      constexpr auto signed_max = 0x7fff;
      auto *const limit = builder_.CreateSelect(
          negative(source), builder_.getInt16(signed_min), builder_.getInt16(signed_max));
      result = builder_.CreateSelect(over, limit, result);
    }
  }
  update_status(zero_flag | negative_flag | overflow_flags,
                builder_.CreateOr(nz(result), overflow));
  write_half(operation.destination, result, operation.destination_high);
}

void Lowering::packed_shift(const PackedLogicalShift &operation) {
  auto *const source = read(operation.source);
  const auto shifted_half = [&](bool high) {
    auto *const lane = half(source, high);
    return operation.amount < 0
               ? builder_.CreateLShr(lane, static_cast<unsigned>(-operation.amount))
               : builder_.CreateShl(lane, static_cast<unsigned>(operation.amount));
  };
  auto *const low = shifted_half(false);
  auto *const high = shifted_half(true);
  write(operation.destination,
        replace_half(builder_.CreateZExt(low, builder_.getInt32Ty()), true, high));
  update_status(zero_flag | negative_flag | overflow_flags, builder_.CreateOr(nz(low), nz(high)));
}

void Lowering::packed(const PackedArithmetic &operation) {
  auto *const left = read(operation.left);
  auto *const right = read(operation.right);
  const auto high = compute_arithmetic(
      half(left, true), half(right, true), operation.subtract_high, operation.saturate);
  const auto low = compute_arithmetic(
      half(left, false), half(right, false), operation.subtract_low, operation.saturate);
  auto *const carry =
      builder_.CreateOr(flag(high.carry, high_carry_flag), flag(low.carry, carry_flags));
  auto *const overflow =
      flag(builder_.CreateOr(high.overflow, low.overflow), overflow_flags | overflow_sticky);
  auto *const signs = builder_.CreateOr(nz(high.value), nz(low.value));
  update_status(zero_flag | negative_flag | carry_flags | high_carry_flag | overflow_flags,
                builder_.CreateOr(signs, builder_.CreateOr(carry, overflow)));
  auto *const upper =
      builder_.CreateZExt(operation.cross ? low.value : high.value, builder_.getInt32Ty());
  auto *const lower =
      builder_.CreateZExt(operation.cross ? high.value : low.value, builder_.getInt32Ty());
  write(operation.destination, builder_.CreateOr(builder_.CreateShl(upper, 16U), lower));
}

SaturationResult Lowering::scaled_arithmetic(
    llvm::Value *left, llvm::Value *right, bool subtract, PackedScale scale, bool saturating) {
  auto *result = subtract ? builder_.CreateSub(left, right) : builder_.CreateAdd(left, right);
  if (scale == PackedScale::right) { result = builder_.CreateAShr(result, 1U); }
  if (scale == PackedScale::left) { result = builder_.CreateShl(result, 1U); }
  const auto clamped = saturate(result, 16, true);
  return {.value = builder_.CreateTrunc(saturating ? clamped.value : result, builder_.getInt16Ty()),
          .overflow = clamped.overflow};
}

void Lowering::quad(const QuadArithmetic &operation) {
  auto *const left = read(operation.left);
  auto *const right = read(operation.right);
  auto *const wide = builder_.getInt64Ty();
  auto *const left_high = builder_.CreateSExt(half(left, true), wide);
  auto *const right_high = builder_.CreateSExt(half(right, true), wide);
  auto *const left_low = builder_.CreateSExt(half(left, false), wide);
  auto *const right_low = builder_.CreateSExt(half(right, false), wide);
  const auto scale = operation.scale;
  const auto saturating = operation.saturate;
  const auto sum_high = scaled_arithmetic(left_high, right_high, false, scale, saturating);
  const auto sum_low = scaled_arithmetic(left_low, right_low, operation.mixed, scale, saturating);
  const auto diff_high = scaled_arithmetic(left_high, right_high, true, scale, saturating);
  const auto diff_low = scaled_arithmetic(left_low, right_low, !operation.mixed, scale, saturating);

  auto *const signs = builder_.CreateOr(builder_.CreateOr(nz(sum_high.value), nz(sum_low.value)),
                                        builder_.CreateOr(nz(diff_high.value), nz(diff_low.value)));
  auto *const overflow =
      builder_.CreateOr(builder_.CreateOr(sum_high.overflow, sum_low.overflow),
                        builder_.CreateOr(diff_high.overflow, diff_low.overflow));
  update_status(zero_flag | negative_flag | overflow_flags,
                builder_.CreateOr(signs, flag(overflow, overflow_flags | overflow_sticky)));

  auto *const sum = builder_.CreateZExt(sum_low.value, builder_.getInt32Ty());
  write(operation.sum_destination, replace_half(sum, true, sum_high.value));
  auto *const upper = operation.cross ? diff_low.value : diff_high.value;
  auto *const lower = operation.cross ? diff_high.value : diff_low.value;
  auto *const difference = builder_.CreateZExt(lower, builder_.getInt32Ty());
  write(operation.difference_destination, replace_half(difference, true, upper));
}

void Lowering::clear_accumulators(const AccumulatorClear &operation) {
  for (unsigned index = 0; index < accumulator_words.size(); ++index) {
    if ((operation.mask & (1U << index)) == 0) { continue; }
    write_accumulator(index, builder_.getInt64(0), 1);
  }
}

void Lowering::load_accumulator(const AccumulatorLoad &operation) {
  auto *const value = read(operation.source);
  const auto word = accumulator_words[operation.index];
  const auto extension = accumulator_extensions[operation.index];
  switch (operation.part) {
    case AccumulatorPart::low_half:
    case AccumulatorPart::high_half: {
      const bool high = operation.part == AccumulatorPart::high_half;
      write_half(word, half(value, high), high);
      break;
    }
    case AccumulatorPart::extension: write(extension, value); break;
    case AccumulatorPart::sign_extended_word:
      write(word, value);
      write(extension, builder_.CreateAShr(value, word_bits - 1U));
      accumulator_widths_[operation.index] = word_bits;
      break;
  }
}

llvm::Value *Lowering::read_accumulator(unsigned index) {
  auto *const type = builder_.getIntNTy(accumulator_bits);
  auto *const word = builder_.CreateZExt(read(accumulator_words[index]), type);
  auto *const upper = builder_.CreateAnd(read(accumulator_extensions[index]), byte_mask);
  auto *const high = builder_.CreateZExt(upper, type);
  return builder_.CreateOr(builder_.CreateShl(high, word_bits), word);
}

void Lowering::write_accumulator(unsigned index, llvm::Value *value, unsigned bits) {
  write(accumulator_words[index], builder_.CreateTrunc(value, builder_.getInt32Ty()));
  write(accumulator_extensions[index],
        builder_.CreateTrunc(builder_.CreateLShr(value, word_bits), builder_.getInt32Ty()));
  accumulator_widths_[index] = std::min(bits, accumulator_bits);
}

SaturationResult Lowering::saturate(llvm::Value *value,
                                    unsigned result_bits,
                                    bool signed_result,
                                    unsigned source_width) {
  if (signed_result && source_width != 0 && source_width <= result_bits) {
    return {.value = value, .overflow = builder_.getFalse()};
  }
  const auto bound = std::uint64_t{1} << (result_bits - static_cast<unsigned>(signed_result));
  auto *const maximum = builder_.getInt64(bound - 1U);
  auto *const minimum = builder_.getInt64(signed_result ? 0U - bound : 0U);
  auto *const above = builder_.CreateICmpSGT(value, maximum);
  auto *const below = builder_.CreateICmpSLT(value, minimum);
  return {.value =
              builder_.CreateSelect(below, minimum, builder_.CreateSelect(above, maximum, value)),
          .overflow = builder_.CreateOr(below, above)};
}

void Lowering::shift_accumulator(const AccumulatorShift &operation) {
  auto *const initial = read_accumulator(operation.index);
  const auto magnitude =
      static_cast<unsigned>(operation.amount < 0 ? -operation.amount : operation.amount);
  auto *const count = builder_.getIntN(accumulator_bits, magnitude);
  const auto right_shift =
      operation.signed_right ? llvm::Instruction::AShr : llvm::Instruction::LShr;
  const auto opcode = operation.amount < 0 ? right_shift : llvm::Instruction::Shl;
  auto *const result = builder_.CreateBinOp(opcode, initial, count);
  auto bits = accumulator_widths_[operation.index];
  if (operation.amount > 0) {
    bits += magnitude;
  } else if (operation.amount < 0) {
    // A logical shift of a negative value shifts in zero at bit 39.
    const auto unshifted = operation.signed_right ? bits : accumulator_bits + 1U;
    bits = unshifted > magnitude ? unshifted - magnitude : 1U;
  }
  write_accumulator(operation.index, builder_.CreateZExt(result, builder_.getInt64Ty()), bits);
  const auto overflow = accumulator_0_overflow << (2U * operation.index);
  update_status(zero_flag | negative_flag | overflow, nz(result));
}

void Lowering::add_accumulators(const AccumulatorAdd &operation) {
  auto *const left = read_accumulator(0);
  auto *const right = read_accumulator(1);
  auto *const wide = builder_.getInt64Ty();
  auto *const sum =
      builder_.CreateAdd(builder_.CreateSExt(left, wide), builder_.CreateSExt(right, wide));
  auto *const carry = builder_.CreateICmpULT(builder_.CreateTrunc(sum, left->getType()), left);
  const auto sum_width = std::max(accumulator_widths_[0], accumulator_widths_[1]) + 1U;
  const auto accumulator = saturate(sum, accumulator_bits, true, sum_width);
  write_accumulator(0, accumulator.value, sum_width);
  auto *const acc_flags =
      flag(accumulator.overflow, accumulator_0_overflow | (accumulator_0_overflow << 1U));
  auto *const flags = builder_.CreateOr(flag(carry, carry_flags), acc_flags);
  constexpr auto base_mask = zero_flag | negative_flag | carry_flags | accumulator_0_overflow;
  if (operation.destination) {
    const auto output = saturate(accumulator.value, word_bits, true, sum_width);
    auto *const result = builder_.CreateTrunc(output.value, builder_.getInt32Ty());
    write(*operation.destination, result);
    auto *const out_flags = flag(output.overflow, overflow_flags | overflow_sticky);
    update_status(base_mask | overflow_flags,
                  builder_.CreateOr(flags, builder_.CreateOr(nz(result), out_flags)));
  } else {
    update_status(base_mask, builder_.CreateOr(flags, nz(accumulator.value)));
  }
}

llvm::Value *Lowering::multiply_halves(const std::array<llvm::Value *, 2> &halves,
                                       MultiplyMode mode,
                                       bool mixed) {
  const bool signed_operands = signed_multiply(mode, mixed);
  auto *const word = builder_.getInt32Ty();
  auto *const left = builder_.CreateIntCast(halves[0], word, signed_operands);
  auto *const right = builder_.CreateIntCast(halves[1], word, signed_operands && !mixed);
  auto *const product = builder_.CreateMul(left, right);
  auto *const wide = builder_.CreateIntCast(product, builder_.getInt64Ty(), signed_operands);
  const bool shift = signed_operands && !mixed && !integer_multiply(mode);
  // Mixed signed/unsigned halfwords fit a signed word product. A signed
  // fractional product can reach 0x80000000 after widening and doubling.
  return shift ? builder_.CreateShl(wide, 1U) : wide;
}

llvm::Value *Lowering::mac_accumulate(const MacLane &lane,
                                      const std::array<llvm::Value *, 2> &sources,
                                      unsigned index,
                                      MacStatus &status) {
  const bool signed_result = signed_multiply(lane.mode, lane.mixed);
  auto *const bits = read_accumulator(index);
  auto *const wide = builder_.getInt64Ty();
  auto *const accumulator =
      signed_result ? builder_.CreateSExt(bits, wide) : builder_.CreateZExt(bits, wide);
  if (lane.operation == MacOperation::read) { return accumulator; }
  const std::array halves{half(sources[0], lane.left_high), half(sources[1], lane.right_high)};
  auto *const product = multiply_halves(halves, lane.mode, lane.mixed);
  auto *sum = product;
  auto sum_width = signed_product_width(lane.mode, lane.mixed);
  if (lane.operation != MacOperation::assign) {
    sum = lane.operation == MacOperation::add ? builder_.CreateAdd(accumulator, product)
                                              : builder_.CreateSub(accumulator, product);
    sum_width = signed_result ? std::max(accumulator_widths_[index], sum_width) + 1U
                              : accumulator_bits + 1U;
  }
  // A halfword product needs at most 33 bits, including fractional scaling.
  const auto bounded = lane.operation == MacOperation::assign
                           ? SaturationResult{.value = sum, .overflow = builder_.getFalse()}
                           : saturate(sum, accumulator_bits, signed_result, sum_width);
  write_accumulator(index, bounded.value, sum_width);

  const auto overflow = accumulator_0_overflow << (2U * index);
  status.mask |= overflow;
  status.bits = builder_.CreateOr(status.bits, flag(bounded.overflow, overflow | (overflow << 1U)));
  if (lane.writeback) {
    status.bits =
        builder_.CreateOr(status.bits, flag(bounded.overflow, overflow_flags | overflow_sticky));
  }
  return bounded.value;
}

llvm::Value *Lowering::product_writeback(
    llvm::Value *value, bool fullword, MultiplyMode mode, bool mixed, MacStatus &status) {
  const bool narrow_fraction = !fullword && !integer_multiply(mode);
  if (narrow_fraction && mode != MultiplyMode::truncated_fractional &&
      mode != MultiplyMode::truncated_unsigned_fractional) {
    auto *const bias =
        builder_.CreateIsNotNull(builder_.CreateAnd(read(Register::astat), biased_rounding));
    auto *const odd = builder_.CreateAnd(builder_.CreateLShr(value, halfword_bits), 1U);
    auto *const round_up = builder_.CreateOr(odd, builder_.CreateZExt(bias, builder_.getInt64Ty()));
    constexpr auto halfway = 1U << (halfword_bits - 1U);
    auto *const adjustment = builder_.CreateAdd(round_up, builder_.getInt64(halfway - 1U));
    value = builder_.CreateAdd(value, adjustment);
  }
  if (narrow_fraction) { value = builder_.CreateAShr(value, halfword_bits); }
  const bool signed_result = signed_multiply(mode, mixed);
  const auto bounded = saturate(value, fullword ? word_bits : halfword_bits, signed_result);
  status.mask |= overflow_flags;
  status.bits =
      builder_.CreateOr(status.bits, flag(bounded.overflow, overflow_flags | overflow_sticky));
  return builder_.CreateTrunc(bounded.value,
                              fullword ? builder_.getInt32Ty() : builder_.getInt16Ty());
}

void Lowering::multiply_accumulate(const DspMac &operation) {
  const std::array sources{read(operation.left), read(operation.right)};
  MacStatus status{.mask = 0, .bits = builder_.getInt32(0)};
  auto *result_word = operation.fullword ? nullptr : read(operation.destination);
  bool wrote_half = false;
  for (unsigned index = 0; index < operation.lanes.size(); ++index) {
    const auto &lane = operation.lanes[index];
    if (lane.operation == MacOperation::read && !lane.writeback) { continue; }
    auto *const accumulator = mac_accumulate(lane, sources, index, status);
    if (!lane.writeback) { continue; }
    auto *const value =
        product_writeback(accumulator, operation.fullword, lane.mode, lane.mixed, status);
    if (lane.operation == MacOperation::read) {
      status.mask |= zero_flag | negative_flag;
      status.bits = builder_.CreateOr(status.bits, nz(value));
    }
    if (operation.fullword) {
      write(operation.result_register(index), value);
    } else {
      result_word = replace_half(result_word, index != 0, value);
      wrote_half = true;
    }
  }
  if (wrote_half) { write(operation.destination, result_word); }
  update_status(status.mask, status.bits);
}

void Lowering::multiply(const DspMultiply &operation) {
  auto *const left_word = read(operation.left);
  auto *const right_word = read(operation.right);
  auto *result_word = operation.fullword ? nullptr : read(operation.destination);
  MacStatus status{.mask = 0, .bits = builder_.getInt32(0)};
  for (unsigned index = 0; index < operation.lanes.size(); ++index) {
    const auto &lane = operation.lanes[index];
    if (!lane.enabled) { continue; }
    const std::array halves{half(left_word, lane.left_high), half(right_word, lane.right_high)};
    const bool mixed = operation.mixed_high && index != 0;
    auto *const product = multiply_halves(halves, operation.mode, mixed);
    auto *const value =
        product_writeback(product, operation.fullword, operation.mode, mixed, status);
    if (operation.fullword) {
      write(operation.result_register(index), value);
    } else {
      result_word = replace_half(result_word, index != 0, value);
    }
  }
  if (!operation.fullword) { write(operation.destination, result_word); }
  update_status(status.mask, status.bits);
}

void Lowering::rotate(const Rotate &operation) {
  auto *const source = read(operation.source);
  constexpr auto rotation_bits = word_bits + 1U;
  auto *const amount = signed_shift_count(operation.amount);
  auto *const width = builder_.getInt64(rotation_bits);
  auto *const count = builder_.CreateSelect(
      builder_.CreateIsNeg(amount), builder_.CreateAdd(amount, width), amount);
  auto *const cc =
      builder_.CreateIsNotNull(builder_.CreateAnd(read(Register::astat), condition_flag));
  auto *const wide = builder_.CreateOr(
      builder_.CreateZExt(source, builder_.getInt64Ty()),
      builder_.CreateShl(builder_.CreateZExt(cc, builder_.getInt64Ty()), word_bits));
  auto *const wrapped = builder_.CreateOr(
      builder_.CreateShl(wide, count), builder_.CreateLShr(wide, builder_.CreateSub(width, count)));
  auto *const next_cc =
      builder_.CreateIsNotNull(builder_.CreateAnd(wrapped, std::uint64_t{1} << word_bits));
  update_status(condition_flag, flag(next_cc, condition_flag));
  write(operation.destination, builder_.CreateTrunc(wrapped, builder_.getInt32Ty()));
}

void Lowering::status_bit(const StatusBit &operation) {
  auto *const astat = builder_.CreateAnd(read(Register::astat), astat_mask);
  const auto status_mask = 1U << operation.index;
  const auto mask = (operation.write_status ? status_mask : condition_flag) & astat_mask;
  auto *const status = builder_.CreateIsNotNull(builder_.CreateAnd(astat, status_mask));
  auto *const cc = builder_.CreateIsNotNull(builder_.CreateAnd(astat, condition_flag));
  llvm::Value *result = nullptr;
  switch (operation.operation) {
    case FlagOperation::copy: result = operation.write_status ? cc : status; break;
    case FlagOperation::or_bit: result = builder_.CreateOr(cc, status); break;
    case FlagOperation::and_bit: result = builder_.CreateAnd(cc, status); break;
    case FlagOperation::xor_bit: result = builder_.CreateXor(cc, status); break;
  }
  update_status(mask, flag(result, mask));
}

void Lowering::condition_transfer(const ConditionTransfer &operation) {
  switch (operation.mode) {
    case ConditionMode::to_data: {
      auto *const bit = builder_.CreateAnd(read(Register::astat), condition_flag);
      write(operation.data, flag(builder_.CreateIsNotNull(bit), 1));
      break;
    }
    case ConditionMode::from_data: {
      auto *const condition = builder_.CreateIsNotNull(read(operation.data));
      update_status(condition_flag, flag(condition, condition_flag));
      break;
    }
    case ConditionMode::invert:
      write(Register::astat, builder_.CreateXor(read(Register::astat), condition_flag));
      break;
  }
}

void Lowering::shift(const DataShift &operation) {
  auto *const source = read(operation.source);
  llvm::Value *result = nullptr;
  llvm::Value *overflow = builder_.getInt32(0);
  if (operation.amount >= 0) {
    const auto amount = static_cast<unsigned>(operation.amount);
    // Calculate the discarded bits in a wider value, including a full-width shift.
    auto *const wide =
        builder_.CreateShl(builder_.CreateZExt(source, builder_.getInt64Ty()), amount);
    result = builder_.CreateTrunc(wide, builder_.getInt32Ty());
    if (operation.check_overflow) {
      auto *const discarded = builder_.CreateLShr(wide, 32U);
      auto *const ones =
          builder_.CreateICmpEQ(discarded, builder_.getInt64((std::uint64_t{1} << amount) - 1U));
      auto *const sign_extension = builder_.CreateAnd(ones, negative(result));
      overflow = flag(builder_.CreateAnd(builder_.CreateIsNotNull(discarded),
                                         builder_.CreateNot(sign_extension)),
                      overflow_flags | overflow_sticky);
    }
  } else {
    const auto amount = static_cast<unsigned>(-operation.amount);
    result = operation.arithmetic_right ? builder_.CreateAShr(source, amount)
                                        : builder_.CreateLShr(source, amount);
  }
  update_status(zero_flag | negative_flag | overflow_flags,
                builder_.CreateOr(nz(result), overflow));
  write(operation.destination, result);
}

void Lowering::shift(const RegisterShift &operation) {
  auto *const count = read(operation.magnitude);
  auto *const width = builder_.getInt32(word_bits);
  auto *const amount = builder_.CreateSelect(builder_.CreateICmpULT(count, width), count, width);
  auto *const wide_amount = builder_.CreateZExt(amount, builder_.getInt64Ty());
  auto *const operand = read(operation.destination);
  const bool arithmetic = operation.mode == RegisterShiftMode::arithmetic_right;
  auto *const wide = arithmetic ? builder_.CreateSExt(operand, builder_.getInt64Ty())
                                : builder_.CreateZExt(operand, builder_.getInt64Ty());
  llvm::Value *shifted = nullptr;
  switch (operation.mode) {
    case RegisterShiftMode::arithmetic_right:
      shifted = builder_.CreateAShr(wide, wide_amount);
      break;
    case RegisterShiftMode::logical_right: shifted = builder_.CreateLShr(wide, wide_amount); break;
    case RegisterShiftMode::logical_left: shifted = builder_.CreateShl(wide, wide_amount); break;
  }
  auto *const result = builder_.CreateTrunc(shifted, builder_.getInt32Ty());
  update_status(zero_flag | negative_flag | overflow_flags, nz(result));
  write(operation.destination, result);
}

llvm::Value *Lowering::signed_shift_count(const std::variant<std::int32_t, Register> &source) {
  if (const auto *immediate = std::get_if<std::int32_t>(&source)) {
    return builder_.getInt64(static_cast<std::uint64_t>(*immediate));
  }
  constexpr auto shift_count_bits = 6U;
  return builder_.CreateSExt(
      builder_.CreateTrunc(read(std::get<Register>(source)), builder_.getIntNTy(shift_count_bits)),
      builder_.getInt64Ty());
}

void Lowering::shift(const DspWordShift &operation) {
  auto *const source = read(operation.source);
  auto *const count = signed_shift_count(operation.count);
  auto *const right = builder_.CreateIsNeg(count);
  auto *const zero = builder_.getInt64(0);
  auto *const left_count = builder_.CreateSelect(right, zero, count);
  auto *const right_count = builder_.CreateSelect(right, builder_.CreateNeg(count), zero);
  auto *const signed_source = builder_.CreateSExt(source, builder_.getInt64Ty());
  auto *const shifted_left = builder_.CreateShl(signed_source, left_count);
  const auto bounded = saturate(shifted_left, word_bits, true);
  auto *const left =
      operation.mode == DspWordShiftMode::saturating_arithmetic ? bounded.value : shifted_left;
  auto *const shifted_right =
      operation.mode == DspWordShiftMode::logical
          ? builder_.CreateLShr(builder_.CreateZExt(source, builder_.getInt64Ty()), right_count)
          : builder_.CreateAShr(signed_source, right_count);
  auto *const result = builder_.CreateTrunc(builder_.CreateSelect(right, shifted_right, left),
                                            builder_.getInt32Ty());
  auto *const overflow = flag(bounded.overflow, overflow_flags | overflow_sticky);
  update_status(zero_flag | negative_flag | overflow_flags,
                builder_.CreateOr(nz(result), overflow));
  write(operation.destination, result);
}

void Lowering::probable_branch(llvm::Value *condition,
                               llvm::BasicBlock *likely,
                               llvm::BasicBlock *unlikely) {
  constexpr unsigned likely_weight = 100;
  auto *const weights =
      llvm::MDBuilder(builder_.getContext()).createBranchWeights(likely_weight, 1);
  builder_.CreateCondBr(condition, likely, unlikely, weights);
}

llvm::BasicBlock *Lowering::fault_block(llvm::Value *condition) {
  auto *const failure = llvm::BasicBlock::Create(builder_.getContext(), "fault", function_);
  auto *const continuation = llvm::BasicBlock::Create(builder_.getContext(), "continue", function_);
  probable_branch(builder_.CreateNot(condition), continuation, failure);
  builder_.SetInsertPoint(continuation);
  return failure;
}

void Lowering::return_with_progress(llvm::IRBuilder<> &path, llvm::Value *stop) {
  publish_progress(path);
  path.CreateStore(path.CreateLoad(path.getInt64Ty(), remaining_), remaining_output_);
  path.CreateRet(stop);
}

void Lowering::fail_if(llvm::Value *condition, Stop stop) {
  llvm::IRBuilder<> failure(fault_block(condition));
  return_with_progress(failure, failure.getInt32(static_cast<std::uint32_t>(stop)));
}

llvm::Value *
Lowering::runtime_call(RuntimeOperation operation, llvm::Value *address, llvm::Value *value) {
  publish_progress(builder_);
  auto *const result =
      builder_.CreateCall(dispatch_type_,
                          dispatch_,
                          {runtime_,
                           builder_.getInt32(static_cast<std::uint32_t>(operation)),
                           address == nullptr ? builder_.getInt32(0) : address,
                           value == nullptr ? builder_.getInt32(0) : value});
  reload_progress();
  auto *const status = builder_.CreateTrunc(result, builder_.getInt32Ty());
  llvm::IRBuilder<> failure(fault_block(builder_.CreateIsNotNull(status)));
  return_with_progress(failure, status);
  return builder_.CreateTrunc(builder_.CreateLShr(result, 32U), builder_.getInt32Ty());
}

MemoryWidth store_width(StorePart part) noexcept {
  switch (part) {
    case StorePart::word: return MemoryWidth::word;
    case StorePart::low_byte: return MemoryWidth::byte;
    case StorePart::low_half:
    case StorePart::high_half: return MemoryWidth::halfword;
  }
  std::unreachable();
}

void Lowering::require_aligned(llvm::Value *address,
                               MemoryWidth width,
                               Stop fault,
                               llvm::BasicBlock *retry) {
  const auto mask = static_cast<std::uint32_t>(width) - 1U;
  auto *const misaligned = builder_.CreateIsNotNull(builder_.CreateAnd(address, mask));
  if (retry == nullptr) {
    fail_if(misaligned, fault);
  } else {
    auto *const aligned = llvm::BasicBlock::Create(builder_.getContext(), "ram.aligned", function_);
    probable_branch(builder_.CreateNot(misaligned), aligned, retry);
    builder_.SetInsertPoint(aligned);
  }
}

void Lowering::store_at(llvm::Value *address,
                        llvm::Value *value,
                        StorePart part,
                        llvm::BasicBlock *retry) {
  const auto width = store_width(part);
  require_aligned(address, width, Stop::misaligned_store, retry);
  if (part == StorePart::high_half) { value = builder_.CreateLShr(value, 16U); }
  store_memory(address, width, value, retry);
}

RuntimeOperation write_operation(MemoryWidth width) noexcept {
  switch (width) {
    case MemoryWidth::byte: return RuntimeOperation::write_byte;
    case MemoryWidth::halfword: return RuntimeOperation::write_halfword;
    case MemoryWidth::word: return RuntimeOperation::write_word;
  }
  std::unreachable();
}

llvm::Value *Lowering::ram_position(llvm::Value *windows,
                                    std::uint32_t size,
                                    llvm::Value *address,
                                    llvm::BasicBlock &hit,
                                    llvm::PHINode **notify) {
  auto &context = builder_.getContext();
  auto *const bounds = builder_.getInt32Ty();
  const bool single = size <= 4U;
  const auto limit_offset =
      offsetof(RamWindow, end_offsets) +
      (single ? sizeof(std::uint32_t) * static_cast<unsigned>(std::countr_zero(size)) : 0U);
  auto *const pointer = builder_.getPtrTy();
  llvm::IRBuilder<> join(&hit);
  const auto window_count = use_ram_page_table_ ? 1U : static_cast<unsigned>(RamWindows{}.size());
  auto *const selected = join.CreatePHI(pointer, window_count);
  if (notify != nullptr) { *notify = join.CreatePHI(builder_.getInt8Ty(), window_count); }
  auto *const miss = llvm::BasicBlock::Create(context, "ram.miss", function_);
  for (std::size_t index = 0; index < window_count; ++index) {
    llvm::Value *window_offset = builder_.getInt64(sizeof(RamWindow) * index);
    if (use_ram_page_table_) {
      static_assert(offsetof(NativeReads, windows) == 0 && offsetof(NativeWrites, windows) == 0);
      const auto table_offset = notify == nullptr ? offsetof(NativeReads, page_offsets)
                                                  : offsetof(NativeWrites, page_offsets);
      auto *const page = builder_.CreateZExt(builder_.CreateLShr(address, native_page_shift),
                                             builder_.getInt64Ty());
      auto *const table_index = builder_.CreateAdd(page, builder_.getInt64(table_offset));
      auto *const entry = builder_.CreateInBoundsGEP(builder_.getInt8Ty(), windows, table_index);
      window_offset = builder_.CreateZExt(builder_.CreateLoad(builder_.getInt8Ty(), entry),
                                          builder_.getInt64Ty());
    }
    const auto member = [this, windows, window_offset](std::size_t offset) {
      return builder_.CreateInBoundsGEP(
          builder_.getInt8Ty(),
          windows,
          builder_.CreateAdd(window_offset, builder_.getInt64(offset)));
    };
    auto *const first = builder_.CreateLoad(bounds, member(offsetof(RamWindow, first)));
    auto *const limit = builder_.CreateLoad(bounds, member(limit_offset));
    // A wrapped offset is at least the largest possible window at this base.
    auto *const offset = builder_.CreateSub(address, first);
    auto *const inside =
        single
            ? builder_.CreateICmpULT(offset, limit)
            : builder_.CreateAnd(builder_.CreateICmpUGE(limit, builder_.getInt32(size)),
                                 builder_.CreateICmpULE(
                                     offset, builder_.CreateSub(limit, builder_.getInt32(size))));
    auto *const matched = llvm::BasicBlock::Create(context, "ram.matched", function_);
    auto *const next = index + 1 == window_count
                           ? miss
                           : llvm::BasicBlock::Create(context, "ram.check", function_);
    auto *const watch = llvm::BasicBlock::Create(context, "ram.watch.access", function_);
    auto *const check_first = llvm::BasicBlock::Create(context, "ram.access.first", function_);
    auto *const direct = llvm::BasicBlock::Create(context, "ram.address", function_);
    if (use_ram_page_table_) {
      probable_branch(inside, matched, next);
    } else {
      builder_.CreateCondBr(inside, matched, next);
    }
    builder_.SetInsertPoint(matched);
    auto *const range = builder_.CreateLoad(pointer, member(offsetof(RamWindow, access_range)));
    builder_.CreateCondBr(builder_.CreateIsNull(range), direct, watch);
    const auto field = [this, range](std::size_t member_offset) {
      return builder_.CreateInBoundsGEP(
          builder_.getInt8Ty(), range, builder_.getInt64(member_offset));
    };
    builder_.SetInsertPoint(watch);
    auto *const wide = builder_.getInt64Ty();
    auto *const start = builder_.CreateZExt(address, wide);
    auto *const end = builder_.CreateLoad(wide, field(offsetof(MappedRange, end)));
    probable_branch(builder_.CreateICmpUGE(start, end), direct, check_first);
    builder_.SetInsertPoint(check_first);
    auto *const watch_start =
        builder_.CreateZExt(builder_.CreateLoad(bounds, field(offsetof(MappedRange, first))), wide);
    auto *const overlaps = builder_.CreateAnd(
        builder_.CreateICmpULT(watch_start, end),
        builder_.CreateICmpULT(watch_start, builder_.CreateAdd(start, builder_.getInt64(size))));
    // A grouped instruction can retry on the scalar path at the access cycle.
    probable_branch(builder_.CreateNot(overlaps), direct, miss);
    builder_.SetInsertPoint(direct);
    auto *const base = builder_.CreateLoad(pointer, member(offsetof(RamWindow, bytes)));
    auto *const position = builder_.CreateGEP(
        builder_.getInt8Ty(), base, builder_.CreateZExt(offset, builder_.getInt64Ty()));
    selected->addIncoming(position, direct);
    if (notify != nullptr) {
      (*notify)->addIncoming(
          builder_.CreateLoad(builder_.getInt8Ty(), member(offsetof(RamWindow, notify_writes))),
          direct);
    }
    builder_.CreateBr(&hit);
    builder_.SetInsertPoint(next);
  }
  return selected;
}

void Lowering::store_memory(llvm::Value *address,
                            MemoryWidth width,
                            llvm::Value *value,
                            llvm::BasicBlock *retry) {
  const auto operation = write_operation(width);
  const auto size = static_cast<std::uint32_t>(width);
  auto *const word = builder_.getInt32Ty();
  auto *const written = builder_.CreateTruncOrBitCast(value, builder_.getIntNTy(size * 8));
  const auto fallback = [&] {
    runtime_call(operation, address, builder_.CreateZExtOrTrunc(written, word));
  };
  if constexpr (std::endian::native != std::endian::little) {
    fallback();
    return;
  }
  auto &context = builder_.getContext();
  auto *const direct = llvm::BasicBlock::Create(context, "ram.write", function_);
  auto *const notify = llvm::BasicBlock::Create(context, "ram.notify", function_);
  auto *const done = llvm::BasicBlock::Create(context, "write.done", function_);
  const auto member = [this](std::size_t offset) {
    return builder_.CreateInBoundsGEP(
        builder_.getInt8Ty(), native_writes_, builder_.getInt64(offset));
  };
  llvm::PHINode *observable{};
  auto *const position =
      ram_position(member(offsetof(NativeWrites, windows)), size, address, *direct, &observable);
  if (retry == nullptr) {
    fallback();
    builder_.CreateBr(done);
  } else {
    builder_.CreateBr(retry);
  }
  builder_.SetInsertPoint(direct);
  const auto commit = [&] { builder_.CreateAlignedStore(written, position, llvm::Align(1)); };
  if (retry == nullptr) { commit(); }
  auto *const io_entry = llvm::BasicBlock::Create(context, "ram.io", function_);
  builder_.CreateCondBr(builder_.CreateIsNull(observable), done, io_entry);
  builder_.SetInsertPoint(io_entry);
  auto *const pointer = builder_.getPtrTy();
  auto *const io = builder_.CreateLoad(pointer, member(offsetof(NativeWrites, io)));
  auto *const check_callback = llvm::BasicBlock::Create(context, "ram.check.notify", function_);
  auto *const check_watch = llvm::BasicBlock::Create(context, "ram.check.watch", function_);
  builder_.CreateCondBr(builder_.CreateIsNotNull(io), check_watch, done);
  builder_.SetInsertPoint(check_watch);
  const auto binding = [this, io](std::size_t offset) {
    return builder_.CreateInBoundsGEP(builder_.getInt8Ty(), io, builder_.getInt64(offset));
  };
  auto *const range = builder_.CreateLoad(pointer, binding(offsetof(Io, mapped_write_range)));
  auto *const check_end = llvm::BasicBlock::Create(context, "ram.watch.end", function_);
  builder_.CreateCondBr(builder_.CreateIsNull(range), check_callback, check_end);
  builder_.SetInsertPoint(check_end);
  const auto bounds = [this, range](std::size_t offset) {
    return builder_.CreateInBoundsGEP(builder_.getInt8Ty(), range, builder_.getInt64(offset));
  };
  auto *const wide = builder_.getInt64Ty();
  auto *const start = builder_.CreateZExt(address, wide);
  auto *const end = builder_.CreateLoad(wide, bounds(offsetof(MappedWriteRange, end)));
  auto *const check_first = llvm::BasicBlock::Create(context, "ram.watch.first", function_);
  probable_branch(builder_.CreateICmpUGE(start, end), done, check_first);
  builder_.SetInsertPoint(check_first);
  auto *const first = builder_.CreateZExt(
      builder_.CreateLoad(word, bounds(offsetof(MappedWriteRange, first))), wide);
  auto *const write_end = builder_.CreateAdd(start, builder_.getInt64(size));
  auto *const overlaps = builder_.CreateAnd(builder_.CreateICmpULT(first, end),
                                            builder_.CreateICmpULT(first, write_end));
  probable_branch(builder_.CreateNot(overlaps), done, check_callback);
  builder_.SetInsertPoint(check_callback);
  auto *const callback = builder_.CreateLoad(pointer, binding(offsetof(Io, on_mapped_write)));
  builder_.CreateCondBr(builder_.CreateIsNotNull(callback), notify, done);
  builder_.SetInsertPoint(notify);
  if (retry == nullptr) {
    auto *const owner = builder_.CreateLoad(pointer, binding(offsetof(Io, owner)));
    auto *const byte = builder_.getInt8Ty();
    auto *const signature =
        llvm::FunctionType::get(builder_.getVoidTy(), {pointer, word, byte}, false);
    publish_progress(builder_);
    auto *const call = builder_.CreateCall(
        signature, callback, {owner, address, builder_.getInt8(static_cast<std::uint8_t>(width))});
    call->addParamAttr(2, llvm::Attribute::ZExt);
    reload_progress();
    builder_.CreateBr(done);
  } else {
    builder_.CreateBr(retry);
  }
  builder_.SetInsertPoint(done);
  if (retry != nullptr) { commit(); }
}

RuntimeOperation read_operation(MemoryWidth width) noexcept {
  switch (width) {
    case MemoryWidth::byte: return RuntimeOperation::read_byte;
    case MemoryWidth::halfword: return RuntimeOperation::read_halfword;
    case MemoryWidth::word: return RuntimeOperation::read_word;
  }
  std::unreachable();
}

llvm::Value *
Lowering::read_register_view(llvm::Value *address, MemoryWidth width, std::uint32_t prefix_cycles) {
  auto &context = builder_.getContext();
  auto *const miss = llvm::BasicBlock::Create(context, "register.miss", function_);
  auto *const timed = llvm::BasicBlock::Create(context, "register.timed", function_);
  auto *const hit = llvm::BasicBlock::Create(context, "register.hit", function_);
  auto *const done = llvm::BasicBlock::Create(context, "register.done", function_);
  const auto index = static_cast<unsigned>(std::countr_zero(static_cast<unsigned>(width)));
  const auto entry = offsetof(NativeReads, registers) + (sizeof(RegisterRead) * index);
  const auto member = [this, entry](std::size_t offset) {
    return builder_.CreateInBoundsGEP(
        builder_.getInt8Ty(), native_reads_, builder_.getInt64(entry + offset));
  };
  auto *const word = builder_.getInt32Ty();
  auto *const pointer = builder_.getPtrTy();
  auto *const expected = builder_.CreateLoad(word, member(offsetof(RegisterRead, address)));
  auto *const deadline = builder_.CreateLoad(pointer, member(offsetof(RegisterRead, valid_until)));
  auto *const matches = builder_.CreateAnd(builder_.CreateICmpEQ(address, expected),
                                           builder_.CreateIsNotNull(deadline));
  builder_.CreateCondBr(matches, timed, miss);
  builder_.SetInsertPoint(timed);
  auto *const ticks = builder_.getInt64Ty();
  auto *const now = builder_.CreateLoad(ticks, elapsed_cycles_);
  auto *const read_cycle = builder_.CreateAdd(now, builder_.getInt64(prefix_cycles));
  auto *const limit = builder_.CreateLoad(ticks, deadline);
  builder_.CreateCondBr(builder_.CreateICmpULT(read_cycle, limit), hit, miss);
  builder_.SetInsertPoint(hit);
  auto *const value = builder_.CreateLoad(pointer, member(offsetof(RegisterRead, value)));
  builder_.CreateBr(done);
  builder_.SetInsertPoint(miss);
  builder_.CreateBr(done);
  builder_.SetInsertPoint(done);
  auto *const result = builder_.CreatePHI(pointer, 2);
  result->addIncoming(value, hit);
  result->addIncoming(llvm::ConstantPointerNull::get(pointer), miss);
  return result;
}

llvm::Value *Lowering::load_memory(llvm::Value *address,
                                   MemoryWidth width,
                                   llvm::BasicBlock *retry,
                                   std::uint32_t prefix_cycles) {
  const auto operation = read_operation(width);
  if constexpr (std::endian::native != std::endian::little) {
    return runtime_call(operation, address);
  }
  auto *const word = builder_.getInt32Ty();
  const auto size = static_cast<std::uint32_t>(width);
  auto &context = builder_.getContext();
  auto *const direct = llvm::BasicBlock::Create(context, "ram.read", function_);
  // A granted turn delays the cycle counter. Device reads need the exact
  // cycle, so only an unobserved mapped load can stay in that turn.
  if (loop_ram_only_) {
    auto *const position = ram_position(read_windows_, size, address, *direct);
    builder_.CreateBr(retry);
    builder_.SetInsertPoint(direct);
    auto *const loaded =
        builder_.CreateAlignedLoad(builder_.getIntNTy(size * 8), position, llvm::Align(1));
    return builder_.CreateZExtOrTrunc(loaded, word);
  }
  auto *const register_hit = llvm::BasicBlock::Create(context, "register.read", function_);
  auto *const slow = llvm::BasicBlock::Create(context, "read.slow", function_);
  auto *const done = llvm::BasicBlock::Create(context, "read.done", function_);
  auto *const position = ram_position(read_windows_, size, address, *direct);
  auto *const snapshot = read_register_view(address, width, prefix_cycles);
  builder_.CreateCondBr(builder_.CreateIsNotNull(snapshot), register_hit, slow);
  builder_.SetInsertPoint(register_hit);
  auto *const value = builder_.CreateLoad(word, snapshot);
  const auto mask = std::numeric_limits<std::uint32_t>::max() >> ((4U - size) * 8U);
  auto *const mmr = builder_.CreateAnd(value, mask);
  builder_.CreateBr(done);
  builder_.SetInsertPoint(direct);
  auto *const loaded =
      builder_.CreateAlignedLoad(builder_.getIntNTy(size * 8), position, llvm::Align(1));
  auto *const mapped = builder_.CreateZExtOrTrunc(loaded, word);
  builder_.CreateBr(done);
  builder_.SetInsertPoint(slow);
  llvm::Value *fallback{};
  llvm::BasicBlock *external{};
  if (retry != nullptr) {
    builder_.CreateBr(retry);
  } else {
    fallback = runtime_call(operation, address);
    external = builder_.GetInsertBlock();
    builder_.CreateBr(done);
  }
  builder_.SetInsertPoint(done);
  auto *const result = builder_.CreatePHI(word, retry == nullptr ? 3 : 2);
  result->addIncoming(mapped, direct);
  result->addIncoming(mmr, register_hit);
  if (fallback != nullptr) { result->addIncoming(fallback, external); }
  return result;
}

llvm::Value *Lowering::load_at(llvm::Value *address,
                               MemoryWidth width,
                               bool extend,
                               llvm::BasicBlock *retry,
                               std::uint32_t prefix_cycles) {
  const auto size = static_cast<std::uint32_t>(width);
  require_aligned(address, width, Stop::misaligned_load, retry);
  auto *const raw = load_memory(address, width, retry, prefix_cycles);
  if (width == MemoryWidth::word) { return raw; }
  auto *const limited = builder_.CreateTrunc(raw, builder_.getIntNTy(8U * size));
  return extend ? builder_.CreateSExt(limited, builder_.getInt32Ty())
                : builder_.CreateZExt(limited, builder_.getInt32Ty());
}

llvm::Value *Lowering::modified_index(Register reg, llvm::Value *position, llvm::Value *delta) {
  const auto index = static_cast<unsigned>(reg) - static_cast<unsigned>(Register::i0);
  constexpr std::array bases{Register::b0, Register::b1, Register::b2, Register::b3};
  constexpr std::array lengths{Register::l0, Register::l1, Register::l2, Register::l3};
  auto *const base = read(bases[index]);
  auto *const length = read(lengths[index]);
  auto *const wide_type = builder_.getInt64Ty();
  auto *const wide_next = builder_.CreateAdd(builder_.CreateZExt(position, wide_type),
                                             builder_.CreateZExt(delta, wide_type));
  auto *const next = builder_.CreateTrunc(wide_next, builder_.getInt32Ty());
  auto *const upper = builder_.CreateAdd(builder_.CreateZExt(base, wide_type),
                                         builder_.CreateZExt(length, wide_type));
  auto *const wrap_forward = builder_.CreateICmpUGE(wide_next, upper);

  // Keep the carry from the 32-bit addition when testing a negative modifier.
  constexpr auto address_bits = 32U;
  auto *const carries = builder_.CreateIsNotNull(builder_.CreateLShr(wide_next, address_bits));
  auto *const above_zero = builder_.CreateOr(negative(position), carries);
  auto *const wrap_backward = builder_.CreateICmpEQ(above_zero, builder_.CreateICmpULT(next, base));
  auto *const forward = builder_.CreateSelect(wrap_forward, builder_.CreateSub(next, length), next);
  auto *const backward =
      builder_.CreateSelect(wrap_backward, builder_.CreateAdd(next, length), next);
  return builder_.CreateSelect(negative(delta), backward, forward);
}

void Lowering::update_pointer(
    Register reg, llvm::Value *base, PointerUpdate action, MemoryWidth width, Register modifier) {
  if (action == PointerUpdate::none) { return; }
  const auto size = static_cast<std::uint32_t>(width);
  const auto step = action == PointerUpdate::decrement ? 0U - size : size;
  auto *const delta = action == PointerUpdate::modifier ? read(modifier) : builder_.getInt32(step);
  auto *const next = reg >= Register::i0 && reg <= Register::i3 ? modified_index(reg, base, delta)
                                                                : builder_.CreateAdd(base, delta);
  write(reg, next);
}

void Lowering::store(const Store &operation, llvm::BasicBlock *retry) {
  auto *const base = read(operation.address);
  auto *const address = builder_.CreateAdd(
      base, builder_.getInt32(static_cast<std::uint32_t>(operation.displacement)));
  store_at(address, read(operation.source), operation.part, retry);
  update_pointer(
      operation.address, base, operation.update, store_width(operation.part), operation.modifier);
  accumulator_widths_.fill(accumulator_bits);
}

void Lowering::load(const Load &operation, llvm::BasicBlock *retry, std::uint32_t prefix_cycles) {
  auto *const base = read(operation.address);
  auto *const address = builder_.CreateAdd(
      base, builder_.getInt32(static_cast<std::uint32_t>(operation.displacement)));
  auto *const value =
      load_at(address, operation.width, operation.sign_extend, retry, prefix_cycles);
  if (operation.part == LoadPart::word) {
    write(operation.destination, value);
  } else {
    write_half(operation.destination,
               builder_.CreateTrunc(value, builder_.getInt16Ty()),
               operation.part == LoadPart::high_half);
  }
  update_pointer(operation.address, base, operation.update, operation.width, operation.modifier);
}

void Lowering::stack_register(const StackRegister &operation,
                              llvm::BasicBlock *retry,
                              std::uint32_t prefix_cycles) {
  const auto reg = operation.reg;
  if (requires_supervisor(reg)) { runtime_call(RuntimeOperation::require_supervisor); }
  auto *const sp = read(Register::sp);
  auto *const word = builder_.getInt32(4);
  if (operation.push) {
    auto *const destination = builder_.CreateSub(sp, word);
    store_at(destination, read(reg), StorePart::word, retry);
    latch_cycle_high(reg);
    write(Register::sp, destination);
    if (reg == Register::reti) { runtime_call(RuntimeOperation::unmask_after_push); }
  } else {
    write_register_move(reg, load_at(sp, MemoryWidth::word, false, retry, prefix_cycles));
    write(Register::sp, builder_.CreateAdd(sp, word));
    if (reg == Register::reti) { runtime_call(RuntimeOperation::mask_after_pop); }
  }
}

void Lowering::stack_registers(const StackRegisters &operation, llvm::BasicBlock *retry) {
  if constexpr (std::endian::native != std::endian::little) {
    stack_registers_scalar(operation);
    return;
  }
  std::array<Register, 14> regs{};
  std::size_t count{};
  const auto data_end = static_cast<unsigned>(Register::p0);
  const auto pointer_end = static_cast<unsigned>(Register::sp);
  for (unsigned r = operation.first_data; r < data_end; ++r) {
    regs[count++] = static_cast<Register>(r);
  }
  for (unsigned r = data_end + operation.first_pointer; r < pointer_end; ++r) {
    regs[count++] = static_cast<Register>(r);
  }
  if (count == 0) { return; }
  if (count == 1 && retry == nullptr) {
    stack_registers_scalar(operation);
    return;
  }

  auto &context = builder_.getContext();
  auto *const fallback = retry == nullptr
                             ? llvm::BasicBlock::Create(context, "stack.scalar", function_, exit_)
                             : retry;
  const auto bytes = static_cast<std::uint32_t>(count * 4U);
  auto *const sp = read(Register::sp);
  auto *const first = operation.push ? builder_.CreateSub(sp, builder_.getInt32(bytes)) : sp;
  auto *const memory = mapped_stack(first, bytes, operation.push, fallback);

  for (std::size_t i = 0; i < count; ++i) {
    const auto reg = regs[count - 1U - i];
    auto *const word =
        builder_.CreateInBoundsGEP(builder_.getInt8Ty(), memory, builder_.getInt64(i * 4U));
    if (operation.push) {
      builder_.CreateAlignedStore(read(reg), word, llvm::Align(1));
    } else {
      builder_.CreateStore(builder_.CreateAlignedLoad(builder_.getInt32Ty(), word, llvm::Align(1)),
                           location(reg));
    }
  }
  builder_.CreateStore(operation.push ? first : builder_.CreateAdd(sp, builder_.getInt32(bytes)),
                       location(Register::sp));
  if (retry != nullptr) { return; }
  auto *const done = llvm::BasicBlock::Create(context, "stack.done", function_, exit_);
  builder_.CreateBr(done);
  builder_.SetInsertPoint(fallback);
  stack_registers_scalar(operation);
  builder_.CreateBr(done);
  builder_.SetInsertPoint(done);
}

llvm::Value *Lowering::mapped_stack(llvm::Value *first,
                                    std::uint32_t bytes,
                                    bool push,
                                    llvm::BasicBlock *fallback) {
  auto &context = builder_.getContext();
  auto make = [&](const char *name) {
    return llvm::BasicBlock::Create(context, name, function_, exit_);
  };
  auto *const lookup = make("stack.window");
  auto *const checked = make("stack.checked");
  auto *const access = push ? make("stack.access") : checked;
  builder_.CreateCondBr(builder_.CreateIsNull(builder_.CreateAnd(first, 3U)), lookup, fallback);
  builder_.SetInsertPoint(lookup);
  auto *windows = read_windows_;
  if (push) {
    windows = builder_.CreateInBoundsGEP(
        builder_.getInt8Ty(), native_writes_, builder_.getInt64(offsetof(NativeWrites, windows)));
  }
  llvm::PHINode *observable{};
  auto *const memory = ram_position(windows, bytes, first, *checked, push ? &observable : nullptr);
  builder_.CreateBr(fallback);
  builder_.SetInsertPoint(checked);

  // Keep device notifications and the exact partial effects on the scalar path.
  if (push) {
    auto *const check_observer = make("stack.observer");
    builder_.CreateCondBr(builder_.CreateIsNull(observable), access, check_observer);
    builder_.SetInsertPoint(check_observer);
    const auto field = [&](llvm::Value *ptr, std::size_t offset) {
      return builder_.CreateInBoundsGEP(builder_.getInt8Ty(), ptr, builder_.getInt64(offset));
    };
    auto *const pointer = builder_.getPtrTy();
    auto *const io =
        builder_.CreateLoad(pointer, field(native_writes_, offsetof(NativeWrites, io)));
    auto *const watch = make("stack.watch");
    builder_.CreateCondBr(builder_.CreateIsNull(io), access, watch);
    builder_.SetInsertPoint(watch);
    auto *const range = builder_.CreateLoad(pointer, field(io, offsetof(Io, mapped_write_range)));
    auto *const bounds = make("stack.bounds");
    builder_.CreateCondBr(builder_.CreateIsNull(range), fallback, bounds);
    builder_.SetInsertPoint(bounds);
    auto *const wide = builder_.getInt64Ty();
    auto *const start = builder_.CreateZExt(first, wide);
    auto *const end = builder_.CreateLoad(wide, field(range, offsetof(MappedWriteRange, end)));
    auto *const watched = builder_.CreateZExt(
        builder_.CreateLoad(builder_.getInt32Ty(), field(range, offsetof(MappedWriteRange, first))),
        wide);
    auto *const overlaps = builder_.CreateAnd(
        builder_.CreateICmpULT(start, end),
        builder_.CreateAnd(
            builder_.CreateICmpULT(watched, end),
            builder_.CreateICmpULT(watched, builder_.CreateAdd(start, builder_.getInt64(bytes)))));
    builder_.CreateCondBr(overlaps, fallback, access);
    builder_.SetInsertPoint(access);
  }

  return memory;
}

void Lowering::stack_registers_scalar(const StackRegisters &operation) {
  auto *address = read(Register::sp);
  const auto data_begin = static_cast<unsigned>(operation.first_data);
  const auto pointer_begin = static_cast<unsigned>(Register::p0) + operation.first_pointer;
  const auto data_end = static_cast<unsigned>(Register::p0);
  const auto pointer_end = static_cast<unsigned>(Register::sp);
  if (operation.push) {
    for (unsigned reg = data_begin; reg < data_end; ++reg) {
      address = builder_.CreateSub(address, builder_.getInt32(4));
      store_at(address, read(static_cast<Register>(reg)), StorePart::word);
    }
    for (unsigned reg = pointer_begin; reg < pointer_end; ++reg) {
      address = builder_.CreateSub(address, builder_.getInt32(4));
      store_at(address, read(static_cast<Register>(reg)), StorePart::word);
    }
  } else {
    for (unsigned reg = pointer_end; reg > pointer_begin; --reg) {
      builder_.CreateStore(load_at(address, MemoryWidth::word),
                           location(static_cast<Register>(reg - 1U)));
      address = builder_.CreateAdd(address, builder_.getInt32(4));
    }
    for (unsigned reg = data_end; reg > data_begin; --reg) {
      builder_.CreateStore(load_at(address, MemoryWidth::word),
                           location(static_cast<Register>(reg - 1U)));
      address = builder_.CreateAdd(address, builder_.getInt32(4));
    }
  }
  builder_.CreateStore(address, location(Register::sp));
}

void Lowering::stack_frame(const StackFrame &operation, llvm::BasicBlock *retry) {
  if constexpr (std::endian::native != std::endian::little) {
    stack_frame_scalar(operation);
    return;
  }

  auto &context = builder_.getContext();
  auto *const fallback = retry == nullptr
                             ? llvm::BasicBlock::Create(context, "frame.scalar", function_, exit_)
                             : retry;
  auto *const word = builder_.getInt32Ty();
  auto *const frame = operation.link ? builder_.CreateSub(read(Register::sp), builder_.getInt32(8))
                                     : read(Register::fp);
  auto *const saved_frame = mapped_stack(frame, 8, operation.link, fallback);
  auto *const saved_return =
      builder_.CreateInBoundsGEP(builder_.getInt8Ty(), saved_frame, builder_.getInt64(4));
  if (operation.link) {
    builder_.CreateAlignedStore(read(Register::rets), saved_return, llvm::Align(1));
    builder_.CreateAlignedStore(read(Register::fp), saved_frame, llvm::Align(1));
    builder_.CreateStore(frame, location(Register::fp));
    builder_.CreateStore(builder_.CreateSub(frame, builder_.getInt32(operation.size)),
                         location(Register::sp));
  } else {
    builder_.CreateStore(builder_.CreateAlignedLoad(word, saved_frame, llvm::Align(1)),
                         location(Register::fp));
    builder_.CreateStore(builder_.CreateAlignedLoad(word, saved_return, llvm::Align(1)),
                         location(Register::rets));
    builder_.CreateStore(builder_.CreateAdd(frame, builder_.getInt32(8)), location(Register::sp));
  }
  if (retry != nullptr) { return; }
  auto *const done = llvm::BasicBlock::Create(context, "frame.done", function_, exit_);
  builder_.CreateBr(done);
  builder_.SetInsertPoint(fallback);
  stack_frame_scalar(operation);
  builder_.CreateBr(done);
  builder_.SetInsertPoint(done);
}

void Lowering::stack_frame_scalar(const StackFrame &operation) {
  if (operation.link) {
    auto *const stack = read(Register::sp);
    auto *const saved_return = builder_.CreateSub(stack, builder_.getInt32(4));
    auto *const saved_frame = builder_.CreateSub(stack, builder_.getInt32(8));
    store_at(saved_return, read(Register::rets), StorePart::word);
    store_at(saved_frame, read(Register::fp), StorePart::word);
    builder_.CreateStore(saved_frame, location(Register::fp));
    builder_.CreateStore(builder_.CreateSub(saved_frame, builder_.getInt32(operation.size)),
                         location(Register::sp));
    return;
  }
  auto *const frame = read(Register::fp);
  builder_.CreateStore(load_at(frame, MemoryWidth::word), location(Register::fp));
  auto *const saved_return = builder_.CreateAdd(frame, builder_.getInt32(4));
  builder_.CreateStore(load_at(saved_return, MemoryWidth::word), location(Register::rets));
  builder_.CreateStore(builder_.CreateAdd(frame, builder_.getInt32(8)), location(Register::sp));
}

void Lowering::interrupt_control(const InterruptControl &operation) {
  auto *const operand = builder_.getInt32(operation.operand);
  switch (operation.operation) {
    case InterruptOperation::disable:
      runtime_call(RuntimeOperation::disable_interrupts, operand);
      break;
    case InterruptOperation::enable:
      runtime_call(RuntimeOperation::enable_interrupts,
                   nullptr,
                   read(static_cast<Register>(operation.operand)));
      break;
    case InterruptOperation::raise: runtime_call(RuntimeOperation::raise_interrupt, operand); break;
  }
}

const Lowering::LoopEdge *Lowering::loop_edge(std::uint32_t address) const {
  const auto edge = std::ranges::find(loop_edges_, address, &LoopEdge::bottom);
  return edge == loop_edges_.end() ? nullptr : &*edge;
}

llvm::ConstantInt *Lowering::loop_target(std::uint32_t address) {
  const auto *edge = loop_edge(address);
  return edge == nullptr ? nullptr : builder_.getInt32(edge->top);
}

void Lowering::setup_loop(std::uint32_t address, const LoopSetup &operation) {
  builder_.CreateStore(builder_.getInt32(address + operation.top_offset),
                       location(loop_register(Register::lt0, operation.index)));
  builder_.CreateStore(builder_.getInt32(address + operation.bottom_offset),
                       location(loop_register(Register::lb0, operation.index)));
  if (operation.count == LoopCount::keep) { return; }
  auto *count = read(operation.count_source);
  if (operation.count == LoopCount::half_pointer) { count = builder_.CreateLShr(count, 1); }
  builder_.CreateStore(count, location(loop_register(Register::lc0, operation.index)));
}

llvm::Value *Lowering::next_address(std::uint32_t address, std::uint32_t sequential) {
  const std::array bottoms{builder_.CreateICmpEQ(read(Register::lb0), builder_.getInt32(address)),
                           builder_.CreateICmpEQ(read(Register::lb1), builder_.getInt32(address))};
  auto *const fallthrough = builder_.getInt32(sequential);
  auto *direct = builder_.GetInsertBlock();
  llvm::Value *destination = fallthrough;
  auto &context = builder_.getContext();
  auto *const retirement = llvm::BasicBlock::Create(context, "loop.retire", function_, exit_);
  auto *const done = llvm::BasicBlock::Create(context, "loop.done", function_, exit_);
  if (const auto *edge = loop_edge(address)) {
    // LSETUP predicts the counter, but the live registers determine the
    // destination. Loop 1 always wins while it repeats at a shared bottom.
    direct = llvm::BasicBlock::Create(context, "loop.repeat", function_, exit_);
    const auto counter = loop_register(Register::lc0, edge->index);
    auto *const count = read(counter);
    auto *const selected = edge->index == 1U
                               ? bottoms[1]
                               : builder_.CreateAnd(bottoms[0], builder_.CreateNot(bottoms[1]));
    probable_branch(
        builder_.CreateAnd(selected, builder_.CreateICmpUGT(count, builder_.getInt32(1))),
        direct,
        retirement);
    builder_.SetInsertPoint(direct);
    write(counter, builder_.CreateSub(count, builder_.getInt32(1)));
    destination = read(loop_register(Register::lt0, edge->index));
    builder_.CreateBr(done);
  } else {
    auto *const matches_bottom = builder_.CreateOr(bottoms[0], bottoms[1]);
    probable_branch(builder_.CreateNot(matches_bottom), done, retirement);
  }
  builder_.SetInsertPoint(retirement);
  llvm::Value *repeats = builder_.getFalse();
  llvm::Value *next = fallthrough;
  // Loop 1 has priority. If it completes on this instruction, loop 0 can
  // also decrement and redirect control when both loops share a bottom.
  for (const unsigned index : {1U, 0U}) {
    auto *counter = location(loop_register(Register::lc0, index));
    auto *count = builder_.CreateLoad(builder_.getInt32Ty(), counter);
    auto *at_bottom = bottoms[index];
    auto *enabled = builder_.CreateAnd(at_bottom, builder_.CreateNot(repeats));
    auto *active = builder_.CreateAnd(enabled, builder_.CreateICmpNE(count, builder_.getInt32(0)));
    auto *decremented =
        builder_.CreateSub(count, builder_.CreateZExt(active, builder_.getInt32Ty()));
    builder_.CreateStore(decremented, counter);
    repeats = builder_.CreateAnd(active, builder_.CreateICmpNE(decremented, builder_.getInt32(0)));
    next = builder_.CreateSelect(repeats, read(loop_register(Register::lt0, index)), next);
  }
  builder_.CreateBr(done);
  builder_.SetInsertPoint(done);
  auto *const result = builder_.CreatePHI(builder_.getInt32Ty(), 2);
  result->addIncoming(destination, direct);
  result->addIncoming(next, retirement);
  return result;
}

llvm::Value *Lowering::branch_target(std::uint32_t address, const Branch &operation) {
  if (const auto *displacement = std::get_if<std::int32_t>(&operation.target)) {
    return builder_.getInt32(address + static_cast<std::uint32_t>(*displacement));
  }
  auto *const value = read(std::get<Register>(operation.target));
  if (operation.register_relative_to_pc) {
    return builder_.CreateAdd(builder_.getInt32(address), value);
  }
  return value;
}

void Lowering::write_register_move(Register destination, llvm::Value *value) {
  if (destination == Register::lt0 || destination == Register::lt1) {
    value = builder_.CreateAnd(value, ~1U);
  }
  if (destination == Register::astat) { value = builder_.CreateAnd(value, astat_mask); }
  if (destination == Register::cycles2) {
    flush_counter(builder_);
    builder_.CreateStore(value, cycles_high_);
  } else {
    write(destination, value);
  }
}

bool Lowering::move(const RegisterMove &operation) {
  if (requires_supervisor(operation.source) || requires_supervisor(operation.destination)) {
    runtime_call(RuntimeOperation::require_supervisor);
  }
  auto *value = read(operation.source);
  latch_cycle_high(operation.source);
  if (operation.condition != MoveCondition::always) {
    auto *const cc = builder_.CreateAnd(read(Register::astat), condition_flag);
    auto *const taken = operation.condition == MoveCondition::if_set ? builder_.CreateIsNotNull(cc)
                                                                     : builder_.CreateIsNull(cc);
    value = builder_.CreateSelect(taken, value, read(operation.destination));
  }
  write_register_move(operation.destination, value);
  return operation.destination == Register::syscfg;
}

bool Lowering::control_effects(Control operation) {
  switch (operation) {
    case Control::core_sync: runtime_call(RuntimeOperation::core_sync); return true;
    case Control::system_sync: runtime_call(RuntimeOperation::system_sync); return true;
    case Control::return_interrupt: runtime_call(RuntimeOperation::return_interrupt); return true;
    default: return false;
  }
}

bool Lowering::stack_effects(const Instruction &decoded,
                             llvm::BasicBlock *retry,
                             std::uint32_t prefix_cycles) {
  const auto &operation = decoded.operation;
  if (const auto *stack = std::get_if<StackRegister>(&operation)) {
    stack_register(*stack, retry, prefix_cycles);
  } else if (const auto *registers = std::get_if<StackRegisters>(&operation)) {
    stack_registers(*registers, retry);
  } else if (const auto *frame = std::get_if<StackFrame>(&operation)) {
    stack_frame(*frame, retry);
  } else {
    return false;
  }
  accumulator_widths_.fill(accumulator_bits);
  return true;
}

bool Lowering::dsp_effects(const Instruction &decoded) {
  const auto &operation = decoded.operation;
  if (const auto *pack = std::get_if<PackHalves>(&operation)) {
    pack_halves(*pack);
  } else if (const auto *align = std::get_if<ByteAlign>(&operation)) {
    auto *const high = builder_.CreateShl(read(align->high_source), word_bits - align->shift);
    auto *const low = builder_.CreateLShr(read(align->low_source), align->shift);
    write(align->destination, builder_.CreateOr(high, low));
  } else if (const auto *field = std::get_if<BitField>(&operation)) {
    bit_field(*field);
  } else if (const auto *sign_bits = std::get_if<SignBits>(&operation)) {
    count_sign_bits(*sign_bits);
  } else if (const auto *dag = std::get_if<DagModify>(&operation)) {
    modify_dag(*dag);
  } else if (const auto *half = std::get_if<HalfwordArithmetic>(&operation)) {
    halfword(*half);
  } else if (const auto *halfword_shift = std::get_if<HalfwordShift>(&operation)) {
    half_shift(*halfword_shift);
  } else if (const auto *vector_shift = std::get_if<PackedLogicalShift>(&operation)) {
    packed_shift(*vector_shift);
  } else if (const auto *word_shift = std::get_if<DspWordShift>(&operation)) {
    shift(*word_shift);
  } else if (const auto *lanes = std::get_if<PackedArithmetic>(&operation)) {
    packed(*lanes);
  } else if (const auto *arithmetic = std::get_if<QuadArithmetic>(&operation)) {
    quad(*arithmetic);
  } else if (const auto *clear = std::get_if<AccumulatorClear>(&operation)) {
    clear_accumulators(*clear);
  } else if (const auto *accumulator = std::get_if<AccumulatorLoad>(&operation)) {
    load_accumulator(*accumulator);
  } else if (const auto *shift = std::get_if<AccumulatorShift>(&operation)) {
    shift_accumulator(*shift);
  } else if (const auto *add = std::get_if<AccumulatorAdd>(&operation)) {
    add_accumulators(*add);
  } else if (const auto *mac = std::get_if<DspMac>(&operation)) {
    multiply_accumulate(*mac);
  } else if (const auto *product = std::get_if<DspMultiply>(&operation)) {
    multiply(*product);
  } else if (const auto *rotation = std::get_if<Rotate>(&operation)) {
    rotate(*rotation);
  } else {
    return false;
  }
  return true;
}

bool Lowering::effects(std::uint32_t address, const Instruction &decoded) {
  const auto &operation = decoded.operation;
  if (const auto *immediate = std::get_if<ImmediateLoad>(&operation)) {
    load(*immediate);
  } else if (const auto *register_move = std::get_if<RegisterMove>(&operation)) {
    return move(*register_move);
  } else if (const auto *pointer = std::get_if<PointerAdd>(&operation)) {
    auto *const displacement = builder_.getInt32(static_cast<std::uint32_t>(pointer->displacement));
    builder_.CreateStore(builder_.CreateAdd(read(pointer->destination), displacement),
                         location(pointer->destination));
  } else if (const auto *data = std::get_if<DataAdd>(&operation)) {
    add(*data);
  } else if (const auto *shifted_add = std::get_if<DataAddShift>(&operation)) {
    add_shift(*shifted_add);
  } else if (const auto *compute = std::get_if<DataBinary>(&operation)) {
    binary(*compute);
  } else if (const auto *step = std::get_if<DivisionStep>(&operation)) {
    divide_step(*step);
  } else if (const auto *extend = std::get_if<DataUnary>(&operation)) {
    unary(*extend);
  } else if (const auto *compute_pointer = std::get_if<PointerCompute>(&operation)) {
    pointer_compute(*compute_pointer);
  } else if (const auto *status = std::get_if<StatusBit>(&operation)) {
    status_bit(*status);
  } else if (const auto *condition = std::get_if<ConditionTransfer>(&operation)) {
    condition_transfer(*condition);
  } else if (const auto *data_shift = std::get_if<DataShift>(&operation)) {
    shift(*data_shift);
  } else if (const auto *register_shift = std::get_if<RegisterShift>(&operation)) {
    shift(*register_shift);
  } else if (const auto *sum = std::get_if<PointerSum>(&operation)) {
    auto *const right = builder_.CreateShl(read(sum->right), sum->shift);
    builder_.CreateStore(builder_.CreateAdd(read(sum->left), right), location(sum->destination));
  } else if (const auto *comparison = std::get_if<Compare>(&operation)) {
    compare(*comparison);
  } else if (const auto *memory = std::get_if<Load>(&operation)) {
    load(*memory);
    return true;
  } else if (const auto *transfer = std::get_if<Store>(&operation)) {
    store(*transfer);
    return true;
  } else if (const auto *loop = std::get_if<LoopSetup>(&operation)) {
    setup_loop(address, *loop);
  } else if (const auto *logic = std::get_if<LogicalImmediate>(&operation)) {
    logical(*logic);
  } else if (const auto *interrupt = std::get_if<InterruptControl>(&operation)) {
    interrupt_control(*interrupt);
    return true;
  } else if (const auto *control = std::get_if<Control>(&operation)) {
    return control_effects(*control);
  } else {
    if (dsp_effects(decoded)) { return false; }
    return stack_effects(decoded);
  }
  return false;
}

bool Lowering::memory_slot(const MemorySlot &slot,
                           llvm::BasicBlock *retry,
                           std::uint32_t prefix_cycles) {
  if (const auto *memory = std::get_if<Load>(&slot)) {
    load(*memory, retry, prefix_cycles);
    return true;
  }
  if (const auto *transfer = std::get_if<Store>(&slot)) {
    store(*transfer, retry);
    return true;
  }
  if (const auto *dag = std::get_if<DagModify>(&slot)) { modify_dag(*dag); }
  return false;
}

bool Lowering::parallel(std::uint32_t address,
                        const Instruction &decoded,
                        const std::array<MemorySlot, 2> &slots,
                        llvm::BasicBlock *retry,
                        std::uint32_t prefix_cycles) {
  pending_writes_.emplace();
  effects(address, decoded);
  const bool first = memory_slot(slots[0], retry, prefix_cycles);
  const bool second = memory_slot(slots[1], retry, prefix_cycles);
  for (const auto &[reg, value] : *pending_writes_) { builder_.CreateStore(value, location(reg)); }
  pending_writes_.reset();
  return first || second;
}

void Lowering::instruction(std::uint32_t address,
                           const Instruction &decoded,
                           llvm::BasicBlock *entry) {
  accumulator_widths_.fill(accumulator_bits);
  targets_->addCase(builder_.getInt32(address), entry == nullptr ? next_ : entry);
  builder_.SetInsertPoint(next_);
  next_ = llvm::BasicBlock::Create(builder_.getContext(), "guest", function_, exit_);

  auto *const remaining = builder_.CreateLoad(builder_.getInt64Ty(), remaining_);
  fail_if(builder_.CreateIsNull(remaining), Stop::yielded);

  const auto sequential = address + static_cast<std::uint32_t>(decoded.size_bytes);
  const auto *branch = std::get_if<Branch>(&decoded.operation);
  const auto *control = std::get_if<Control>(&decoded.operation);
  const auto *conditional = std::get_if<ConditionalBranch>(&decoded.operation);
  llvm::Value *target = nullptr;
  if (branch != nullptr) {
    target = branch_target(address, *branch);
  } else if (control != nullptr && *control == Control::return_subroutine) {
    target = read(Register::rets);
  } else if (control != nullptr && *control == Control::return_interrupt) {
    target = builder_.CreateAnd(read(Register::reti), ~1U);
  }
  if (target != nullptr) {
    fail_if(builder_.CreateICmpNE(builder_.CreateAnd(target, 1), builder_.getInt32(0)),
            Stop::misaligned_target);
  }

  const bool check_interrupts = decoded.memory_slots
                                    ? parallel(address, decoded, *decoded.memory_slots)
                                    : effects(address, decoded);
  auto *fallthrough = next_address(address, sequential);
  if (branch != nullptr && branch->link) {
    builder_.CreateStore(fallthrough, location(Register::rets));
  }
  auto *next_pc = target == nullptr ? fallthrough : target;
  auto *direct = llvm::dyn_cast_or_null<llvm::ConstantInt>(target);
  llvm::Value *elapsed = builder_.getInt32(nominal_cycles(decoded));
  if (conditional != nullptr) {
    const auto decision = decide_branch(address, *conditional, fallthrough);
    direct = decision.target;
    next_pc = decision.next_pc;
    elapsed = decision.cycles;
  }
  auto *const cycle = advance_cycles(elapsed);
  builder_.CreateStore(next_pc, pc_);
  builder_.CreateStore(builder_.CreateSub(remaining, builder_.getInt64(1)), remaining_);
  if (control != nullptr && *control == Control::idle) {
    return_with_progress(builder_, builder_.getInt32(static_cast<std::uint32_t>(Stop::idle)));
    return;
  }
  next_pc = poll_events(*cycle, next_pc, check_interrupts);
  auto *stop = builder_.CreateICmpUGE(builder_.CreateSub(cycle, entry_cycles_), cycle_budget_);
  // Core checks yield on entry. Only synchronous callbacks can request it while
  // running, and all callback-capable instructions also poll for interrupts.
  if (check_interrupts) {
    auto *const yield = builder_.CreateLoad(builder_.getInt8Ty(), yield_);
    stop = builder_.CreateOr(stop, builder_.CreateIsNotNull(yield));
  }
  fail_if(stop, Stop::yielded);
  if (direct == nullptr && target == nullptr) { direct = loop_target(address); }
  dispatch_next(*next_pc, sequential, direct, target == nullptr);
}

llvm::Value *Lowering::branch_taken(const ConditionalBranch &branch) {
  auto *const cc =
      builder_.CreateIsNotNull(builder_.CreateAnd(read(Register::astat), condition_flag));
  return branch.when_set ? cc : builder_.CreateNot(cc);
}

BranchDecision Lowering::decide_branch(std::uint32_t address,
                                       const ConditionalBranch &branch,
                                       llvm::Value *fallthrough) {
  auto *const taken = branch_taken(branch);
  auto *const target = builder_.getInt32(address + static_cast<std::uint32_t>(branch.displacement));
  return {.next_pc = builder_.CreateSelect(taken, target, fallthrough),
          .target = target,
          .cycles = builder_.CreateSelect(taken,
                                          builder_.getInt32(conditional_cycles(branch, true)),
                                          builder_.getInt32(conditional_cycles(branch, false)))};
}

void Lowering::dispatch_next(llvm::Value &next_pc,
                             std::uint32_t sequential,
                             llvm::ConstantInt *known_target,
                             bool has_fallthrough) {
  if (known_target != nullptr && (!has_fallthrough || known_target->getZExtValue() != sequential)) {
    auto *const dispatch = builder_.CreateSwitch(&next_pc, resume_, has_fallthrough ? 2 : 1);
    if (has_fallthrough) { dispatch->addCase(builder_.getInt32(sequential), next_); }
    static_edges_.emplace_back(dispatch, known_target);
    return;
  }
  if (!has_fallthrough) {
    builder_.CreateBr(resume_);
    return;
  }
  probable_branch(builder_.CreateICmpEQ(&next_pc, builder_.getInt32(sequential)), next_, resume_);
}

void Lowering::dispatch_group(llvm::Value &next_pc,
                              std::uint32_t sequential,
                              llvm::ConstantInt *target,
                              bool unconditional,
                              bool retires_loop,
                              llvm::ConstantInt *loop_head) {
  if (unconditional) {
    dispatch_next(next_pc, sequential, target, false);
  } else if (target != nullptr || retires_loop) {
    dispatch_next(next_pc, sequential, target != nullptr ? target : loop_head, true);
  } else {
    builder_.CreateBr(next_);
  }
}

llvm::Value *Lowering::guarded_target(std::uint32_t address,
                                      const Instruction &op,
                                      llvm::Value *remaining,
                                      std::size_t count,
                                      std::uint32_t cycles) {
  const auto *const transfer = std::get_if<Branch>(&op.operation);
  const auto *const control = std::get_if<Control>(&op.operation);
  if (transfer == nullptr && (control == nullptr || *control != Control::return_subroutine)) {
    return nullptr;
  }
  auto *const destination =
      transfer != nullptr ? branch_target(address, *transfer) : read(Register::rets);
  if (llvm::isa<llvm::ConstantInt>(destination)) { return destination; }

  // Reject an odd target before updating the link or either loop counter.
  // The prefix may have computed the bad pointer and must still retire.
  auto &context = builder_.getContext();
  auto *const aligned = llvm::BasicBlock::Create(context, "aligned", function_, exit_);
  auto *const fault = llvm::BasicBlock::Create(context, "unaligned", function_, exit_);
  probable_branch(builder_.CreateIsNull(builder_.CreateAnd(destination, 1)), aligned, fault);
  builder_.SetInsertPoint(fault);
  retire_run(*builder_.getInt32(address), remaining, count, builder_.getInt32(cycles));
  return_with_progress(builder_,
                       builder_.getInt32(static_cast<std::uint32_t>(Stop::misaligned_target)));
  builder_.SetInsertPoint(aligned);
  return destination;
}

void Lowering::guard_loop_bottom(unsigned index,
                                 std::uint32_t address,
                                 std::uint32_t length,
                                 llvm::BasicBlock *next,
                                 llvm::BasicBlock *scalar) {
  auto *const relative_bottom =
      builder_.CreateSub(read(loop_register(Register::lb0, index)), builder_.getInt32(address));
  auto *const outside_run = builder_.CreateICmpUGE(relative_bottom, builder_.getInt32(length));
  // Only an in-range bottom needs a counter check. An expired loop
  // can leave its bottom register pointing into this run.
  auto *const count =
      llvm::BasicBlock::Create(builder_.getContext(), "loop.count", function_, exit_);
  probable_branch(outside_run, next, count);
  builder_.SetInsertPoint(count);
  auto *const inactive = builder_.CreateIsNull(read(loop_register(Register::lc0, index)));
  builder_.CreateCondBr(inactive, next, scalar);
}

std::uint32_t Lowering::guarded_run(std::uint32_t address,
                                    std::span<const Instruction> decoded,
                                    llvm::BasicBlock *entry_override) {
  auto &context = builder_.getContext();
  auto *const guard = next_;
  auto *const scalar = llvm::BasicBlock::Create(context, "scalar", function_, exit_);
  auto *const grouped = llvm::BasicBlock::Create(context, "guarded.run", function_, exit_);

  next_ = scalar;
  std::array<llvm::BasicBlock *, maximum_guarded_run> scalar_entries{};
  auto *entry = scalar_entries.data();
  auto pc = address;
  const auto *const branch = std::get_if<ConditionalBranch>(&decoded.back().operation);
  const auto *const transfer = std::get_if<Branch>(&decoded.back().operation);
  const auto prefix = can_end_group(decoded.back()) ? decoded.first(decoded.size() - 1) : decoded;
  auto *first_entry = entry_override == nullptr ? guard : entry_override;
  for (const auto &op : decoded) {
    *entry++ = next_;
    instruction(pc, op, first_entry);
    first_entry = nullptr;
    pc += static_cast<std::uint32_t>(op.size_bytes);
  }

  builder_.SetInsertPoint(guard);
  auto *const budget = builder_.getInt64(decoded.size());
  auto *const remaining = builder_.CreateLoad(builder_.getInt64Ty(), remaining_);
  auto *const elapsed = builder_.CreateLoad(builder_.getInt64Ty(), elapsed_cycles_);
  auto *const final_cycle =
      builder_.CreateAdd(elapsed, builder_.getInt64(guard_cycle_bound(decoded)));
  auto *const deadline = builder_.CreateLoad(builder_.getInt64Ty(), timer_deadline_);
  auto *const within_cycles =
      builder_.CreateICmpULT(builder_.CreateSub(final_cycle, entry_cycles_), cycle_budget_);
  auto *safe = builder_.CreateICmpUGE(remaining, budget);
  safe = builder_.CreateAnd(safe, builder_.CreateICmpUGT(final_cycle, elapsed));
  safe = builder_.CreateAnd(safe, builder_.CreateICmpULT(final_cycle, deadline));
  safe = builder_.CreateAnd(safe, within_cycles);
  // Each grouped load checks its own RAM bounds and register view. On a
  // miss the scalar path retries that access, even with no RAM installed.
  if (std::ranges::any_of(decoded, [](const Instruction &op) {
        return op.memory_slots.has_value() || is_stack_transfer(op);
      })) {
    // A scalar stack or bundle transfer can poll unmasked interrupts.
    safe = builder_.CreateAnd(safe, builder_.CreateIsNull(unmasked_interrupts()));
  }
  const bool has_store = std::ranges::any_of(
      decoded, [](const Instruction &op) { return std::holds_alternative<Store>(op.operation); });
  const auto last_address = pc - static_cast<std::uint32_t>(decoded.back().size_bytes);
  auto *const loop_head = loop_target(last_address);
  const bool retires_loop_at_end =
      loop_head != nullptr || has_store || std::holds_alternative<DspMac>(decoded.back().operation);
  // Retire a decoded loop bottom once, after the run has completed.
  // Any preceding active bottom still requires scalar execution.
  const auto before_bottom = (retires_loop_at_end ? last_address : pc) - address;
  auto *const check_loops = llvm::BasicBlock::Create(context, "loop.check", function_, exit_);
  probable_branch(safe, check_loops, scalar);
  builder_.SetInsertPoint(check_loops);
  auto *const check_second = llvm::BasicBlock::Create(context, "loop.next", function_, exit_);
  guard_loop_bottom(0, address, before_bottom, check_second, scalar);
  builder_.SetInsertPoint(check_second);
  guard_loop_bottom(1, address, before_bottom, grouped, scalar);

  builder_.SetInsertPoint(grouped);
  accumulator_widths_.fill(accumulator_bits);
  auto current = address;
  std::uint32_t retired_cycles{};
  for (std::size_t index = 0; index < prefix.size(); ++index) {
    const auto &op = prefix[index];
    const auto *const read = std::get_if<Load>(&op.operation);
    const auto *const write = std::get_if<Store>(&op.operation);
    if (read != nullptr || write != nullptr || op.memory_slots || is_stack_transfer(op)) {
      auto *const fast = builder_.GetInsertBlock();
      auto *const retry = llvm::BasicBlock::Create(context, "ram.retry", function_, exit_);
      builder_.SetInsertPoint(retry);
      // The guard covered the whole run. Publish only the completed prefix
      // before the scalar access observes the PC and cycles or raises a fault.
      retire_run(*builder_.getInt32(current), remaining, index, builder_.getInt32(retired_cycles));
      builder_.CreateBr(scalar_entries[index]);
      builder_.SetInsertPoint(fast);
      if (op.memory_slots) {
        parallel(current, op, *op.memory_slots, retry, retired_cycles);
      } else if (read != nullptr) {
        load(*read, retry, retired_cycles);
      } else if (write != nullptr) {
        store(*write, retry);
      } else {
        stack_effects(op, retry, retired_cycles);
      }
    } else {
      effects(current, op);
    }
    retired_cycles += nominal_cycles(op);
    current += static_cast<std::uint32_t>(op.size_bytes);
  }
  auto *const destination =
      guarded_target(current, decoded.back(), remaining, prefix.size(), retired_cycles);
  auto *next_pc = retires_loop_at_end ? next_address(last_address, pc) : builder_.getInt32(pc);
  llvm::Value *elapsed_cycles = builder_.getInt32(retired_cycles);
  llvm::ConstantInt *target = nullptr;
  if (branch != nullptr) {
    const auto decision = decide_branch(current, *branch, next_pc);
    next_pc = decision.next_pc;
    elapsed_cycles = builder_.CreateAdd(elapsed_cycles, decision.cycles);
    target = decision.target;
  } else if (destination != nullptr) {
    if (transfer != nullptr && transfer->link) { write(Register::rets, next_pc); }
    target = llvm::dyn_cast<llvm::ConstantInt>(destination);
    next_pc = destination;
    elapsed_cycles =
        builder_.CreateAdd(elapsed_cycles, builder_.getInt32(nominal_cycles(decoded.back())));
  }
  retire_run(*next_pc, remaining, decoded.size(), elapsed_cycles);
  dispatch_group(*next_pc, pc, target, destination != nullptr, retires_loop_at_end, loop_head);
  return pc;
}

ReductionStream Lowering::reduction_stream(const Load &stream, llvm::BasicBlock *retry) {
  auto &context = builder_.getContext();
  auto *const mapped = llvm::BasicBlock::Create(context, "mac.aligned", function_, exit_);
  auto *const hit = llvm::BasicBlock::Create(context, "mac.mapped", function_, exit_);
  auto *const accepted = llvm::BasicBlock::Create(context, "mac.independent", function_, exit_);
  constexpr auto distance = reduction_span - reduction_word_bytes;
  const bool backward = stream.update == PointerUpdate::decrement;
  auto *const address = read(stream.address);
  auto *const within = backward ? builder_.CreateICmpUGE(address, builder_.getInt32(distance))
                                : builder_.CreateICmpULE(address, builder_.getInt32(~distance));
  auto *const aligned =
      builder_.CreateIsNull(builder_.CreateAnd(address, reduction_word_bytes - 1U));
  probable_branch(builder_.CreateAnd(within, aligned), mapped, retry);
  builder_.SetInsertPoint(mapped);
  auto *const low = backward ? builder_.CreateSub(address, builder_.getInt32(distance)) : address;
  auto *const position = ram_position(read_windows_, reduction_span, low, *hit);
  builder_.CreateBr(retry);
  builder_.SetInsertPoint(hit);

  // Reading ahead is safe only if architectural writes cannot change the stream.
  auto *const wide = builder_.getInt64Ty();
  auto *const bytes = builder_.CreatePtrToInt(position, wide);
  auto *const state = builder_.CreatePtrToInt(function_->getArg(0), wide);
  auto *const end = builder_.CreateAdd(bytes, builder_.getInt64(reduction_span));
  auto *const state_end = builder_.CreateAdd(state, builder_.getInt64(sizeof(State)));
  auto *const independent = builder_.CreateOr(builder_.CreateICmpUGE(bytes, state_end),
                                              builder_.CreateICmpULE(end, state));
  probable_branch(independent, accepted, retry);
  builder_.SetInsertPoint(accepted);
  auto *const span = builder_.getInt32(reduction_span);
  return {.position = position,
          .cursor =
              backward ? builder_.CreateSub(address, span) : builder_.CreateAdd(address, span)};
}

void Lowering::reduce_mac(const MacReduction &reduction, llvm::BasicBlock *retry) {
  auto *const word = builder_.getInt32Ty();
  auto *const wide = builder_.getInt64Ty();
  auto *const type = llvm::FixedVectorType::get(word, reduction_turns);
  auto *const wide_type = llvm::FixedVectorType::get(wide, reduction_turns);
  auto *const initial = builder_.CreateSExt(read_accumulator(reduction.index), wide);
  constexpr auto bound = std::uint64_t{1} << (accumulator_bits - 1U);
  constexpr auto maximum_delta = std::uint64_t{reduction_turns} << (word_bits - 2U);
  // A sum can be reassociated only when every intermediate MAC fits in the accumulator.
  constexpr auto safe_bound = bound - maximum_delta;
  auto *const biased = builder_.CreateAdd(initial, builder_.getInt64(safe_bound));
  auto *const within = builder_.CreateICmpULT(biased, builder_.getInt64(2U * safe_bound));
  auto *const resolve =
      llvm::BasicBlock::Create(builder_.getContext(), "mac.resolve", function_, exit_);
  probable_branch(within, resolve, retry);
  builder_.SetInsertPoint(resolve);

  const std::array bindings{reduction_stream(reduction.streams[0], retry),
                            reduction_stream(reduction.streams[1], retry)};
  auto *const half_shift =
      llvm::ConstantVector::getSplat(type->getElementCount(), builder_.getInt32(halfword_bits));
  std::array<llvm::Value *, 2> operands{};
  for (std::size_t i = 0; i < reduction.streams.size(); ++i) {
    const auto &stream = reduction.streams[i];
    auto *const loaded = builder_.CreateAlignedLoad(type, bindings[i].position, llvm::Align(1));
    llvm::Value *values = loaded;
    const bool backward = stream.update == PointerUpdate::decrement;
    const auto last = backward ? 0U : reduction_turns - 1U;
    write(stream.destination, builder_.CreateExtractElement(loaded, builder_.getInt32(last)));
    write(stream.address, bindings[i].cursor);
    if (stream.update != reduction.streams.front().update) {
      std::array<int, reduction_turns> reverse{};
      for (unsigned lane = 0; lane < reduction_turns; ++lane) {
        reverse[lane] = static_cast<int>(reduction_turns - 1U - lane);
      }
      values = builder_.CreateShuffleVector(values, reverse);
    }
    const bool high = i == 0 ? reduction.lane.left_high : reduction.lane.right_high;
    auto *const halves = high ? values : builder_.CreateShl(values, half_shift);
    operands[i] = builder_.CreateAShr(halves, half_shift);
  }
  auto *const products = builder_.CreateMul(operands[0], operands[1]);
  auto *const sum = builder_.CreateAddReduce(builder_.CreateSExt(products, wide_type));
  write_accumulator(reduction.index, builder_.CreateAdd(initial, sum));
  update_status(accumulator_0_overflow << (2U * reduction.index), builder_.getInt32(0));
}

llvm::Value *Lowering::turn_quota(LoopBudget budget,
                                  std::span<const Instruction> body,
                                  std::uint32_t cycles,
                                  std::uint32_t exit_extra_cycles) {
  const auto minimum = [&](llvm::Value *left, llvm::Value *right) {
    return builder_.CreateSelect(builder_.CreateICmpULT(left, right), left, right);
  };
  // Admit only complete turns strictly before either event horizon.
  auto *const clock_room = minimum(budget.cycles, budget.timer);
  auto *before_events = builder_.CreateSub(clock_room, builder_.getInt64(1));
  if (exit_extra_cycles != 0) {
    // At most the final admitted turn can take the more expensive exit.
    auto *const extra = builder_.getInt64(exit_extra_cycles);
    before_events = builder_.CreateSub(before_events, minimum(before_events, extra));
  }
  auto *const deadline_turns = builder_.CreateUDiv(before_events, builder_.getInt64(cycles));
  auto *const work_turns = builder_.CreateUDiv(budget.instructions, builder_.getInt64(body.size()));
  auto *const count_turns = builder_.CreateZExt(budget.turns, builder_.getInt64Ty());
  constexpr auto cycle_limit = std::numeric_limits<std::uint32_t>::max();
  auto *const capped =
      minimum(count_turns, builder_.getInt64((cycle_limit - exit_extra_cycles) / cycles));
  return builder_.CreateTrunc(minimum(minimum(deadline_turns, work_turns), capped),
                              builder_.getInt32Ty());
}

llvm::Value *Lowering::active_loop(const LoopEdge &edge, std::uint32_t next, llvm::Value *count) {
  const auto other = 1U - edge.index;
  auto *const same_top = builder_.CreateICmpEQ(read(loop_register(Register::lt0, edge.index)),
                                               builder_.getInt32(edge.top));
  auto *const same_bottom = builder_.CreateICmpEQ(read(loop_register(Register::lb0, edge.index)),
                                                  builder_.getInt32(edge.bottom));
  auto *const other_bottom = read(loop_register(Register::lb0, other));
  auto *const disjoint =
      builder_.CreateICmpUGE(builder_.CreateSub(other_bottom, builder_.getInt32(edge.top)),
                             builder_.getInt32(next - edge.top));
  auto *const other_inactive = builder_.CreateIsNull(read(loop_register(Register::lc0, other)));
  auto *const selected = builder_.CreateAnd(same_top, same_bottom);
  auto *const exclusive = builder_.CreateAnd(selected, builder_.CreateOr(disjoint, other_inactive));
  return builder_.CreateAnd(exclusive, builder_.CreateICmpUGT(count, builder_.getInt32(1)));
}

llvm::Value *Lowering::loop_ram_disjoint_from_state(llvm::Value *windows) {
  auto *const integer = builder_.getIntPtrTy(function_->getParent()->getDataLayout());
  auto *const state = builder_.CreatePtrToInt(function_->getArg(0), integer);
  auto *const padding = llvm::ConstantInt::get(integer, sizeof(State) - 1U);
  llvm::Value *disjoint = builder_.getTrue();
  for (std::size_t index = 0; index < RamWindows{}.size(); ++index) {
    const auto member = [&](std::size_t offset) {
      return builder_.CreateInBoundsGEP(
          builder_.getInt8Ty(), windows, builder_.getInt64(index * sizeof(RamWindow) + offset));
    };
    auto *const bytes =
        builder_.CreateLoad(builder_.getPtrTy(), member(offsetof(RamWindow, bytes)));
    auto *const length =
        builder_.CreateLoad(builder_.getInt32Ty(), member(offsetof(RamWindow, end_offsets)));
    auto *const base = builder_.CreatePtrToInt(bytes, integer);
    auto *const offset = builder_.CreateAdd(builder_.CreateSub(state, base), padding);
    auto *const span = builder_.CreateAdd(builder_.CreateZExtOrTrunc(length, integer), padding);
    auto *const separated =
        builder_.CreateOr(builder_.CreateIsNull(length), builder_.CreateICmpUGE(offset, span));
    disjoint = builder_.CreateAnd(disjoint, separated);
  }
  return disjoint;
}

llvm::BasicBlock *Lowering::loop_grant(std::uint32_t address,
                                       std::span<const Instruction> decoded) {
  const auto edge = std::ranges::find(loop_edges_, address, &LoopEdge::top);
  if (edge == loop_edges_.end() || edge->bottom < address) { return nullptr; }
  const auto body = loop_body(address, decoded, edge->bottom);
  if (body.empty()) { return nullptr; }
  const auto size = body.size();
  const auto next = edge->bottom + static_cast<std::uint32_t>(body.back().size_bytes);
  const auto *const branch = std::get_if<ConditionalBranch>(&body.back().operation);
  const auto cycle_bound = guard_cycle_bound(body);
  const auto turn_cycles =
      branch == nullptr ? cycle_bound
                        : cycle_bound - mispredicted_cycles + conditional_cycles(*branch, false);

  auto &context = builder_.getContext();
  const auto create = [&](const char *name) {
    return llvm::BasicBlock::Create(context, name, function_, exit_);
  };
  auto *const head = next_;
  auto *const slow = create("loop.exact");
  auto *const quota_block = create("loop.quota");
  auto *const native = create("loop.native");
  auto *const finished = create("loop.done");
  builder_.SetInsertPoint(head);
  auto *const remaining = builder_.CreateLoad(builder_.getInt64Ty(), remaining_);
  auto *const elapsed = builder_.CreateLoad(builder_.getInt64Ty(), elapsed_cycles_);
  auto *const consumed = builder_.CreateSub(elapsed, entry_cycles_);
  auto *const deadline = builder_.CreateLoad(builder_.getInt64Ty(), timer_deadline_);
  const auto counter = loop_register(Register::lc0, edge->index);
  auto *const lc = read(counter);
  auto *safe = active_loop(*edge, next, lc);
  safe = builder_.CreateAnd(safe, builder_.CreateIsNull(unmasked_interrupts()));
  safe = builder_.CreateAnd(safe, builder_.CreateICmpULT(consumed, cycle_budget_));
  safe = builder_.CreateAnd(safe, builder_.CreateICmpULT(elapsed, deadline));
  builder_.CreateCondBr(safe, quota_block, slow);

  builder_.SetInsertPoint(quota_block);
  const LoopBudget budget{.instructions = remaining,
                          .cycles = builder_.CreateSub(cycle_budget_, consumed),
                          .timer = builder_.CreateSub(deadline, elapsed),
                          .turns = lc};
  auto *const turns = turn_quota(budget, body, turn_cycles, cycle_bound - turn_cycles);
  const auto reduction = mac_reduction(body);
  auto *const scalar_quota = reduction ? create("loop.scalar.quota") : quota_block;
  const auto retire =
      [&](llvm::Value *completed, Progress prefix, llvm::Value *pc, bool exit_turn = false) {
        auto *const elapsed_turns = builder_.CreateMul(completed, builder_.getInt32(turn_cycles));
        advance_cycles(builder_.CreateAdd(
            elapsed_turns, builder_.getInt32(static_cast<std::uint32_t>(prefix.cycles))));
        auto *const retired = builder_.CreateAdd(
            builder_.CreateMul(builder_.CreateZExt(completed, builder_.getInt64Ty()),
                               builder_.getInt64(size)),
            builder_.getInt64(prefix.instructions));
        builder_.CreateStore(builder_.CreateSub(remaining, retired), remaining_);
        auto *const counter_turns =
            exit_turn ? builder_.CreateAdd(completed, builder_.getInt32(1)) : completed;
        write(counter, builder_.CreateSub(lc, counter_turns));
        builder_.CreateStore(pc, pc_);
      };
  if (reduction) {
    auto *const vector = create("loop.vector");
    builder_.CreateCondBr(
        builder_.CreateICmpUGE(turns, builder_.getInt32(reduction_turns)), vector, scalar_quota);
    builder_.SetInsertPoint(vector);
    reduce_mac(*reduction, scalar_quota);
    auto *const chunk = builder_.getInt32(reduction_turns);
    auto *const exhausted = builder_.CreateICmpEQ(lc, chunk);
    retire(chunk,
           {},
           builder_.CreateSelect(exhausted, builder_.getInt32(next), builder_.getInt32(address)));
    builder_.CreateCondBr(exhausted, resume_, head);
    builder_.SetInsertPoint(scalar_quota);
  }
  const auto reads_counter = std::ranges::any_of(body, reads_loop_cycle_counter);
  auto *const native_entry = reads_counter ? create("loop.counter.view") : scalar_quota;
  builder_.CreateCondBr(builder_.CreateICmpUGT(turns, builder_.getInt32(1)),
                        reads_counter ? native_entry : native,
                        slow);
  llvm::Value *cycle_low{};
  llvm::Value *cycle_high{};
  llvm::Value *counter_enabled{};
  if (reads_counter) {
    builder_.SetInsertPoint(native_entry);
    cycle_low = read(Register::cycles);
    cycle_high = builder_.CreateLoad(builder_.getInt32Ty(), cycles_high_);
    counter_enabled =
        builder_.CreateIsNotNull(builder_.CreateAnd(read(Register::syscfg), cycle_counter_enable));
    auto *const writes = builder_.CreateInBoundsGEP(
        builder_.getInt8Ty(), native_writes_, builder_.getInt64(offsetof(NativeWrites, windows)));
    // The projected counter stays local until retirement, so a native RAM
    // window must be disjoint from the architectural state during this grant.
    auto *const safe_windows = builder_.CreateAnd(loop_ram_disjoint_from_state(read_windows_),
                                                  loop_ram_disjoint_from_state(writes));
    probable_branch(safe_windows, native, slow);
  }
  builder_.SetInsertPoint(native);
  auto *const outstanding = builder_.CreatePHI(builder_.getInt32Ty(), 2, "loop.turns");
  outstanding->addIncoming(turns, native_entry);
  llvm::Value *elapsed_turns{};
  if (reads_counter) {
    elapsed_turns =
        builder_.CreateMul(builder_.CreateSub(turns, outstanding), builder_.getInt32(turn_cycles));
  }
  std::uint32_t pc = address;
  std::uint32_t prefix_cycles{};
  accumulator_widths_.fill(accumulator_bits);
  loop_ram_only_ = true;
  for (std::size_t index = 0; index < body.size(); ++index) {
    if (branch != nullptr && pc == edge->bottom) { break; }
    const auto &op = body[index];
    const auto *const rd = std::get_if<Load>(&op.operation);
    const auto *const wr = std::get_if<Store>(&op.operation);
    if (rd != nullptr || wr != nullptr || op.memory_slots) {
      auto *const fast = builder_.GetInsertBlock();
      auto *const retry = create("loop.memory.retry");
      builder_.SetInsertPoint(retry);
      // Publish the completed turns and the current prefix before the exact access.
      retire(builder_.CreateSub(turns, outstanding),
             {.instructions = index, .cycles = prefix_cycles},
             builder_.getInt32(pc));
      builder_.CreateBr(index == 0 ? slow : resume_);
      builder_.SetInsertPoint(fast);
      if (op.memory_slots) {
        parallel(pc, op, *op.memory_slots, retry, prefix_cycles);
      } else if (rd != nullptr) {
        load(*rd, retry, prefix_cycles);
      } else {
        store(*wr, retry);
      }
    } else if (reads_loop_cycle_counter(op)) {
      const auto &move = std::get<RegisterMove>(op.operation);
      if (move.source == Register::cycles) {
        auto *const elapsed = builder_.CreateAdd(elapsed_turns, builder_.getInt32(prefix_cycles));
        auto *const counted = builder_.CreateSelect(counter_enabled, elapsed, builder_.getInt32(0));
        auto *const low = builder_.CreateAdd(cycle_low, counted);
        auto *const carry = builder_.CreateICmpULT(low, cycle_low);
        auto *const high =
            builder_.CreateAdd(cycle_high, builder_.CreateZExt(carry, builder_.getInt32Ty()));
        write(Register::cycles2, high);
        write(move.destination, low);
      } else {
        write(move.destination, read(Register::cycles2));
      }
    } else {
      effects(pc, op);
    }
    prefix_cycles += nominal_cycles(op);
    pc += static_cast<std::uint32_t>(op.size_bytes);
  }
  loop_ram_only_ = false;
  if (branch != nullptr) {
    auto *const leave = create("loop.taken");
    auto *const repeat = create("loop.skipped");
    probable_branch(builder_.CreateNot(branch_taken(*branch)), repeat, leave);
    builder_.SetInsertPoint(leave);
    const auto target = edge->bottom + static_cast<std::uint32_t>(branch->displacement);
    retire(builder_.CreateSub(turns, outstanding),
           {.instructions = size, .cycles = prefix_cycles + conditional_cycles(*branch, true)},
           builder_.getInt32(target),
           true);
    builder_.CreateBr(resume_);
    builder_.SetInsertPoint(repeat);
  }
  auto *const tail = builder_.GetInsertBlock();
  auto *const left = builder_.CreateSub(outstanding, builder_.getInt32(1));
  outstanding->addIncoming(left, tail);
  builder_.CreateCondBr(builder_.CreateIsNotNull(left), native, finished);

  builder_.SetInsertPoint(finished);
  auto *const exhausted = builder_.CreateICmpEQ(turns, lc);
  retire(turns,
         {},
         builder_.CreateSelect(exhausted, builder_.getInt32(next), builder_.getInt32(address)));
  builder_.CreateCondBr(exhausted, resume_, slow);
  next_ = slow;
  return head;
}

void Lowering::instructions(std::uint32_t address, std::span<const Instruction> decoded) {
  // A known branch target can enter its own guard. Other interior entries use scalar code.
  std::unordered_set<std::uint32_t> guard_entries;
  auto pc = address;
  for (const auto &op : decoded) {
    if (const auto *loop = std::get_if<LoopSetup>(&op.operation)) {
      guard_entries.insert(pc + loop->top_offset);
      loop_edges_.push_back(
          {.bottom = pc + loop->bottom_offset, .top = pc + loop->top_offset, .index = loop->index});
    } else if (const auto *conditional = std::get_if<ConditionalBranch>(&op.operation)) {
      guard_entries.insert(pc + static_cast<std::uint32_t>(conditional->displacement));
    } else if (const auto *branch = std::get_if<Branch>(&op.operation)) {
      if (const auto *relative = std::get_if<std::int32_t>(&branch->target)) {
        guard_entries.insert(pc + static_cast<std::uint32_t>(*relative));
      }
    }
    pc += static_cast<std::uint32_t>(op.size_bytes);
  }
  // Longer guards amortize retirement in blocks with repeated DSP products.
  const auto products = std::ranges::count_if(decoded, [](const Instruction &op) {
    return !op.memory_slots && (std::holds_alternative<DspMac>(op.operation) ||
                                std::holds_alternative<DspMultiply>(op.operation));
  });
  const auto limit = products >= 2 ? maximum_guarded_run : standard_guarded_run;
  while (!decoded.empty()) {
    auto count = guarded_run_size(decoded, limit);
    pc = address;
    for (std::size_t i = 1; i < count; ++i) {
      if (loop_target(pc) != nullptr) {
        count = i;
        break;
      }
      pc += static_cast<std::uint32_t>(decoded[i - 1].size_bytes);
      if (guard_entries.contains(pc)) { count = i; }
    }
    auto *const entry = loop_grant(address, decoded);
    if (count >= 2) {
      address = guarded_run(address, decoded.first(count), entry);
      decoded = decoded.subspan(count);
    } else {
      const auto &op = decoded.front();
      instruction(address, op, entry);
      address += static_cast<std::uint32_t>(op.size_bytes);
      decoded = decoded.subspan(1);
    }
  }
}

void Lowering::next_span() {
  builder_.SetInsertPoint(next_);
  builder_.CreateBr(resume_);
  next_ = llvm::BasicBlock::Create(builder_.getContext(), "span", function_, exit_);
  loop_edges_.clear();
}

void Lowering::finish() {
  for (const auto &[dispatch, address] : static_edges_) {
    const auto target = targets_->findCaseValue(address);
    dispatch->addCase(address,
                      target == targets_->case_default() ? exit_ : target->getCaseSuccessor());
  }
  builder_.SetInsertPoint(next_);
  builder_.CreateBr(exit_);
  // The Core owns the caller's budget and observes it when the native block returns.
  // Promote the private progress values so only observable boundaries publish them.
  llvm::DominatorTree tree(*function_);
  llvm::PromoteMemToReg({remaining_, counter_cycle_anchor_, pc_, elapsed_cycles_}, tree);
}

std::unexpected<PreparationError> preparation_error(std::uint32_t address, std::string detail) {
  return std::unexpected(PreparationError{.address = address, .detail = std::move(detail)});
}

const char *decode_error(DecodeError error) noexcept {
  switch (error) {
    case DecodeError::truncated: return "truncated instruction";
    case DecodeError::invalid_encoding: return "invalid instruction encoding";
    case DecodeError::unsupported: return "unsupported instruction encoding";
  }
  return "instruction decode error";
}

struct HostCodeGenerator {
  llvm::orc::JITTargetMachineBuilder target;
  std::unique_ptr<llvm::TargetMachine> machine;
  llvm::DataLayout layout;
};

std::expected<HostCodeGenerator, std::string> make_host_code_generator() {
  static const bool initialized =
      !llvm::InitializeNativeTarget() && !llvm::InitializeNativeTargetAsmPrinter();
  if (!initialized) { return std::unexpected("LLVM native target unavailable"); }
  auto target = llvm::orc::JITTargetMachineBuilder::detectHost();
  if (!target) { return std::unexpected(llvm::toString(target.takeError())); }
  auto machine = target->createTargetMachine();
  if (!machine) { return std::unexpected(llvm::toString(machine.takeError())); }
  const auto layout = (*machine)->createDataLayout();
  return HostCodeGenerator{
      .target = std::move(*target), .machine = std::move(*machine), .layout = layout};
}

const std::expected<HostCodeGenerator, std::string> &host_code_generator() {
  thread_local const auto host = make_host_code_generator();
  return host;
}

void optimize_block(llvm::Module &module, llvm::TargetMachine &machine) {
  llvm::LoopAnalysisManager loops;
  llvm::FunctionAnalysisManager functions;
  llvm::CGSCCAnalysisManager components;
  llvm::ModuleAnalysisManager modules;
  llvm::PassBuilder builder(&machine);
  builder.registerModuleAnalyses(modules);
  builder.registerCGSCCAnalyses(components);
  builder.registerFunctionAnalyses(functions);
  builder.registerLoopAnalyses(loops);
  builder.crossRegisterProxies(loops, functions, components, modules);

  // Simplify the expanded instruction effects before native instruction selection.
  // Runtime calls can observe the state, so leave alias analysis conservative.
  llvm::FunctionPassManager passes;
  passes.addPass(llvm::EarlyCSEPass(true));
  passes.addPass(llvm::InstCombinePass());
  passes.addPass(llvm::DSEPass());
  passes.addPass(llvm::SimplifyCFGPass());
  for (auto &function : module) {
    if (!function.isDeclaration()) { passes.run(function, functions); }
  }
}

struct DecodedBlock {
  std::vector<std::uint64_t> starts;
  std::vector<Instruction> instructions;
};

std::expected<DecodedBlock, PreparationError> decode_block(std::uint32_t address,
                                                           std::span<const std::byte> bytes) {
  if (bytes.empty() || (address & 1U) != 0 ||
      bytes.size() > std::numeric_limits<std::uint32_t>::max() - address) {
    return preparation_error(address, "empty, unaligned or overflowing code range");
  }
  const auto halfwords = bytes.size() / halfword_bytes;
  DecodedBlock block{
      .starts = std::vector<std::uint64_t>((halfwords + starts_per_word - 1) / starts_per_word),
      .instructions = {}};
  auto pc = address;
  while (!bytes.empty()) {
    const auto decoded = decode(bytes);
    if (!decoded) { return preparation_error(pc, decode_error(decoded.error())); }
    const auto halfword = (pc - address) / halfword_bytes;
    block.starts[halfword / starts_per_word] |= std::uint64_t{1} << (halfword % starts_per_word);
    block.instructions.push_back(*decoded);
    bytes = bytes.subspan(decoded->size_bytes);
    pc += static_cast<std::uint32_t>(decoded->size_bytes);
  }
  return block;
}

std::expected<std::vector<DecodedBlock>, PreparationError>
decode_region(std::span<const CodeSpan> spans) {
  std::vector<DecodedBlock> decoded;
  decoded.reserve(spans.size());
  for (const auto span : spans) {
    auto block = decode_block(span.address, span.bytes);
    if (!block) { return std::unexpected(std::move(block.error())); }
    decoded.push_back(std::move(*block));
  }
  return decoded;
}

std::vector<std::vector<std::uint64_t>> take_entry_maps(std::span<DecodedBlock> decoded) {
  std::vector<std::vector<std::uint64_t>> maps;
  maps.reserve(decoded.size());
  for (auto &block : decoded) { maps.push_back(std::move(block.starts)); }
  return maps;
}

std::expected<std::unique_ptr<llvm::MemoryBuffer>, PreparationError>
compile_native(std::span<const CodeSpan> spans,
               std::span<const DecodedBlock> decoded,
               bool use_ram_page_table) {
  const auto address = spans.front().address;
  const auto &host = host_code_generator();
  if (!host) { return preparation_error(address, host.error()); }

  llvm::LLVMContext context;
  llvm::Module module("blackfin", context);
  module.setTargetTriple(host->target.getTargetTriple().str());
  module.setDataLayout(host->layout);
  Lowering lowering(module, address, use_ram_page_table);
  for (std::size_t first = 0; first < spans.size();) {
    auto end = first + 1U;
    while (end < spans.size() &&
           spans[end - 1U].address + spans[end - 1U].bytes.size() == spans[end].address) {
      ++end;
    }
    if (first != 0) { lowering.next_span(); }
    if (end == first + 1U) {
      lowering.instructions(spans[first].address, decoded[first].instructions);
    } else {
      // Lower a contiguous range in address order while keeping each span's
      // decoded entry map for native dispatch and validation by the caller.
      std::vector<Instruction> instructions;
      for (const auto &block : decoded.subspan(first, end - first)) {
        instructions.insert(
            instructions.end(), block.instructions.begin(), block.instructions.end());
      }
      lowering.instructions(spans[first].address, instructions);
    }
    first = end;
  }
  lowering.finish();
  optimize_block(module, *host->machine);

  std::string diagnostic;
  llvm::raw_string_ostream diagnostics(diagnostic);
  if (llvm::verifyModule(module, &diagnostics)) { return preparation_error(address, diagnostic); }

  auto object = llvm::orc::SimpleCompiler(*host->machine)(module);
  if (!object) { return preparation_error(address, llvm::toString(object.takeError())); }
  return std::move(*object);
}

void retain_object(const llvm::MemoryBuffer &object, std::vector<std::byte> *object_bytes) {
  if (object_bytes == nullptr) { return; }
  const auto contents = std::as_bytes(std::span(object.getBufferStart(), object.getBufferSize()));
  object_bytes->assign(contents.begin(), contents.end());
}

std::unique_ptr<llvm::MemoryBuffer> copy_object(std::span<const std::byte> object) {
  const llvm::StringRef data(reinterpret_cast<const char *>(object.data()), object.size());
  return llvm::MemoryBuffer::getMemBufferCopy(data);
}

}

struct PreparedBlock::Implementation {
  std::shared_ptr<llvm::orc::LLJIT> loader;
  std::uint32_t first;
  std::vector<std::uint64_t> instruction_starts;
  std::uint64_t native_size;

  [[nodiscard]] bool is_instruction_start(std::uint32_t address) const noexcept {
    const auto bytes = address - first;
    const auto halfword = bytes / halfword_bytes;
    const auto word = halfword / starts_per_word;
    return bytes % halfword_bytes == 0 && word < instruction_starts.size() &&
           ((instruction_starts[word] >> (halfword % starts_per_word)) & 1U) != 0;
  }
};

PreparedBlock::PreparedBlock(std::unique_ptr<Implementation> implementation,
                             NativeEntry entry) noexcept
    : implementation_(std::move(implementation)), entry_(entry) {}

PreparedBlock::PreparedBlock(PreparedBlock &&) noexcept = default;
PreparedBlock &PreparedBlock::operator=(PreparedBlock &&) noexcept = default;
PreparedBlock::~PreparedBlock() = default;

std::expected<PreparedBlock, PreparationError>
PreparedBlock::prepare(std::uint32_t address,
                       std::span<const std::byte> bytes,
                       bool use_ram_page_table,
                       std::vector<std::byte> *object_bytes) {
  auto decoded = decode_block(address, bytes);
  if (!decoded) { return std::unexpected(std::move(decoded.error())); }
  const std::array spans{CodeSpan{.address = address, .bytes = bytes}};
  auto object = compile_native(spans, std::span(&*decoded, 1), use_ram_page_table);
  if (!object) { return std::unexpected(std::move(object.error())); }
  retain_object(**object, object_bytes);
  return link(address, std::move(decoded->starts), std::move(*object));
}

std::expected<PreparedBlock, PreparationError>
PreparedBlock::load(CodeSpan code, std::span<const std::byte> object) {
  auto decoded = decode_block(code.address, code.bytes);
  if (!decoded) { return std::unexpected(std::move(decoded.error())); }
  return link(code.address, std::move(decoded->starts), copy_object(object));
}

std::expected<std::vector<PreparedBlock>, PreparationError>
PreparedBlock::prepare_region(std::span<const CodeSpan> spans,
                              bool use_ram_page_table,
                              std::vector<std::byte> *object_bytes) {
  auto decoded = decode_region(spans);
  if (!decoded) { return std::unexpected(std::move(decoded.error())); }
  auto object = compile_native(spans, *decoded, use_ram_page_table);
  if (!object) { return std::unexpected(std::move(object.error())); }
  retain_object(**object, object_bytes);
  return link_region(spans, take_entry_maps(*decoded), std::move(*object));
}

std::expected<std::vector<PreparedBlock>, PreparationError>
PreparedBlock::load_region(std::span<const CodeSpan> spans, std::span<const std::byte> object) {
  auto decoded = decode_region(spans);
  if (!decoded) { return std::unexpected(std::move(decoded.error())); }
  return link_region(spans, take_entry_maps(*decoded), copy_object(object));
}

std::expected<std::vector<PreparedBlock>, PreparationError>
PreparedBlock::link_region(std::span<const CodeSpan> spans,
                           std::vector<std::vector<std::uint64_t>> instruction_starts,
                           std::unique_ptr<llvm::MemoryBuffer> object) {
  auto first =
      link(spans.front().address, std::move(instruction_starts.front()), std::move(object));
  if (!first) { return std::unexpected(std::move(first.error())); }
  std::vector<PreparedBlock> blocks;
  blocks.reserve(spans.size());
  blocks.push_back(std::move(*first));
  const auto &head = blocks.front();
  for (std::size_t index = 1; index < spans.size(); ++index) {
    auto implementation = std::make_unique<Implementation>(
        Implementation{.loader = head.implementation_->loader,
                       .first = spans[index].address,
                       .instruction_starts = std::move(instruction_starts[index]),
                       .native_size = 0});
    blocks.push_back(PreparedBlock(std::move(implementation), head.entry_));
  }
  return blocks;
}

const std::expected<std::string, std::string> &PreparedBlock::artifact_target() {
  static thread_local const auto descriptor = [] -> std::expected<std::string, std::string> {
    const auto &host = host_code_generator();
    if (!host) { return std::unexpected(host.error()); }
    const auto &target = host->target;
    auto features = target.getFeatures().getFeatures();
    std::ranges::sort(features);
    auto text = std::string(LLVM_VERSION_STRING) + '\n' + target.getTargetTriple().str() + '\n' +
                target.getCPU() + '\n' + host->layout.getStringRepresentation();
    for (const auto &feature : features) { text += '\n' + feature; }
    return text;
  }();
  return descriptor;
}

std::expected<PreparedBlock, PreparationError>
PreparedBlock::link(std::uint32_t address,
                    std::vector<std::uint64_t> instruction_starts,
                    std::unique_ptr<llvm::MemoryBuffer> object) {
  const auto &host = host_code_generator();
  if (!host) { return preparation_error(address, host.error()); }
  const auto native_size = object->getBufferSize();
  // The loader only receives object files. Use an IR compiler that creates a
  // target machine lazily, so the loader needs no additional target machine.
  auto loader =
      llvm::orc::LLJITBuilder()
          .setJITTargetMachineBuilder(host->target)
          .setDataLayout(host->layout)
          .setCompileFunctionCreator(
              [](llvm::orc::JITTargetMachineBuilder target)
                  -> llvm::Expected<std::unique_ptr<llvm::orc::IRCompileLayer::IRCompiler>> {
                return std::make_unique<llvm::orc::ConcurrentIRCompiler>(std::move(target));
              })
          .create();
  if (!loader) { return preparation_error(address, llvm::toString(loader.takeError())); }
  if (auto error = (*loader)->addObjectFile(std::move(object))) {
    return preparation_error(address, llvm::toString(std::move(error)));
  }
  auto entry = (*loader)->lookup(entry_symbol);
  if (!entry) { return preparation_error(address, llvm::toString(entry.takeError())); }
  return PreparedBlock(std::make_unique<Implementation>(
                           Implementation{.loader = std::move(*loader),
                                          .first = address,
                                          .instruction_starts = std::move(instruction_starts),
                                          .native_size = native_size}),
                       entry->toPtr<NativeEntry>());
}

Stop PreparedBlock::run(State &state, const Bus &bus) const noexcept {
  if (!implementation_ || state.registers.pc != implementation_->first) {
    return Stop::wrong_entry;
  }
  auto remaining = std::numeric_limits<std::uint64_t>::max();
  NativeExecution execution(state, bus);
  return run_entered(execution, remaining, 0, std::numeric_limits<std::uint64_t>::max());
}

std::uint64_t PreparedBlock::native_size() const noexcept {
  return implementation_->native_size;
}

bool PreparedBlock::accepts_entry(std::uint32_t address) const noexcept {
  return implementation_->is_instruction_start(address);
}

}

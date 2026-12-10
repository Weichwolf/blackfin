// SPDX-License-Identifier: GPL-3.0-only
#include "blackfin/execution.hpp"

#include "blackfin/decode.hpp"
#include "runtime.hpp"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <llvm/ExecutionEngine/Orc/CompileUtils.h>
#include <llvm/ExecutionEngine/Orc/JITTargetMachineBuilder.h>
#include <llvm/ExecutionEngine/Orc/LLJIT.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Value.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Support/Error.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <variant>

namespace blackfin {
namespace {

constexpr auto low_mask = 0x0000ffffU;
constexpr auto astat_mask = 0x030f316fU;
constexpr auto entry_symbol = "blackfin_block";
using Dispatch = decltype(&Runtime::dispatch);
using NativeEntry = std::uint32_t (*)(std::uint32_t *, std::uint32_t *, Runtime *, Dispatch);

std::uint32_t sign_extend(std::uint16_t immediate) noexcept {
  return static_cast<std::uint32_t>(
      static_cast<std::int32_t>(std::bit_cast<std::int16_t>(immediate)));
}

Register loop_register(Register first, unsigned index) noexcept {
  return static_cast<Register>(static_cast<unsigned>(first) + index);
}

class Lowering {
public:
  explicit Lowering(llvm::Module &module);
  void instruction(std::uint32_t address, const Instruction &decoded);
  void finish();

private:
  llvm::Value *location(Register reg);
  llvm::Value *read(Register reg);
  void load(const ImmediateLoad &operation);
  void logical(const LogicalImmediate &operation);
  void store(const Store &operation);
  void store_at(llvm::Value *address, llvm::Value *value, StorePart part);
  void push(const StackPush &operation);
  void interrupt_control(const InterruptControl &operation);
  void setup_loop(std::uint32_t address, const LoopSetup &operation);
  llvm::Value *next_address(std::uint32_t address, std::uint32_t sequential);
  llvm::Value *branch_target(std::uint32_t address, const Branch &operation);
  bool effects(std::uint32_t address, const Instruction &decoded);
  void runtime_call(RuntimeOperation operation,
                    llvm::Value *address = nullptr,
                    llvm::Value *value = nullptr);
  llvm::BasicBlock *fault_block(llvm::Value *condition);
  void fail_if(llvm::Value *condition, Stop stop);

  llvm::IRBuilder<> builder_;
  llvm::FunctionType *dispatch_type_;
  llvm::Function *function_;
  llvm::Value *registers_;
  llvm::Value *pc_;
  llvm::Value *runtime_;
  llvm::Value *dispatch_;
  llvm::BasicBlock *resume_;
  llvm::BasicBlock *exit_;
  llvm::BasicBlock *next_;
  llvm::SwitchInst *targets_;
};

Lowering::Lowering(llvm::Module &module) : builder_(module.getContext()) {
  auto *const pointer = builder_.getPtrTy();
  auto *const word = builder_.getInt32Ty();
  dispatch_type_ = llvm::FunctionType::get(word, {pointer, word, word, word}, false);
  auto *const entry_type =
      llvm::FunctionType::get(word, {pointer, pointer, pointer, pointer}, false);
  function_ =
      llvm::Function::Create(entry_type, llvm::Function::ExternalLinkage, entry_symbol, module);
  registers_ = function_->getArg(0);
  pc_ = function_->getArg(1);
  runtime_ = function_->getArg(2);
  dispatch_ = function_->getArg(3);
  const auto new_block = [&module, this](const char *name) {
    return llvm::BasicBlock::Create(module.getContext(), name, function_);
  };
  auto *const entry = new_block("entry");
  resume_ = new_block("resume");
  next_ = new_block("guest");
  exit_ = new_block("exit");
  builder_.SetInsertPoint(entry);
  builder_.CreateBr(next_);
  builder_.SetInsertPoint(resume_);
  targets_ = builder_.CreateSwitch(builder_.CreateLoad(word, pc_), exit_);
  builder_.SetInsertPoint(exit_);
  builder_.CreateRet(builder_.getInt32(static_cast<std::uint32_t>(Stop::completed)));
}

llvm::Value *Lowering::location(Register reg) {
  return builder_.CreateInBoundsGEP(
      builder_.getInt32Ty(), registers_, builder_.getInt32(static_cast<std::uint32_t>(reg)));
}

llvm::Value *Lowering::read(Register reg) {
  return builder_.CreateLoad(builder_.getInt32Ty(), location(reg));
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
  auto *const operand = read(operation.destination);
  const bool bit_set = operation.operation == LogicalOperation::set_bit;
  auto *const result = bit_set ? builder_.CreateOr(operand, 1U << operation.immediate)
                               : builder_.CreateShl(operand, operation.immediate);
  constexpr auto zero_flag = 1U;
  constexpr auto negative_flag = 2U;
  constexpr auto overflow_flags = (1U << 24U) | (1U << 3U);
  constexpr auto carry_flags = (1U << 12U) | (1U << 2U);
  const auto cleared = zero_flag | negative_flag | overflow_flags | (bit_set ? carry_flags : 0U);
  auto *const negative = builder_.CreateAnd(builder_.CreateLShr(result, 30U), negative_flag);
  auto *const zero = builder_.CreateZExt(builder_.CreateIsNull(result), builder_.getInt32Ty());
  auto *const saved = builder_.CreateAnd(read(Register::astat), ~cleared);
  builder_.CreateStore(builder_.CreateOr(saved, builder_.CreateOr(negative, zero)),
                       location(Register::astat));
  builder_.CreateStore(result, location(operation.destination));
}

llvm::BasicBlock *Lowering::fault_block(llvm::Value *condition) {
  auto *const failure = llvm::BasicBlock::Create(builder_.getContext(), "fault", function_);
  auto *const continuation = llvm::BasicBlock::Create(builder_.getContext(), "continue", function_);
  builder_.CreateCondBr(condition, failure, continuation);
  builder_.SetInsertPoint(continuation);
  return failure;
}

void Lowering::fail_if(llvm::Value *condition, Stop stop) {
  llvm::IRBuilder<> failure(fault_block(condition));
  failure.CreateRet(failure.getInt32(static_cast<std::uint32_t>(stop)));
}

void Lowering::runtime_call(RuntimeOperation operation, llvm::Value *address, llvm::Value *value) {
  auto *const result =
      builder_.CreateCall(dispatch_type_,
                          dispatch_,
                          {runtime_,
                           builder_.getInt32(static_cast<std::uint32_t>(operation)),
                           address == nullptr ? builder_.getInt32(0) : address,
                           value == nullptr ? builder_.getInt32(0) : value});
  llvm::IRBuilder<> failure(fault_block(builder_.CreateIsNotNull(result)));
  failure.CreateRet(result);
}

void Lowering::store_at(llvm::Value *address, llvm::Value *value, StorePart part) {
  const bool word = part == StorePart::word;
  const auto alignment_mask = word ? 3U : 1U;
  fail_if(builder_.CreateICmpNE(builder_.CreateAnd(address, alignment_mask), builder_.getInt32(0)),
          Stop::misaligned_store);
  if (part == StorePart::high_half) { value = builder_.CreateLShr(value, 16U); }
  if (!word) { value = builder_.CreateAnd(value, low_mask); }
  runtime_call(
      word ? RuntimeOperation::write_word : RuntimeOperation::write_halfword, address, value);
}

void Lowering::store(const Store &operation) {
  auto *const address = read(operation.address);
  const bool word = operation.part == StorePart::word;
  store_at(address, read(operation.source), operation.part);
  if (operation.update == PointerUpdate::none) { return; }
  const auto step = word ? 4U : 2U;
  const auto displacement = operation.update == PointerUpdate::increment ? step : 0U - step;
  builder_.CreateStore(builder_.CreateAdd(address, builder_.getInt32(displacement)),
                       location(operation.address));
}

void Lowering::push(const StackPush &operation) {
  if (operation.source >= Register::usp) { runtime_call(RuntimeOperation::require_supervisor); }
  auto *const destination = builder_.CreateSub(read(Register::sp), builder_.getInt32(4));
  store_at(destination, read(operation.source), StorePart::word);
  builder_.CreateStore(destination, location(Register::sp));
  if (operation.source == Register::reti) { runtime_call(RuntimeOperation::unmask_after_push); }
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
  llvm::Value *repeats = builder_.getFalse();
  llvm::Value *next = builder_.getInt32(sequential);
  // Loop 1 has priority. If it completes on this instruction, loop 0 can
  // also decrement and redirect control when both loops share a bottom.
  for (const unsigned index : {1U, 0U}) {
    auto *counter = location(loop_register(Register::lc0, index));
    auto *count = builder_.CreateLoad(builder_.getInt32Ty(), counter);
    auto *bottom = read(loop_register(Register::lb0, index));
    auto *at_bottom = builder_.CreateICmpEQ(bottom, builder_.getInt32(address));
    auto *enabled = builder_.CreateAnd(at_bottom, builder_.CreateNot(repeats));
    auto *active = builder_.CreateAnd(enabled, builder_.CreateICmpNE(count, builder_.getInt32(0)));
    auto *decremented =
        builder_.CreateSub(count, builder_.CreateZExt(active, builder_.getInt32Ty()));
    builder_.CreateStore(decremented, counter);
    repeats = builder_.CreateAnd(active, builder_.CreateICmpNE(decremented, builder_.getInt32(0)));
    next = builder_.CreateSelect(repeats, read(loop_register(Register::lt0, index)), next);
  }
  return next;
}

llvm::Value *Lowering::branch_target(std::uint32_t address, const Branch &operation) {
  if (const auto *displacement = std::get_if<std::int32_t>(&operation.target)) {
    return builder_.getInt32(address + static_cast<std::uint32_t>(*displacement));
  }
  return read(std::get<Register>(operation.target));
}

bool Lowering::effects(std::uint32_t address, const Instruction &decoded) {
  const auto &operation = decoded.operation;
  if (const auto *immediate = std::get_if<ImmediateLoad>(&operation)) {
    load(*immediate);
  } else if (const auto *move = std::get_if<RegisterMove>(&operation)) {
    if (move->source >= Register::usp || move->destination >= Register::usp) {
      runtime_call(RuntimeOperation::require_supervisor);
    }
    auto *value = read(move->source);
    if (move->destination == Register::lt0 || move->destination == Register::lt1) {
      value = builder_.CreateAnd(value, ~1U);
    }
    if (move->destination == Register::astat) { value = builder_.CreateAnd(value, astat_mask); }
    builder_.CreateStore(value, location(move->destination));
    return move->destination == Register::syscfg;
  } else if (const auto *add = std::get_if<PointerAdd>(&operation)) {
    auto *const displacement = builder_.getInt32(static_cast<std::uint32_t>(add->displacement));
    builder_.CreateStore(builder_.CreateAdd(read(add->destination), displacement),
                         location(add->destination));
  } else if (const auto *transfer = std::get_if<Store>(&operation)) {
    store(*transfer);
    return true;
  } else if (const auto *loop = std::get_if<LoopSetup>(&operation)) {
    setup_loop(address, *loop);
  } else if (const auto *logic = std::get_if<LogicalImmediate>(&operation)) {
    logical(*logic);
  } else if (const auto *stack = std::get_if<StackPush>(&operation)) {
    push(*stack);
    return true;
  } else if (const auto *interrupt = std::get_if<InterruptControl>(&operation)) {
    interrupt_control(*interrupt);
    return true;
  } else if (const auto *control = std::get_if<Control>(&operation)) {
    if (*control == Control::core_sync) {
      runtime_call(RuntimeOperation::core_sync);
      return true;
    }
    if (*control == Control::return_interrupt) {
      runtime_call(RuntimeOperation::return_interrupt);
      return true;
    }
  }
  return false;
}

void Lowering::instruction(std::uint32_t address, const Instruction &decoded) {
  targets_->addCase(builder_.getInt32(address), next_);
  builder_.SetInsertPoint(next_);
  next_ = llvm::BasicBlock::Create(builder_.getContext(), "guest", function_, exit_);

  const auto sequential = address + static_cast<std::uint32_t>(decoded.size_bytes);
  const auto *branch = std::get_if<Branch>(&decoded.operation);
  const auto *control = std::get_if<Control>(&decoded.operation);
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

  const bool check_interrupts = effects(address, decoded);
  auto *fallthrough = next_address(address, sequential);
  if (branch != nullptr && branch->link) {
    builder_.CreateStore(fallthrough, location(Register::rets));
  }
  auto *next_pc = target == nullptr ? fallthrough : target;
  builder_.CreateStore(next_pc, pc_);
  if (check_interrupts) {
    runtime_call(RuntimeOperation::service_interrupts);
    next_pc = builder_.CreateLoad(builder_.getInt32Ty(), pc_);
  }
  if (target != nullptr) {
    builder_.CreateBr(resume_);
    return;
  }
  builder_.CreateCondBr(
      builder_.CreateICmpEQ(next_pc, builder_.getInt32(sequential)), next_, resume_);
}

void Lowering::finish() {
  builder_.SetInsertPoint(next_);
  builder_.CreateBr(exit_);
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

}

struct PreparedBlock::Implementation {
  std::unique_ptr<llvm::orc::LLJIT> loader;
  NativeEntry entry;
  std::uint32_t address;
};

PreparedBlock::PreparedBlock(std::unique_ptr<Implementation> implementation) noexcept
    : implementation_(std::move(implementation)) {}

PreparedBlock::PreparedBlock(PreparedBlock &&) noexcept = default;
PreparedBlock &PreparedBlock::operator=(PreparedBlock &&) noexcept = default;
PreparedBlock::~PreparedBlock() = default;

std::expected<PreparedBlock, PreparationError>
PreparedBlock::prepare(std::uint32_t address, std::span<const std::byte> bytes) {
  if (bytes.empty() || (address & 1U) != 0 ||
      bytes.size() > std::numeric_limits<std::uint32_t>::max() - address) {
    return preparation_error(address, "empty, unaligned or overflowing code range");
  }
  static const bool initialized =
      !llvm::InitializeNativeTarget() && !llvm::InitializeNativeTargetAsmPrinter();
  if (!initialized) { return preparation_error(address, "LLVM native target unavailable"); }

  auto host = llvm::orc::JITTargetMachineBuilder::detectHost();
  if (!host) { return preparation_error(address, llvm::toString(host.takeError())); }
  auto machine = host->createTargetMachine();
  if (!machine) { return preparation_error(address, llvm::toString(machine.takeError())); }

  llvm::LLVMContext context;
  llvm::Module module("blackfin", context);
  module.setTargetTriple(host->getTargetTriple().str());
  module.setDataLayout((*machine)->createDataLayout());
  Lowering lowering(module);
  auto pc = address;
  while (!bytes.empty()) {
    const auto decoded = decode(bytes);
    if (!decoded) { return preparation_error(pc, decode_error(decoded.error())); }
    lowering.instruction(pc, *decoded);
    bytes = bytes.subspan(decoded->size_bytes);
    pc += static_cast<std::uint32_t>(decoded->size_bytes);
  }
  lowering.finish();

  std::string diagnostic;
  llvm::raw_string_ostream diagnostics(diagnostic);
  if (llvm::verifyModule(module, &diagnostics)) { return preparation_error(address, diagnostic); }

  auto object = llvm::orc::SimpleCompiler(**machine)(module);
  if (!object) { return preparation_error(address, llvm::toString(object.takeError())); }
  auto loader = llvm::orc::LLJITBuilder().setJITTargetMachineBuilder(std::move(*host)).create();
  if (!loader) { return preparation_error(address, llvm::toString(loader.takeError())); }
  if (auto error = (*loader)->addObjectFile(std::move(*object))) {
    return preparation_error(address, llvm::toString(std::move(error)));
  }
  auto entry = (*loader)->lookup(entry_symbol);
  if (!entry) { return preparation_error(address, llvm::toString(entry.takeError())); }
  return PreparedBlock(std::make_unique<Implementation>(Implementation{
      .loader = std::move(*loader), .entry = entry->toPtr<NativeEntry>(), .address = address}));
}

Stop PreparedBlock::run(State &state, const Bus &bus) const noexcept {
  if (!implementation_ || state.pc != implementation_->address) { return Stop::wrong_entry; }
  const auto pending = service_interrupts(state);
  if (pending != Stop::completed || state.pc != implementation_->address) { return pending; }
  Runtime runtime{.state = state, .bus = bus};
  return static_cast<Stop>(
      implementation_->entry(state.registers.data(), &state.pc, &runtime, &Runtime::dispatch));
}

}

// SPDX-License-Identifier: GPL-3.0-only
#include "blackfin/execution.hpp"

#include "blackfin/decode.hpp"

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
constexpr auto entry_symbol = "blackfin_block";
using Dispatch = std::uint32_t (*)(const Bus *, std::uint32_t, std::uint32_t, std::uint32_t);
using NativeEntry = std::uint32_t (*)(std::uint32_t *, std::uint32_t *, const Bus *, Dispatch);

std::uint32_t dispatch(const Bus *bus,
                       std::uint32_t operation,
                       std::uint32_t address,
                       std::uint32_t value) noexcept {
  return bus->access != nullptr &&
                 bus->access(bus->context, static_cast<BusOperation>(operation), address, value)
             ? 1U
             : 0U;
}

std::uint32_t sign_extend(std::uint16_t immediate) noexcept {
  return static_cast<std::uint32_t>(
      static_cast<std::int32_t>(std::bit_cast<std::int16_t>(immediate)));
}

class Lowering {
public:
  explicit Lowering(llvm::Module &module);
  [[nodiscard]] bool instruction(const Instruction &decoded);
  void finish(std::uint32_t next_address);
  void commit_pc(std::uint32_t address);

private:
  llvm::Value *location(Register reg);
  llvm::Value *read(Register reg);
  void load(const ImmediateLoad &operation);
  void store(const Store &operation);
  void bus_call(BusOperation operation, llvm::Value *address, llvm::Value *value);
  void fail_if(llvm::Value *condition, Stop stop);

  llvm::IRBuilder<> builder_;
  llvm::FunctionType *dispatch_type_;
  llvm::Function *function_;
  llvm::Value *registers_;
  llvm::Value *pc_;
  llvm::Value *bus_;
  llvm::Value *dispatch_;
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
  bus_ = function_->getArg(2);
  dispatch_ = function_->getArg(3);
  builder_.SetInsertPoint(llvm::BasicBlock::Create(module.getContext(), "entry", function_));
}

llvm::Value *Lowering::location(Register reg) {
  return builder_.CreateInBoundsGEP(
      builder_.getInt32Ty(), registers_, builder_.getInt32(static_cast<std::uint32_t>(reg)));
}

llvm::Value *Lowering::read(Register reg) {
  return builder_.CreateLoad(builder_.getInt32Ty(), location(reg));
}

void Lowering::commit_pc(std::uint32_t address) {
  builder_.CreateStore(builder_.getInt32(address), pc_);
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

void Lowering::fail_if(llvm::Value *condition, Stop stop) {
  auto *const failure = llvm::BasicBlock::Create(builder_.getContext(), "fault", function_);
  auto *const continuation = llvm::BasicBlock::Create(builder_.getContext(), "continue", function_);
  builder_.CreateCondBr(condition, failure, continuation);
  builder_.SetInsertPoint(failure);
  builder_.CreateRet(builder_.getInt32(static_cast<std::uint32_t>(stop)));
  builder_.SetInsertPoint(continuation);
}

void Lowering::bus_call(BusOperation operation, llvm::Value *address, llvm::Value *value) {
  auto *const result = builder_.CreateCall(
      dispatch_type_,
      dispatch_,
      {bus_, builder_.getInt32(static_cast<std::uint32_t>(operation)), address, value});
  fail_if(builder_.CreateICmpEQ(result, builder_.getInt32(0)), Stop::bus_fault);
}

void Lowering::store(const Store &operation) {
  auto *const address = read(operation.address);
  auto *value = read(operation.source);
  const bool word = operation.part == StorePart::word;
  const auto alignment_mask = word ? 3U : 1U;
  fail_if(builder_.CreateICmpNE(builder_.CreateAnd(address, alignment_mask), builder_.getInt32(0)),
          Stop::misaligned_store);
  if (operation.part == StorePart::high_half) { value = builder_.CreateLShr(value, 16U); }
  if (!word) { value = builder_.CreateAnd(value, low_mask); }
  bus_call(word ? BusOperation::write_word : BusOperation::write_halfword, address, value);
}

bool Lowering::instruction(const Instruction &decoded) {
  const auto &operation = decoded.operation;
  if (const auto *immediate = std::get_if<ImmediateLoad>(&operation)) {
    load(*immediate);
  } else if (const auto *move = std::get_if<RegisterMove>(&operation)) {
    builder_.CreateStore(read(move->source), location(move->destination));
  } else if (const auto *add = std::get_if<PointerAdd>(&operation)) {
    auto *const displacement = builder_.getInt32(static_cast<std::uint32_t>(add->displacement));
    builder_.CreateStore(builder_.CreateAdd(read(add->destination), displacement),
                         location(add->destination));
  } else if (const auto *transfer = std::get_if<Store>(&operation)) {
    store(*transfer);
  } else {
    switch (std::get<Control>(operation)) {
      case Control::core_sync:
        bus_call(BusOperation::core_sync, builder_.getInt32(0), builder_.getInt32(0));
        break;
      case Control::nop: break;
      case Control::return_subroutine: return false;
    }
  }
  return true;
}

void Lowering::finish(std::uint32_t next_address) {
  commit_pc(next_address);
  builder_.CreateRet(builder_.getInt32(static_cast<std::uint32_t>(Stop::completed)));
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
    lowering.commit_pc(pc);
    if (!lowering.instruction(*decoded)) {
      return preparation_error(pc, "control flow is outside the linear block contract");
    }
    bytes = bytes.subspan(decoded->size_bytes);
    pc += static_cast<std::uint32_t>(decoded->size_bytes);
  }
  lowering.finish(pc);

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
  return static_cast<Stop>(
      implementation_->entry(state.registers.data(), &state.pc, &bus, dispatch));
}

}

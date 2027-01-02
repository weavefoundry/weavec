//===- GuardChanges.cpp - Changes of owners no rule follows --------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0062, the pass's part: what the checker's marks (SafeChanges.cpp) stand
// for. On what a call calls or releases: the types that the function borrows
// are in the thread's words while the call runs, where the runtime looks at
// each typed release. On a pointer that is read out of an owner's place: a
// mark of its block (RFC 0058). After a call that released a place's block:
// null in the place.
//
//===----------------------------------------------------------------------===//

#include "GuardPassImpl.h"

#include "llvm/IR/DebugInfoMetadata.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/InstrTypes.h"
#include "llvm/IR/Module.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/Format.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"
#include "llvm/Transforms/Utils/Local.h"
#include "llvm/Transforms/Utils/ModuleUtils.h"

#include <utility>
#include <vector>

// `-mllvm -weavec-print-held`: one line on standard error for each call that
// types are held for (the call's place, what it calls, the types), to find
// what keeps a program's blocks from reuse; not a user's switch.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static llvm::cl::opt<bool> printHeld("weavec-print-held", llvm::cl::init(false),
                                     llvm::cl::Hidden);

namespace weavec::frontend::guard {

llvm::Value *heldWord(ModuleContext &module, llvm::IRBuilder<> &builder,
                      unsigned field) {
  auto *type = llvm::ArrayType::get(module.i64, HeldFields);
  llvm::GlobalVariable *held =
      module.module.getGlobalVariable(HeldName, /*AllowInternal=*/true);
  if (held == nullptr)
    held = new llvm::GlobalVariable(module.module, type, /*isConstant=*/false,
                                    llvm::GlobalValue::ExternalLinkage, nullptr,
                                    HeldName, nullptr,
                                    llvm::GlobalValue::InitialExecTLSModel);
  return builder.CreateConstInBoundsGEP2_32(
      type, builder.CreateThreadLocalAddress(held), 0, field);
}

/// The types of `set`, those of structs that other units define looked up.
static llvm::Value *typesOf(ModuleContext &module, llvm::IRBuilder<> &builder,
                            const TypeSet &set) {
  auto *row = llvm::ArrayType::get(module.i64, 64);
  auto *table = llvm::ArrayType::get(row, 3);
  llvm::Value *types = llvm::ConstantInt::get(module.i64, set.bits);
  if (set.bits == TypeSet::All || set.known())
    return types;
  llvm::Constant *leads = module.module.getOrInsertGlobal(LeadsName, table);
  const auto look = [&](unsigned which, std::uint64_t structs) {
    for (; structs != 0; structs &= structs - 1)
      types = builder.CreateOr(
          types,
          builder.CreateLoad(
              module.i64,
              builder.CreateConstInBoundsGEP2_32(
                  row,
                  builder.CreateConstInBoundsGEP2_32(table, leads, 0, which), 0,
                  static_cast<unsigned>(llvm::countr_zero(structs))),
              "leads"));
  };
  look(0, set.owned);
  look(1, set.below);
  look(2, set.beyond);
  return types;
}

static void print(const TypeSet &set) {
  llvm::errs() << llvm::format("%llx", set.bits);
  if (!set.known())
    llvm::errs() << llvm::format("+%llx/%llx/%llx", set.owned, set.below,
                                 set.beyond);
}

static void print(const llvm::CallBase &call,
                  const SafeUnit::Unfollowed &change) {
  const llvm::DebugLoc &at = call.getDebugLoc();
  llvm::errs() << "held: ";
  if (at)
    llvm::errs() << at->getFilename() << ':' << at.getLine() << ": ";
  llvm::errs() << call.getFunction()->getName() << ':';
  for (const HeldTypes &each : change.held) {
    llvm::errs() << ' ';
    print(each.borrowed);
    if (each.borrowed != each.released) {
      llvm::errs() << '&';
      print(each.released);
    }
  }
  llvm::errs() << ", globals ";
  print(change.globals);
  llvm::errs() << '\n';
}

/// §4: what the function borrows is held while `call` runs.
static void holdDuring(ModuleContext &module, llvm::CallBase &call,
                       const SafeUnit::Unfollowed &change) {
  if (printHeld)
    print(call, change);
  llvm::IRBuilder<> builder(&call);
  std::vector<std::pair<llvm::Value *, llvm::Value *>> words;
  const auto hold = [&](unsigned field, llvm::Value *types) {
    llvm::Value *word = heldWord(module, builder, field);
    llvm::Value *old = builder.CreateLoad(module.i64, word, "held");
    builder.CreateStore(builder.CreateOr(old, types), word);
    words.emplace_back(word, old);
  };
  if (!change.held.empty()) {
    llvm::Value *types = llvm::ConstantInt::get(module.i64, 0);
    for (const HeldTypes &each : change.held)
      types = builder.CreateOr(
          types, builder.CreateAnd(typesOf(module, builder, each.borrowed),
                                   typesOf(module, builder, each.released)));
    hold(0, types);
  }
  if (!change.globals.empty())
    hold(1, typesOf(module, builder, change.globals));
  llvm::Instruction *after = call.getNextNode();
  if (auto *invoke = llvm::dyn_cast<llvm::InvokeInst>(&call))
    after = &*llvm::SplitEdge(invoke->getParent(), invoke->getNormalDest())
                  ->getFirstInsertionPt();
  // (A call that does not return leaves them, which is safe.)
  if (after == nullptr || llvm::isa<llvm::UnreachableInst>(after))
    return;
  llvm::IRBuilder<> restore(after);
  restore.SetCurrentDebugLocation(call.getDebugLoc());
  for (const auto &[word, old] : llvm::reverse(words))
    restore.CreateStore(old, word);
}

/// §4: as the program starts, what this unit's structs and globals lead to is
/// in the runtime's table, for the units that do not define them.
static void announceLeads(ModuleContext &module, llvm::Module &ir,
                          const SafeUnit &unit) {
  std::vector<llvm::Constant *> words;
  const auto add = [&](const SafeUnit::Leads &one) {
    words.push_back(llvm::ConstantInt::get(module.i64, one.type));
    for (const TypeSet &set : {one.owned, one.below, one.beyond})
      for (const std::uint64_t each :
           {set.bits, set.owned, set.below, set.beyond})
        words.push_back(llvm::ConstantInt::get(module.i64, each));
  };
  SafeUnit::Leads globals;
  globals.below = unit.globals;
  add(globals);
  for (const SafeUnit::Leads &each : unit.leads)
    add(each);
  auto *type = llvm::ArrayType::get(module.i64, words.size());
  auto *list = new llvm::GlobalVariable(
      ir, type, /*isConstant=*/true, llvm::GlobalValue::PrivateLinkage,
      llvm::ConstantArray::get(type, words), "__weavec.leads");
  auto *none = llvm::Type::getVoidTy(module.context);
  auto *start = llvm::Function::Create(llvm::FunctionType::get(none, false),
                                       llvm::GlobalValue::InternalLinkage,
                                       "weavec.leads", ir);
  llvm::IRBuilder<> builder(
      llvm::BasicBlock::Create(module.context, "entry", start));
  builder.CreateCall(
      module.runtime("add_leads", llvm::FunctionType::get(
                                      none, {module.ptr, module.i64}, false)),
      {list, llvm::ConstantInt::get(module.i64, unit.leads.size() + 1)});
  builder.CreateRetVoid();
  llvm::appendToGlobalCtors(ir, start, 101);
}

/// The calls that `value`, a mark's result, is given to or is the function
/// of, through other marks.
static void callsOf(llvm::Value &value,
                    llvm::SmallVectorImpl<llvm::CallBase *> &calls) {
  for (llvm::User *user : value.users()) {
    auto *call = llvm::dyn_cast<llvm::CallBase>(user);
    if (call == nullptr)
      continue;
    const llvm::Function *callee = call->getCalledFunction();
    if (callee != nullptr && callee->getName() == ChangeMarker)
      callsOf(*call, calls);
    else
      calls.push_back(call);
  }
}

/// The marks of the unit named `name`.
static std::vector<llvm::CallInst *> marksOf(const llvm::Module &ir,
                                             llvm::StringRef name) {
  std::vector<llvm::CallInst *> marks;
  if (llvm::Function *marker = ir.getFunction(name))
    for (llvm::User *user : marker->users())
      if (auto *call = llvm::dyn_cast<llvm::CallInst>(user);
          call != nullptr && call->getCalledFunction() == marker)
        marks.push_back(call);
  return marks;
}

static void eraseMarker(const llvm::Module &ir, llvm::StringRef name) {
  if (llvm::Function *marker = ir.getFunction(name);
      marker != nullptr && marker->use_empty())
    marker->eraseFromParent();
}

/// RFC 0068, amendment 5: `types` are in the thread's word while `function`
/// runs.
static void holdWhile(ModuleContext &module, llvm::Function &function,
                      std::uint64_t types) {
  if (printHeld)
    llvm::errs() << "waiting: " << function.getName() << ": "
                 << llvm::format("%llx", types) << '\n';
  llvm::SmallVector<llvm::Instruction *, 4> exits;
  for (llvm::BasicBlock &block : function)
    if (llvm::Instruction *end = block.getTerminator();
        llvm::isa<llvm::ReturnInst, llvm::ResumeInst>(end))
      exits.push_back(end);
  llvm::IRBuilder<> builder(
      &*function.getEntryBlock().getFirstNonPHIOrDbgOrAlloca());
  llvm::Value *word = heldWord(module, builder, 0);
  llvm::Value *old = builder.CreateLoad(module.i64, word, "held");
  builder.CreateStore(builder.CreateOr(old, types), word);
  for (llvm::Instruction *end : exits) {
    builder.SetInsertPoint(end);
    builder.CreateStore(old, heldWord(module, builder, 0));
  }
}

/// RFC 0073 §9: the same of a coroutine, which other functions run between the
/// parts of: `types` are in the word during each call that it makes.
static void holdInCalls(ModuleContext &module, llvm::Function &function,
                        std::uint64_t types) {
  llvm::SmallVector<llvm::CallBase *, 16> calls;
  for (llvm::Instruction &instruction : llvm::instructions(function))
    if (auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction);
        call != nullptr && !call->isInlineAsm() && !call->isMustTailCall())
      if (const llvm::Function *callee = call->getCalledFunction();
          callee == nullptr || (!callee->isIntrinsic() &&
                                !callee->getName().starts_with("__weavec")))
        calls.push_back(call);
  const HeldTypes all{.borrowed = {.bits = types}, .released = {.bits = types}};
  SafeUnit::Unfollowed change;
  change.held.push_back(all);
  for (llvm::CallBase *call : calls)
    holdDuring(module, *call, change);
}

/// Where an exception is caught, the word is what it was as the function
/// began: what it came through did not put it back.
static void restoreCaught(ModuleContext &module, llvm::Function &function) {
  llvm::SmallVector<llvm::LandingPadInst *, 4> caught;
  for (llvm::BasicBlock &block : function)
    if (llvm::LandingPadInst *pad = block.getLandingPadInst();
        pad != nullptr && pad->getNumClauses() != 0)
      caught.push_back(pad);
  if (caught.empty())
    return;
  llvm::IRBuilder<> builder(
      &*function.getEntryBlock().getFirstNonPHIOrDbgOrAlloca());
  llvm::Value *old =
      builder.CreateLoad(module.i64, heldWord(module, builder, 0), "held");
  for (llvm::LandingPadInst *pad : caught) {
    builder.SetInsertPoint(&*pad->getParent()->getFirstInsertionPt());
    builder.CreateStore(old, heldWord(module, builder, 0));
  }
}

/// Takes out what computes `value`, which nothing uses: the loads, and the
/// marks and the annotations of the places on the way.
static void dropUnused(llvm::Value *value) {
  llvm::SmallVector<llvm::Value *, 8> work{value};
  while (!work.empty()) {
    auto *each = llvm::dyn_cast<llvm::Instruction>(work.pop_back_val());
    if (each == nullptr || !each->use_empty())
      continue;
    const auto *call = llvm::dyn_cast<llvm::CallInst>(each);
    const llvm::Function *callee =
        call == nullptr ? nullptr : call->getCalledFunction();
    const bool mark =
        callee != nullptr &&
        (callee->getIntrinsicID() == llvm::Intrinsic::ptr_annotation ||
         callee->getName().starts_with("__weavec."));
    if (!mark && !llvm::isInstructionTriviallyDead(each))
      continue;
    // (A name twice among the operands is one to look at twice.)
    const llvm::SmallVector<llvm::Value *, 4> operands(each->operands());
    each->eraseFromParent();
    for (llvm::Value *operand : operands)
      if (llvm::isa<llvm::Instruction>(operand) &&
          !llvm::is_contained(work, operand))
        work.push_back(operand);
  }
}

void dropEmptied(const ModuleContext &module, const llvm::Module &ir) {
  const SafeUnit *unit = module.options.safe.get();
  for (llvm::CallInst *mark : marksOf(ir, EmptyMarker)) {
    const auto *index =
        llvm::dyn_cast<llvm::ConstantInt>(mark->getArgOperand(1));
    if (unit != nullptr && unit->fast && !unit->full && index != nullptr &&
        index->getZExtValue() < unit->unfollowed.size() &&
        unit->unfollowed[index->getZExtValue()].kept)
      continue;
    llvm::Value *place = mark->getArgOperand(0);
    mark->replaceAllUsesWith(llvm::PoisonValue::get(mark->getType()));
    mark->eraseFromParent();
    dropUnused(place);
  }
}

void expandChanges(ModuleContext &module, llvm::Module &ir) {
  const SafeUnit *unit = module.options.safe.get();
  if (unit == nullptr)
    return;
  const bool on = unit->fast && !unit->full;
  if (on)
    for (llvm::Function &function : ir) {
      if (function.isDeclaration())
        continue;
      const bool coroutine = function.isPresplitCoroutine();
      if (const auto waiting = unit->cxxWaiting.find(function.getName());
          waiting != unit->cxxWaiting.end())
        (coroutine ? holdInCalls : holdWhile)(module, function,
                                              waiting->second);
      else if (!coroutine && unit->cxxSafe.contains(function.getName()))
        restoreCaught(module, function);
    }
  const auto changeOf =
      [&](const llvm::CallInst &mark) -> const SafeUnit::Unfollowed * {
    const auto *index =
        llvm::dyn_cast<llvm::ConstantInt>(mark.getArgOperand(1));
    return on && index != nullptr &&
                   index->getZExtValue() < unit->unfollowed.size()
               ? &unit->unfollowed[index->getZExtValue()]
               : nullptr;
  };
  // §5: null in the places whose blocks were given up.
  for (llvm::CallInst *mark : marksOf(ir, EmptyMarker)) {
    llvm::Value *place = mark->getArgOperand(0);
    llvm::IRBuilder<> builder(mark);
    builder.CreateStore(llvm::ConstantPointerNull::get(module.ptr), place);
    mark->replaceAllUsesWith(place);
    mark->eraseFromParent();
  }
  const std::vector<llvm::CallInst *> marks = marksOf(ir, ChangeMarker);
  for (llvm::CallInst *mark : marks) {
    const SafeUnit::Unfollowed *change = changeOf(*mark);
    if (change != nullptr &&
        (!change->held.empty() || !change->globals.empty())) {
      llvm::SmallVector<llvm::CallBase *, 1> calls;
      callsOf(*mark, calls);
      for (llvm::CallBase *call : calls)
        holdDuring(module, *call, *change);
    }
    // RFC 0055 amendment 17.
    if (const auto *index =
            llvm::dyn_cast<llvm::ConstantInt>(mark->getArgOperand(1));
        unit != nullptr && index != nullptr)
      if (const auto type = unit->allocates.find(index->getZExtValue());
          type != unit->allocates.end()) {
        llvm::SmallVector<llvm::CallBase *, 1> calls;
        callsOf(*mark, calls);
        for (llvm::CallBase *call : calls)
          call->setMetadata(
              AllocatesMetadata,
              llvm::MDNode::get(
                  module.context,
                  llvm::MDString::get(module.context, type->second)));
      }
    if (change != nullptr && change->kept)
      markEarly(*mark, mark->getArgOperand(0));
  }
  for (llvm::CallInst *mark : marks) {
    mark->replaceAllUsesWith(mark->getArgOperand(0));
    mark->eraseFromParent();
  }
  eraseMarker(ir, EmptyMarker);
  eraseMarker(ir, ChangeMarker);
  if (on && (!unit->globals.empty() || !unit->leads.empty()))
    announceLeads(module, ir, *unit);
}

} // namespace weavec::frontend::guard

//===- GuardTypes.cpp - One of several types, in the code -----------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0054, the passes' part. First in GuardInsert, before anything reads a
// safe function's code:
//
//   - each checked conversion (`__weavec.cast`) becomes a check that an
//     object of its target type is at the converted pointer: in C++, of a
//     class with virtual functions, one comparison of the type information
//     its vtable names, and the C++ ABI's dynamic cast when that is not
//     equal; else a call of the runtime's `__weavec_rt_cast`. What it gives
//     is `__weavec.object(pointer, size, extent)`, one object of the
//     target's size among the `extent` bytes of objects of the type the
//     runtime found there (amendment 22), which GuardSafe and the fast mode
//     take as a root until GuardExpand removes it (§2.2);
//   - each access of a tagged union's member (`__weavec.member`) is
//     preceded by a load of the tag and its comparison with the member's
//     values (`union-member` when it fails); each store of a tag
//     (`__weavec.tag`) clears the union when the value changes (§3.3);
//   - each local of a safe function whose address leaves it
//     (`weavec.recorded`) is pushed on the thread's frame records where its
//     scope begins and popped where it ends (§1.2);
//   - in a unit that does not pool its blocks, each allocation whose type
//     Clang inferred records the type with the runtime (§1.2).
//
// The layouts the runtime answers from are private constants of the unit,
// one per type (§1.1).
//
//===----------------------------------------------------------------------===//

#include "GuardPassImpl.h"
#include "weavec/Frontend/SafeCheck.h"

#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Analysis/ValueTracking.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/MDBuilder.h"
#include "llvm/IR/Operator.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"
#include "llvm/Transforms/Utils/PromoteMemToReg.h"

#include <utility>

namespace weavec::frontend::guard {

// RFC 0054 S0: what the checks of conversions and of tagged unions' members
// cost (`-mllvm -weavec-type-checks=0`: the markers are taken out
// unchecked); not a user's switch.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static llvm::cl::opt<bool> typeChecks("weavec-type-checks",
                                      llvm::cl::init(true), llvm::cl::Hidden);

/// A marker the checker put in the code.
static bool isMarker(const llvm::Function *callee, llvm::StringRef name) {
  return callee != nullptr && callee->getName() == name;
}

llvm::Constant *layoutGlobal(ModuleContext &module, llvm::StringRef key) {
  if (module.options.safe == nullptr || key.empty())
    return nullptr;
  const auto found = module.options.safe->layouts.find(key);
  if (found == module.options.safe->layouts.end())
    return nullptr;
  const SafeUnit::TypeLayout &layout = found->second;
  const std::string symbol =
      "__weavec.layout." + llvm::utohexstr(layout.identity);
  if (llvm::GlobalVariable *existing = module.module.getNamedGlobal(symbol))
    return existing;
  llvm::LLVMContext &context = module.context;
  auto *partType = llvm::StructType::get(
      context, {module.i64, module.i32, module.i32, module.i32, module.i32});
  auto *partsType = llvm::ArrayType::get(partType, layout.parts.size());
  auto *type =
      llvm::StructType::get(context, {module.i64, module.i64, module.i64,
                                      module.i32, module.i32, partsType});
  auto *global = new llvm::GlobalVariable(
      module.module, type, /*isConstant=*/true,
      llvm::GlobalValue::PrivateLinkage, nullptr, symbol);
  global->setAlignment(llvm::Align(8));
  std::vector<llvm::Constant *> parts;
  parts.reserve(layout.parts.size());
  for (const SafeUnit::TypeLayout::Part &part : layout.parts)
    parts.push_back(llvm::ConstantStruct::get(
        partType, {llvm::ConstantInt::get(module.i64, part.identity),
                   llvm::ConstantInt::get(module.i32, part.offset),
                   llvm::ConstantInt::get(module.i32, part.stride),
                   llvm::ConstantInt::get(module.i32, part.elements),
                   llvm::ConstantInt::get(module.i32, part.flags)}));
  global->setInitializer(llvm::ConstantStruct::get(
      type, {llvm::ConstantInt::get(module.i64, layout.identity),
             llvm::ConstantInt::get(module.i64, layout.size),
             module.relative(module.text(layout.display), global, {0, 2}),
             llvm::ConstantInt::get(module.i32, layout.flags),
             llvm::ConstantInt::get(module.i32,
                                    static_cast<std::uint64_t>(parts.size())),
             llvm::ConstantArray::get(partsType, parts)}));
  return global;
}

/// The bytes of one element of the layout `global`; 0 when it has none.
static std::uint64_t elementSize(const llvm::Value &layout) {
  const auto *global = llvm::dyn_cast<llvm::GlobalVariable>(&layout);
  const auto *fields =
      global != nullptr && global->hasInitializer()
          ? llvm::dyn_cast<llvm::ConstantStruct>(global->getInitializer())
          : nullptr;
  return fields != nullptr
             ? llvm::cast<llvm::ConstantInt>(fields->getOperand(1))
                   ->getZExtValue()
             : 0;
}

/// The record of an allocation site's type (RFC 0045 §2, as amended): its
/// pool's key and cache, its layout and the runtime's index of it.
llvm::GlobalVariable *typeRecord(ModuleContext &module, std::uint64_t key,
                                 llvm::StringRef layoutKey) {
  auto *recordType =
      llvm::StructType::get(module.context, {module.i64, module.i64, module.ptr,
                                             module.i64, module.i64});
  llvm::Constant *layout = layoutGlobal(module, layoutKey);
  // (RFC 0062 §2: a type the checker does not know may hold anything; an
  // object of an aliased class, in a unit that ends those, RFC 0068 §1.)
  const SafeUnit &unit = *module.options.safe;
  const auto known = unit.layouts.find(layoutKey);
  const std::uint64_t holds =
      known != unit.layouts.end()
          ? known->second.holds
          : TypeSet::All ^
                (unit.clearedAtEnd.empty() ? TypeSet::HoldsAliased : 0);
  auto *record = new llvm::GlobalVariable(
      module.module, recordType, /*isConstant=*/false,
      llvm::GlobalValue::PrivateLinkage,
      llvm::ConstantStruct::get(
          recordType,
          {llvm::ConstantInt::get(module.i64, key),
           llvm::ConstantInt::get(module.i64, 0),
           layout != nullptr ? layout
                             : llvm::ConstantPointerNull::get(module.ptr),
           llvm::ConstantInt::get(module.i64, 0),
           llvm::ConstantInt::get(module.i64, holds)}),
      "__weavec.type");
  record->setAlignment(llvm::Align(16));
  return record;
}

/// `ptr __weavec.object(ptr returned, i64 size, i64 extent)`: one object of
/// `size` bytes, among `extent` bytes of objects of its type (amendment 22).
static llvm::FunctionCallee objectMarker(ModuleContext &module) {
  llvm::Function *existing = module.module.getFunction(ObjectMarker);
  if (existing != nullptr)
    return existing;
  auto *type = llvm::FunctionType::get(
      module.ptr, {module.ptr, module.i64, module.i64}, false);
  auto *function = llvm::Function::Create(
      type, llvm::GlobalValue::ExternalLinkage, ObjectMarker, module.module);
  function->setDoesNotThrow();
  function->setWillReturn();
  function->setDoesNotAccessMemory();
  function->addParamAttr(0, llvm::Attribute::Returned);
  return function;
}

/// The instruction that follows `call` once its markers are gone.
static void eraseMarker(llvm::CallInst &call, llvm::Value *replacement) {
  call.replaceAllUsesWith(replacement);
  call.eraseFromParent();
}

/// Adds the number of the operand `use` to the metadata `kind` of its
/// instruction.
static void noteNumber(ModuleContext &module, const llvm::Use &use,
                       llvm::StringRef kind) {
  auto *user = llvm::cast<llvm::Instruction>(use.getUser());
  llvm::SmallVector<llvm::Metadata *, 4> numbers;
  if (const llvm::MDNode *before = user->getMetadata(kind))
    numbers.append(before->op_begin(), before->op_end());
  numbers.push_back(llvm::ConstantAsMetadata::get(
      llvm::ConstantInt::get(module.i64, use.getOperandNo())));
  user->setMetadata(kind, llvm::MDNode::get(module.context, numbers));
}

namespace {

class Expansion {
public:
  Expansion(ModuleContext &module, llvm::Function &function)
      : module(module), function(function), unit(*module.options.safe) {}

  void run() {
    std::vector<llvm::CallInst *> casts;
    std::vector<llvm::CallInst *> members;
    std::vector<llvm::CallInst *> tags;
    std::vector<llvm::CallInst *> moves;
    std::vector<llvm::CallInst *> starts;
    std::vector<llvm::CallInst *> unlinks;
    std::vector<llvm::CallInst *> gives;
    std::vector<llvm::CallInst *> takes;
    std::vector<llvm::CallInst *> memory;
    std::vector<llvm::CallInst *> named;
    std::vector<llvm::CallInst *> parts;
    std::vector<llvm::CallInst *> lends;
    std::vector<llvm::CallInst *> wholes;
    std::vector<llvm::CallInst *> keeps;
    for (llvm::Instruction &instruction : llvm::instructions(function))
      if (auto *call = llvm::dyn_cast<llvm::CallInst>(&instruction)) {
        const llvm::Function *callee = call->getCalledFunction();
        if (isMarker(callee, CastMarker))
          casts.push_back(call);
        else if (isMarker(callee, MemberMarker))
          members.push_back(call);
        else if (isMarker(callee, TagMarker))
          tags.push_back(call);
        else if (isMarker(callee, MovedMarker))
          moves.push_back(call);
        else if (isMarker(callee, StartsMarker))
          starts.push_back(call);
        else if (isMarker(callee, UnlinksMarker))
          unlinks.push_back(call);
        else if (isMarker(callee, GivenMarker))
          gives.push_back(call);
        else if (isMarker(callee, TakenMarker))
          takes.push_back(call);
        else if (isMarker(callee, MemoryMarker))
          memory.push_back(call);
        else if (isMarker(callee, PartsMarker))
          parts.push_back(call);
        else if (isMarker(callee, AloneMarker))
          named.push_back(call);
        else if (isMarker(callee, LendMarker))
          lends.push_back(call);
        else if (isMarker(callee, WholeMarker))
          wholes.push_back(call);
        else if (isMarker(callee, KeepsMarker))
          keeps.push_back(call);
      }
    for (llvm::CallInst *call : keeps) {
      for (const llvm::Use &use : call->uses())
        if (llvm::isa<llvm::CallBase>(use.getUser()))
          noteNumber(module, use, KeepsMetadata);
      eraseMarker(*call, call->getArgOperand(0));
    }
    for (llvm::CallInst *call : named)
      alone(*call);
    for (llvm::CallInst *call : parts)
      comparePart(*call);
    for (llvm::CallInst *call : moves)
      move(*call);
    for (llvm::CallInst *call : starts)
      start(*call);
    for (llvm::CallInst *call : unlinks)
      unlink(*call);
    // (`give` clears what a later store takes; `take` sees the stores that
    // `give` left.)
    llvm::DenseMap<std::uint64_t, llvm::Value *> clears;
    llvm::erase_if(takes, [&](llvm::CallInst *call) {
      const auto index = indexOf(*call, unit.takenElements.size());
      const std::size_t after = index ? unit.takenElements[*index].after : 0;
      if (after == 0)
        return false;
      clears[after - 1] = call->getArgOperand(0);
      eraseMarker(*call, call->getArgOperand(0));
      return true;
    });
    for (llvm::CallInst *call : gives)
      give(*call, clears);
    for (llvm::CallInst *call : takes)
      take(*call);
    if (typeChecks)
      for (llvm::CallInst *call : memory)
        untyped(*call);
    if (!typeChecks) {
      for (const auto &calls : {casts, members, tags, memory, lends, wholes})
        for (llvm::CallInst *call : calls)
          eraseMarker(*call, call->getArgOperand(0));
      return;
    }
    for (llvm::CallInst *call : lends)
      lend(*call);
    for (llvm::CallInst *call : wholes)
      whole(*call);
    // The stores of a tag are found from its marker, before the others
    // change the blocks.
    for (llvm::CallInst *call : tags)
      tag(*call);
    for (llvm::CallInst *call : members)
      member(*call);
    for (llvm::CallInst *call : casts)
      cast(*call);
  }

private:
  ModuleContext &module;
  llvm::Function &function;
  const SafeUnit &unit;

  /// The marker's index, when it names a record.
  static std::optional<std::uint64_t> indexOf(const llvm::CallInst &call,
                                              std::size_t count) {
    const auto *index =
        llvm::dyn_cast<llvm::ConstantInt>(call.getArgOperand(1));
    if (index == nullptr || index->getZExtValue() >= count)
      return std::nullopt;
    return index->getZExtValue();
  }

  /// A cold branch, taken when `condition` holds, before `before`.
  static llvm::Instruction *coldIf(llvm::Value *condition,
                                   llvm::Instruction *before) {
    llvm::MDBuilder weights(before->getContext());
    return llvm::SplitBlockAndInsertIfThen(
        condition, before->getIterator(),
        /*Unreachable=*/false, weights.createUnlikelyBranchWeights());
  }

  /// RFC 0043 amendment 29: after the `memmove` whose destination `call`
  /// marks, the elements of its source that it did not write are cleared:
  /// their owners are at the destination. The first element written, if the
  /// program released it just before, is cleared before the call: there may be
  /// none to move, or it may be one of those that move (amendment 229).
  void move(llvm::CallInst &call) const {
    std::vector<llvm::CallBase *> copies;
    for (llvm::User *user : call.users())
      if (auto *copy = llvm::dyn_cast<llvm::CallBase>(user);
          copy != nullptr && copy->arg_size() >= 3 &&
          copy->getArgOperand(0) == &call)
        copies.push_back(copy);
    llvm::Value *to = call.getArgOperand(0);
    const auto index = indexOf(call, unit.movedElements.size());
    const std::uint64_t released = index && unit.movedElements[*index].released
                                       ? unit.movedElements[*index].size
                                       : 0;
    eraseMarker(call, to);
    for (llvm::CallBase *copy : copies) {
      if (released != 0) {
        llvm::IRBuilder<> before(copy);
        before.CreateMemSet(to, llvm::ConstantInt::get(module.i8, 0), released,
                            llvm::MaybeAlign(1));
      }
      llvm::IRBuilder<> builder(copy->getNextNode());
      builder.SetCurrentDebugLocation(copy->getDebugLoc());
      llvm::Value *from = copy->getArgOperand(1);
      llvm::Value *size =
          builder.CreateZExtOrTrunc(copy->getArgOperand(2), module.i64);
      llvm::Value *target = builder.CreatePtrToInt(to, module.i64);
      llvm::Value *start = builder.CreatePtrToInt(from, module.i64);
      // Down: from where the destination ends, if it reaches the source, to
      // the source's end. Up: from the source's start to the destination.
      llvm::Value *down = builder.CreateICmpULT(target, start);
      llvm::Value *apart =
          builder.CreateSelect(down, builder.CreateSub(start, target),
                               builder.CreateSub(target, start));
      llvm::Value *left =
          builder.CreateBinaryIntrinsic(llvm::Intrinsic::umin, apart, size);
      llvm::Value *first =
          builder.CreateSelect(down, builder.CreateSub(size, left),
                               llvm::ConstantInt::get(module.i64, 0));
      builder.CreateMemSet(builder.CreateGEP(module.i8, from, first),
                           llvm::ConstantInt::get(module.i8, 0), left,
                           llvm::MaybeAlign(1));
    }
  }

  /// RFC 0067 §7: a global that the function changes, or uses without its lock:
  /// no thread runs, before the use and after a call that is given it.
  void alone(llvm::CallInst &call) {
    llvm::Value *global = call.getArgOperand(0);
    if (const auto index = indexOf(call, unit.aloneUses.size());
        index && unit.aloneUses[*index].asked) {
      const std::string &text = unit.aloneUses[*index].text;
      llvm::SmallSetVector<llvm::Instruction *, 4> given;
      llvm::SmallSetVector<llvm::Instruction *, 8> left;
      left.insert(&call);
      for (std::size_t i = 0; i < left.size(); ++i)
        for (llvm::User *user : left[i]->users()) {
          auto *next = llvm::dyn_cast<llvm::Instruction>(user);
          if (llvm::isa_and_nonnull<llvm::GetElementPtrInst, llvm::PHINode,
                                    llvm::SelectInst, llvm::CastInst,
                                    llvm::LoadInst>(next))
            left.insert(next);
          else if (llvm::isa_and_nonnull<llvm::CallInst>(next) &&
                   !llvm::isa<llvm::MemIntrinsic>(next) &&
                   next->getType() != nullptr)
            given.insert(next);
        }
      unlessAlone(call, &call, text, llvm::AtomicOrdering::Acquire);
      for (llvm::Instruction *after : given)
        unlessAlone(call, after->getNextNode(), text,
                    llvm::AtomicOrdering::Acquire);
    }
    eraseMarker(call, global);
  }

  /// RFC 0067 §5: the parts of arrays that a struct says it has, which the
  /// runtime compares with those that running threads were lent.
  void comparePart(llvm::CallInst &call) {
    llvm::Value *object = call.getArgOperand(0);
    const auto index = indexOf(call, unit.lentParts.size());
    if (index && !unit.lentParts[*index].parts.empty()) {
      const SafeUnit::LentParts &lent = unit.lentParts[*index];
      llvm::Type *i64 = llvm::Type::getInt64Ty(module.context);
      const auto number = [&](std::uint64_t value) -> llvm::Constant * {
        return llvm::ConstantInt::get(i64, value);
      };
      auto *entry = llvm::StructType::get(
          module.context, {module.ptr, i64, i64, i64, i64, i64});
      std::vector<llvm::Constant *> entries;
      for (const SafeUnit::LentPart &part : lent.parts) {
        const bool counted = part.countOffset >= 0;
        // (`struct __weavec_rt_lent_part`)
        const std::uint64_t flags = (part.writes ? 1U : 0U) |
                                    (part.countSigned ? 2U : 0U) |
                                    (part.ended ? 4U : 0U);
        entries.push_back(llvm::ConstantStruct::get(
            entry,
            {module.text(part.name), number(part.offset),
             number(counted ? static_cast<std::uint64_t>(part.countOffset)
                            : part.constant),
             number(counted ? part.countWidth : 0), number(part.elementSize),
             number(flags)}));
      }
      auto *type = llvm::ArrayType::get(entry, entries.size());
      auto *table = new llvm::GlobalVariable(
          module.module, type, /*isConstant=*/true,
          llvm::GlobalValue::PrivateLinkage,
          llvm::ConstantArray::get(type, entries), "weavec.parts");
      table->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
      llvm::IRBuilder<> builder(&call);
      builder.SetCurrentDebugLocation(call.getDebugLoc());
      llvm::Type *count = llvm::Type::getInt32Ty(module.context);
      builder.CreateCall(
          module.runtime("parts",
                         llvm::FunctionType::get(
                             llvm::Type::getVoidTy(module.context),
                             {module.ptr, module.ptr, count, count, module.ptr},
                             false)),
          {object, table, llvm::ConstantInt::get(count, entries.size()),
           llvm::ConstantInt::get(count, lent.starts ? 1 : 0),
           module.site(call.getDebugLoc(), 0)});
    }
    eraseMarker(call, object);
  }

  /// Stops the program before `at` if a thread that safe code started runs.
  void unlessAlone(const llvm::CallInst &call, llvm::Instruction *at,
                   const std::string &text, llvm::AtomicOrdering order) {
    if (llvm::isa<llvm::UnreachableInst>(at))
      return;
    llvm::Type *count = llvm::Type::getInt32Ty(module.context);
    llvm::IRBuilder<> builder(at);
    builder.SetCurrentDebugLocation(call.getDebugLoc());
    llvm::LoadInst *running = builder.CreateAlignedLoad(
        count, module.module.getOrInsertGlobal("__weavec_rt_running", count),
        llvm::Align(4));
    running->setAtomic(order);
    llvm::IRBuilder<> report(coldIf(builder.CreateIsNotNull(running), at));
    report.SetCurrentDebugLocation(call.getDebugLoc());
    report.CreateCall(
        module.runtime("not_alone", llvm::FunctionType::get(
                                        llvm::Type::getVoidTy(module.context),
                                        {module.ptr, module.ptr}, false)),
        {module.text(text), module.site(call.getDebugLoc(), 0)});
  }

  /// RFC 0043 amendment 49: the link that the statement assigns, compared
  /// with null first: what it held would be lost.
  void start(llvm::CallInst &call) {
    llvm::Value *node = call.getArgOperand(0);
    if (const auto index = indexOf(call, unit.startedLinks.size());
        index && unit.startedLinks[*index].compared) {
      const SafeUnit::StartedLink &link = unit.startedLinks[*index];
      // (Amendment 117: `free(n)`, where `n` may be null.)
      const bool released = !link.released.empty();
      llvm::Instruction *at = &call;
      if (released || link.drained) {
        llvm::IRBuilder<> test(&call);
        test.SetCurrentDebugLocation(call.getDebugLoc());
        at = llvm::SplitBlockAndInsertIfThen(test.CreateIsNotNull(node),
                                             call.getIterator(), false);
      }
      llvm::IRBuilder<> builder(at);
      builder.SetCurrentDebugLocation(call.getDebugLoc());
      llvm::Value *place = builder.CreateGEP(
          module.i8, node, llvm::ConstantInt::get(module.i64, link.offset));
      if (link.count != 0) {
        // RFC 0064 §2: a count that says that there are other owners.
        llvm::Type *type = builder.getIntNTy(link.count * 8);
        llvm::Value *owners =
            builder.CreateAlignedLoad(type, place, llvm::Align(1));
        linkFail(builder.CreateICmpSGT(owners, llvm::ConstantInt::get(type, 1)),
                 call, at,
                 builder.CreateIntToPtr(
                     builder.CreateZExtOrTrunc(owners, module.i64), module.ptr),
                 link.member, module.text(link.released), 2);
      } else {
        llvm::Value *held =
            builder.CreateAlignedLoad(module.ptr, place, llvm::Align(8));
        llvm::Value *lost = builder.CreateIsNotNull(held);
        llvm::Value *other = nullptr;
        for (const std::uint64_t offset : link.with) {
          llvm::Value *there =
              builder.CreateIsNotNull(builder.CreateAlignedLoad(
                  module.ptr,
                  builder.CreateGEP(module.i8, node,
                                    llvm::ConstantInt::get(module.i64, offset)),
                  llvm::Align(8)));
          other = other == nullptr ? there : builder.CreateOr(other, there);
        }
        if (other != nullptr)
          lost = builder.CreateAnd(lost, other);
        unsigned kind = released ? 1 : 0;
        if (link.drained)
          kind = 3;
        linkFail(lost, call, at, held, link.member,
                 released ? module.text(link.released) : nullptr, kind);
      }
    }
    eraseMarker(call, node);
  }

  /// RFC 0043 amendment 70: `l->head = n->next`, which takes `n` out of the
  /// place that owns it: `l->head`, or the program stops.
  void unlink(llvm::CallInst &call) {
    llvm::Value *node = call.getArgOperand(0);
    llvm::Value *place = call.getArgOperand(2);
    if (const auto index = indexOf(call, unit.unlinked.size());
        index && unit.unlinked[*index].compared) {
      const SafeUnit::Unlinked &taken = unit.unlinked[*index];
      llvm::IRBuilder<> builder(&call);
      builder.SetCurrentDebugLocation(call.getDebugLoc());
      llvm::Value *held =
          builder.CreateAlignedLoad(module.ptr, place, llvm::Align(8));
      linkFail(builder.CreateICmpNE(held, node), call, &call, held, taken.place,
               module.text(taken.node), 0);
    }
    eraseMarker(call, node);
  }

  /// RFC 0058 amendment 23: `a[i] = p`, where the place is an owner:
  /// recordReferences reads it.
  void give(llvm::CallInst &call,
            const llvm::DenseMap<std::uint64_t, llvm::Value *> &clears) {
    if (const auto index = indexOf(call, unit.given.size()))
      for (llvm::User *user : call.users()) {
        auto *store = llvm::dyn_cast<llvm::StoreInst>(user);
        if (store == nullptr || store->getValueOperand() != &call)
          continue;
        if (llvm::Value *element = clears.lookup(*index)) {
          llvm::IRBuilder<> builder(store->getNextNode());
          builder.SetCurrentDebugLocation(store->getDebugLoc());
          builder
              .CreateAlignedStore(llvm::ConstantPointerNull::get(module.ptr),
                                  element, store->getAlign())
              ->setAAMetadata(store->getAAMetadata());
        }
        if (unit.given[*index] != 0)
          store->setMetadata(GivenMetadata,
                             llvm::MDNode::get(module.context, {}));
      }
    eraseMarker(call, call.getArgOperand(0));
  }

  /// RFC 0043 amendment 136: the element that the program reads through
  /// `call` was given away: it is cleared after it was read, or after what was
  /// read was stored, or after its bytes were copied elsewhere.
  void take(llvm::CallInst &call) const {
    llvm::Value *element = call.getArgOperand(0);
    const auto index = indexOf(call, unit.takenElements.size());
    const SafeUnit::TakenElement taken =
        index ? unit.takenElements[*index] : SafeUnit::TakenElement{};
    if (taken.taken == SafeUnit::Taken::Filled) {
      llvm::IRBuilder<> builder(&call);
      llvm::Constant *null = llvm::Constant::getNullValue(call.getType());
      if (taken.owners.empty())
        builder.CreateStore(null, element);
      // (A pointer to a node may be null on the way where nothing moved.)
      else if (!llvm::isa<llvm::AllocaInst>(element->stripPointerCasts()))
        builder.SetInsertPoint(llvm::SplitBlockAndInsertIfThen(
            builder.CreateIsNotNull(element), call.getIterator(),
            /*Unreachable=*/false));
      for (const std::uint64_t offset : taken.owners)
        builder.CreateStore(
            null, builder.CreatePtrAdd(
                      element, llvm::ConstantInt::get(module.i64, offset)));
      eraseMarker(call, element);
      return;
    }
    llvm::SmallVector<llvm::Instruction *, 2> users;
    if (taken.taken != SafeUnit::Taken::No)
      for (llvm::User *user : call.users())
        users.push_back(llvm::cast<llvm::Instruction>(user));
    eraseMarker(call, element);
    const bool stored = taken.taken == SafeUnit::Taken::Stored;
    for (llvm::Instruction *user : users) {
      if (auto *load = llvm::dyn_cast<llvm::LoadInst>(user)) {
        llvm::Instruction *after = load;
        if (stored)
          for (llvm::User *use : load->users())
            if (auto *store = llvm::dyn_cast<llvm::StoreInst>(use);
                store != nullptr && store->getValueOperand() == load)
              after = store;
        llvm::IRBuilder<> builder(after->getNextNode());
        builder.SetCurrentDebugLocation(load->getDebugLoc());
        builder
            .CreateAlignedStore(llvm::Constant::getNullValue(load->getType()),
                                element, load->getAlign())
            ->setAAMetadata(load->getAAMetadata());
        continue;
      }
      auto *copy = llvm::dyn_cast<llvm::MemTransferInst>(user);
      if (copy == nullptr || copy->getRawSource() != element)
        continue;
      llvm::IRBuilder<> builder(copy->getNextNode());
      builder.SetCurrentDebugLocation(copy->getDebugLoc());
      llvm::Value *size = llvm::ConstantInt::get(module.i64, taken.size);
      if (!stored)
        size = builder.CreateSelect(
            builder.CreateICmpEQ(copy->getRawDest(), element),
            llvm::ConstantInt::get(module.i64, 0), size);
      builder.CreateMemSet(element, llvm::ConstantInt::get(module.i8, 0), size,
                           copy->getSourceAlign());
    }
  }

  /// Stops the program before `at` if `wrong`: `place` owns `held`.
  void linkFail(llvm::Value *wrong, llvm::CallInst &call, llvm::Instruction *at,
                llvm::Value *held, const std::string &place, llvm::Value *node,
                unsigned released) {
    llvm::IRBuilder<> report(coldIf(wrong, at));
    report.SetCurrentDebugLocation(call.getDebugLoc());
    report.CreateCall(
        module.runtime("link_fail",
                       llvm::FunctionType::get(
                           llvm::Type::getVoidTy(module.context),
                           {module.ptr, module.ptr, module.ptr, module.ptr,
                            llvm::Type::getInt32Ty(module.context)},
                           false)),
        {held, module.text(place),
         node != nullptr ? node : llvm::ConstantPointerNull::get(module.ptr),
         module.site(call.getDebugLoc(), 0),
         llvm::ConstantInt::get(llvm::Type::getInt32Ty(module.context),
                                released)});
  }

  /// Amendment 32: what the use of the pointer says of memory with no type.
  void untyped(llvm::CallInst &call) {
    using Kind = SafeUnit::Memory::Kind;
    llvm::Value *pointer = call.getArgOperand(0);
    const auto index = indexOf(call, unit.memory.size());
    const Kind kind = index ? unit.memory[*index].kind : Kind::Untyped;
    llvm::Constant *layout =
        index ? layoutGlobal(module, unit.memory[*index].layout) : nullptr;
    llvm::Type *nothing = llvm::Type::getVoidTy(module.context);
    if (kind == Kind::Opens && layout != nullptr) {
      llvm::IRBuilder<> builder(&call);
      builder.CreateCall(
          module.runtime("opens",
                         llvm::FunctionType::get(
                             nothing, {module.ptr, module.ptr}, false)),
          {pointer, layout});
    }
    // Amendment 40: who is given the block does not hear of more than one
    // object: what is asked of the others says that the block has them.
    if (kind == Kind::Begins && layout != nullptr) {
      llvm::IRBuilder<> builder(&call);
      builder.CreateCall(
          module.runtime("begins",
                         llvm::FunctionType::get(
                             nothing, {module.ptr, module.ptr}, false)),
          {pointer, layout});
      if (auto *made = llvm::dyn_cast<llvm::Instruction>(pointer))
        made->setMetadata(BegunBlock, llvm::MDNode::get(module.context, {}));
    }
    llvm::Constant *text = layoutGlobal(module, unit.textLayout);
    if (kind != Kind::Begins && kind != Kind::Opens && kind != Kind::Untyped &&
        text != nullptr) {
      std::vector<std::pair<llvm::CallBase *, unsigned>> writers;
      for (const llvm::Use &use : call.uses())
        if (auto *writer = llvm::dyn_cast<llvm::CallBase>(use.getUser());
            writer != nullptr && writer->isArgOperand(&use))
          writers.emplace_back(writer, writer->getArgOperandNo(&use));
      for (const auto &[writer, argument] : writers) {
        const WrittenBytes written =
            writtenBytes(module, function, *writer, argument);
        llvm::IRBuilder<> builder(writer);
        const auto wide = [&](llvm::Value *value) -> llvm::Value * {
          return value != nullptr ? builder.CreateZExtOrTrunc(value, module.i64)
                                  : llvm::ConstantInt::get(module.i64, 1);
        };
        llvm::Type *i32 = llvm::Type::getInt32Ty(module.context);
        llvm::Constant *none = llvm::ConstantPointerNull::get(module.ptr);
        // (A copy whose source the call does not name is of any bytes.)
        const bool copies = kind == Kind::Copies && written.from != nullptr;
        unsigned how = copies ? 1 : 0;
        if (kind == Kind::Permutes)
          how = 2;
        else if (kind == Kind::Zeroes)
          how = 3;
        builder.CreateCall(
            module.runtime("written",
                           llvm::FunctionType::get(nothing,
                                                   {module.ptr, module.i64, i32,
                                                    module.ptr, module.ptr,
                                                    module.ptr, module.ptr},
                                                   false)),
            {pointer,
             wide(kind == Kind::Permutes ? written.element : written.bytes),
             llvm::ConstantInt::get(i32, how), copies ? written.from : none,
             copies && layout != nullptr ? layout : none, text,
             module.site(writer->getDebugLoc(), SiteWrite)});
      }
    }
    eraseMarker(call, pointer);
  }

  /// §2.2.
  /// Amendment 51: the elements that the call whose result is converted says it
  /// has; null if it says none.
  llvm::Value *declaredCount(const SafeUnit::CheckedCast &record,
                             llvm::Value &pointer,
                             llvm::IRBuilder<> &builder) const {
    if (!record.size)
      return nullptr;
    llvm::Value *count =
        llvm::ConstantInt::get(module.i64, record.size->constant);
    if (record.size->argument >= 0) {
      const auto *made =
          llvm::dyn_cast<llvm::CallBase>(pointer.stripPointerCasts());
      const auto index = static_cast<unsigned>(record.size->argument);
      if (made == nullptr || made->arg_size() != record.arguments ||
          index >= made->arg_size() ||
          !made->getArgOperand(index)->getType()->isIntegerTy())
        return nullptr;
      count = builder.CreateIntCast(made->getArgOperand(index), module.i64,
                                    record.size->isSigned);
      if (record.size->isSigned)
        count = builder.CreateBinaryIntrinsic(
            llvm::Intrinsic::smax, count,
            llvm::ConstantInt::get(module.i64, 0));
    }
    return count;
  }

  void cast(llvm::CallInst &call) {
    llvm::Value *pointer = call.getArgOperand(0);
    const auto index = indexOf(call, unit.casts.size());
    if (!index) {
      eraseMarker(call, pointer);
      return;
    }
    const SafeUnit::CheckedCast &record = unit.casts[*index];
    llvm::Constant *layout = layoutGlobal(module, record.type);
    const auto found = unit.layouts.find(record.type);
    if (layout == nullptr || found == unit.layouts.end()) {
      eraseMarker(call, pointer);
      return;
    }
    const std::uint64_t size = found->second.size;
    llvm::IRBuilder<> builder(&call);
    const llvm::DebugLoc location = call.getDebugLoc();
    builder.SetCurrentDebugLocation(location);
    llvm::Value *isNull = builder.CreateIsNull(pointer);
    // The object's start: null for a null pointer.
    llvm::Value *object =
        record.delta == 0
            ? pointer
            : builder.CreateSelect(
                  isNull, llvm::ConstantPointerNull::get(module.ptr),
                  builder.CreateGEP(module.i8, pointer,
                                    llvm::ConstantInt::getSigned(
                                        module.i64, -static_cast<std::int64_t>(
                                                        record.delta))));
    llvm::Constant *site = module.site(location, 0);
    llvm::Constant *one = llvm::ConstantInt::get(module.i64, size);
    // Amendment 22: the bytes of objects of the type from the object's start,
    // as the runtime's records show them; one object where nothing asks them.
    llvm::Value *extent = one;
    {
      llvm::BasicBlock *head = call.getParent();
      llvm::Instruction *then = llvm::SplitBlockAndInsertIfThen(
          builder.CreateNot(isNull), call.getIterator(), false);
      llvm::IRBuilder<> check(then);
      check.SetCurrentDebugLocation(location);
      // (A class whose type information the unit does not have: the
      // runtime's records answer, as for a class without virtual functions.)
      if (record.polymorphic &&
          module.module.getNamedGlobal(record.derivedInfo) != nullptr) {
        llvm::Constant *derived =
            module.module.getOrInsertGlobal(record.derivedInfo, module.i8);
        llvm::Constant *base =
            module.module.getOrInsertGlobal(record.baseInfo, module.i8);
        // Through the source's own vtable (the pointer converted is an
        // object of its class): the complete object it is part of is exactly
        // the class, and starts where the conversion puts it.
        llvm::Value *table =
            check.CreateAlignedLoad(module.ptr, pointer, llvm::Align(8));
        llvm::Value *information = check.CreateAlignedLoad(
            module.ptr,
            check.CreateGEP(module.i8, table,
                            llvm::ConstantInt::getSigned(module.i64, -8)),
            llvm::Align(8));
        llvm::Value *top = check.CreateAlignedLoad(
            module.i64,
            check.CreateGEP(module.i8, table,
                            llvm::ConstantInt::getSigned(module.i64, -16)),
            llvm::Align(8));
        llvm::Value *start = check.CreateGEP(module.i8, pointer, top);
        llvm::Instruction *slow =
            coldIf(check.CreateOr(check.CreateICmpNE(information, derived),
                                  check.CreateICmpNE(start, object)),
                   then);
        llvm::IRBuilder<> other(slow);
        other.SetCurrentDebugLocation(location);
        llvm::FunctionCallee dynamic = module.module.getOrInsertFunction(
            "__dynamic_cast", module.ptr, module.ptr, module.ptr, module.ptr,
            module.i64);
        llvm::Value *result = other.CreateCall(
            dynamic, {pointer, base, derived,
                      llvm::ConstantInt::getSigned(module.i64, -1)});
        llvm::Instruction *fail =
            coldIf(other.CreateICmpNE(result, object), slow);
        llvm::IRBuilder<> report(fail);
        report.SetCurrentDebugLocation(location);
        report.CreateCall(
            module.runtime("cast_fail",
                           llvm::FunctionType::get(
                               llvm::Type::getVoidTy(module.context),
                               {module.ptr, module.ptr, module.ptr}, false)),
            {object, layout, site});
      } else {
        llvm::Value *bytes = check.CreateCall(
            module.runtime(
                record.mayBeEmpty ? "cast_new" : "cast",
                llvm::FunctionType::get(
                    module.i64, {module.ptr, module.ptr, module.ptr}, false)),
            {object, layout, site});
        llvm::IRBuilder<> join(&call.getParent()->front());
        llvm::PHINode *phi = join.CreatePHI(module.i64, 2);
        phi->addIncoming(one, head);
        phi->addIncoming(bytes, then->getParent());
        extent = phi;
      }
    }
    builder.SetInsertPoint(&call);
    if (llvm::Value *declared = declaredCount(record, *pointer, builder);
        declared != nullptr && extent != one)
      extent = builder.CreateCall(
          module.runtime("sized",
                         llvm::FunctionType::get(
                             module.i64,
                             {module.ptr, module.i64, module.i64, module.i64},
                             false)),
          {object, extent, declared,
           llvm::ConstantInt::get(module.i64, record.size->element)});
    llvm::Value *checked = builder.CreateCall(
        objectMarker(module), {object,
                               // (Amendment 58: what may be empty is compared.)
                               record.mayBeEmpty && extent != one
                                   ? llvm::ConstantInt::get(module.i64, 0)
                                   : one,
                               extent});
    // What the code had: the pointer it converted, now derived from the
    // checked object.
    llvm::Value *given =
        record.delta == 0
            ? checked
            : builder.CreateSelect(
                  isNull, llvm::ConstantPointerNull::get(module.ptr),
                  builder.CreateGEP(
                      module.i8, checked,
                      llvm::ConstantInt::get(module.i64, record.delta)));
    if (module.options.ledger)
      ++module.options.ledger->checkedCasts;
    eraseMarker(call, given);
  }

  /// A private constant of the member's names, for `union-member`.
  llvm::Constant *memberRecord(const SafeUnit::TaggedAccess &access) {
    auto *type = llvm::StructType::get(
        module.context, {module.i64, module.i64, module.i32, module.i32});
    auto *global = new llvm::GlobalVariable(
        module.module, type, /*isConstant=*/true,
        llvm::GlobalValue::PrivateLinkage, nullptr, "__weavec.member");
    global->setAlignment(llvm::Align(8));
    global->setInitializer(llvm::ConstantStruct::get(
        type, {module.relative(module.text(access.member), global, {0, 0}),
               module.relative(module.text(access.tag), global, {0, 1}),
               llvm::ConstantInt::get(module.i32, access.write ? 1 : 0),
               llvm::ConstantInt::get(module.i32, 0)}));
    return global;
  }

  /// The accesses of memory through `root`, through address arithmetic:
  /// loads, stores, and the memory intrinsics.
  static std::vector<llvm::Instruction *> accessesOf(llvm::Value *root) {
    std::vector<llvm::Instruction *> out;
    std::vector<llvm::Value *> work{root};
    llvm::SmallPtrSet<llvm::Value *, 16> seen;
    while (!work.empty()) {
      llvm::Value *value = work.back();
      work.pop_back();
      if (!seen.insert(value).second)
        continue;
      for (llvm::User *user : value->users()) {
        auto *instruction = llvm::dyn_cast<llvm::Instruction>(user);
        if (instruction == nullptr)
          continue;
        if (llvm::isa<llvm::GetElementPtrInst, llvm::IntrinsicInst>(
                instruction) &&
            !llvm::isa<llvm::MemIntrinsic>(instruction)) {
          if (llvm::isa<llvm::GetElementPtrInst>(instruction) ||
              llvm::cast<llvm::IntrinsicInst>(instruction)->getIntrinsicID() ==
                  llvm::Intrinsic::ptr_annotation)
            work.push_back(instruction);
          continue;
        }
        if (llvm::isa<llvm::LoadInst, llvm::StoreInst, llvm::MemIntrinsic,
                      llvm::AtomicRMWInst, llvm::AtomicCmpXchgInst>(
                instruction))
          out.push_back(instruction);
      }
    }
    return out;
  }

  /// The comparison of the tag, before `before`.
  void compare(const SafeUnit::TaggedAccess &access, llvm::Value *structure,
               llvm::Instruction *before, const llvm::DebugLoc &location,
               llvm::Constant *record) {
    llvm::IRBuilder<> builder(before);
    builder.SetCurrentDebugLocation(location);
    auto *tagType = llvm::IntegerType::get(module.context, access.tagWidth * 8);
    llvm::Value *tag = builder.CreateAlignedLoad(
        tagType,
        builder.CreateGEP(module.i8, structure,
                          llvm::ConstantInt::get(module.i64, access.tagOffset)),
        llvm::Align(access.tagWidth));
    llvm::Value *masked =
        builder.CreateAnd(builder.CreateZExt(tag, module.i64),
                          llvm::ConstantInt::get(module.i64, access.mask));
    llvm::Value *ok = builder.getFalse();
    for (const std::uint64_t value : access.values)
      ok = builder.CreateOr(
          ok, builder.CreateICmpEQ(masked,
                                   llvm::ConstantInt::get(module.i64, value)));
    llvm::Instruction *fail = coldIf(builder.CreateNot(ok), before);
    llvm::IRBuilder<> report(fail);
    report.SetCurrentDebugLocation(location);
    report.CreateCall(
        module.runtime("union_fail",
                       llvm::FunctionType::get(
                           llvm::Type::getVoidTy(module.context),
                           {module.i64, module.ptr, module.ptr}, false)),
        {masked, record, module.site(location, 0)});
  }

  /// §3.3: the tag compared with the member's values, right before each
  /// access of the member (a call between the member's address and its
  /// access, which C may evaluate there, may store the tag).
  void member(llvm::CallInst &call) {
    llvm::Value *structure = call.getArgOperand(0);
    const auto index = indexOf(call, unit.taggedAccesses.size());
    if (!index) {
      eraseMarker(call, structure);
      return;
    }
    const SafeUnit::TaggedAccess &access = unit.taggedAccesses[*index];
    const llvm::DebugLoc location = call.getDebugLoc();
    llvm::Constant *record = memberRecord(access);
    std::vector<llvm::Instruction *> accesses = accessesOf(&call);
    // (The struct's own tag field is not the member's access.)
    if (accesses.empty())
      compare(access, structure, &call, location, record);
    for (llvm::Instruction *each : accesses)
      compare(access, structure, each, location, record);
    if (module.options.ledger)
      ++module.options.ledger->checkedMembers;
    eraseMarker(call, structure);
  }

  /// Amendment 35: before `at`, which writes `size` bytes at `address`, a
  /// tagged union or a struct with one (all ones: to the end of its block): no
  /// call that is running was lent it.
  void unlent(llvm::Instruction *at,
              llvm::function_ref<llvm::Value *(llvm::IRBuilder<> &)> address,
              llvm::Value *size, const llvm::DebugLoc &location) {
    llvm::IRBuilder<> builder(at);
    builder.SetCurrentDebugLocation(location);
    llvm::Value *lent = builder.CreateLoad(
        module.i64, heldWord(module, builder, LentField), "lent");
    llvm::Instruction *found = coldIf(
        builder.CreateICmpNE(lent, llvm::ConstantInt::get(module.i64, 0)), at);
    llvm::IRBuilder<> cold(found);
    cold.SetCurrentDebugLocation(location);
    cold.CreateCall(
        module.runtime("lent_check",
                       llvm::FunctionType::get(
                           llvm::Type::getVoidTy(module.context),
                           {module.ptr, module.i64, module.ptr}, false)),
        {address(cold), cold.CreateZExtOrTrunc(size, module.i64),
         module.site(location, 0)});
  }

  void whole(llvm::CallInst &call) {
    llvm::Value *object = call.getArgOperand(0);
    llvm::Value *size = call.getArgOperand(1);
    llvm::Instruction *at = &call;
    if (llvm::cast<llvm::ConstantInt>(size)->isZero()) {
      // (What the C library writes: by its size, if that is known here.)
      size = llvm::ConstantInt::getAllOnesValue(module.i64);
      if (auto *copy =
              llvm::dyn_cast_or_null<llvm::MemIntrinsic>(givenTo(call))) {
        size = copy->getLength();
        at = copy;
      }
    }
    unlent(
        at, [&](llvm::IRBuilder<> &) { return object; }, size,
        call.getDebugLoc());
    eraseMarker(call, object);
  }

  /// Amendment 35: the union is lent from here until the call that is given it
  /// returns.
  void lend(llvm::CallInst &mark) {
    llvm::Value *member = mark.getArgOperand(0);
    llvm::CallBase *given = givenTo(mark);
    llvm::Instruction *after =
        given == nullptr ? nullptr : given->getNextNode();
    if (auto *invoke = llvm::dyn_cast_or_null<llvm::InvokeInst>(given))
      after = &*llvm::SplitEdge(invoke->getParent(), invoke->getNormalDest())
                    ->getFirstInsertionPt();
    if (given != nullptr) {
      llvm::IRBuilder<> builder(&mark);
      builder.SetCurrentDebugLocation(mark.getDebugLoc());
      llvm::Value *before = builder.CreateCall(
          module.runtime("lend_union",
                         llvm::FunctionType::get(
                             module.i64, {module.ptr, module.ptr}, false)),
          {member, module.site(mark.getDebugLoc(), 0)}, "lent");
      // (A call that does not return leaves it: it is dropped with its frame.
      // The first union that a call is lent is given back last.)
      if (after != nullptr && !llvm::isa<llvm::UnreachableInst>(after)) {
        llvm::IRBuilder<> restore(after);
        restore.SetCurrentDebugLocation(given->getDebugLoc());
        restore.CreateStore(before, heldWord(module, restore, LentField));
      }
    }
    eraseMarker(mark, member);
  }

  /// The program's call that `mark`'s pointer is given to, through other marks.
  static llvm::CallBase *givenTo(llvm::CallInst &mark) {
    llvm::Value *value = &mark;
    while (value->hasOneUse()) {
      auto *call = llvm::dyn_cast<llvm::CallBase>(*value->user_begin());
      if (call == nullptr || !call->isArgOperand(&*value->use_begin()))
        return nullptr;
      const llvm::Function *callee = call->getCalledFunction();
      if (callee == nullptr || !callee->getName().starts_with("__weavec."))
        return call;
      value = call;
    }
    return nullptr;
  }

  /// §3.3: a store of the tag that changes its value clears each union it is
  /// of.
  void tag(llvm::CallInst &call) {
    llvm::Value *structure = call.getArgOperand(0);
    const auto index = indexOf(call, unit.tagStores.size());
    if (!index) {
      eraseMarker(call, structure);
      return;
    }
    const SafeUnit::TagStore &store = unit.tagStores[*index];
    auto *tagType = llvm::IntegerType::get(module.context, store.tagWidth * 8);
    std::vector<llvm::StoreInst *> stores;
    std::vector<std::pair<llvm::Value *, std::int64_t>> work{{&call, 0}};
    llvm::SmallPtrSet<llvm::Value *, 8> seen;
    while (!work.empty()) {
      const auto [value, offset] = work.back();
      work.pop_back();
      if (!seen.insert(value).second)
        continue;
      for (llvm::User *user : value->users()) {
        if (auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(user);
            gep != nullptr && gep->getPointerOperand() == value) {
          llvm::APInt more(64, 0);
          if (gep->accumulateConstantOffset(module.layout, more))
            work.emplace_back(gep, offset + more.getSExtValue());
        } else if (auto *write = llvm::dyn_cast<llvm::StoreInst>(user);
                   write != nullptr && write->getPointerOperand() == value &&
                   std::cmp_equal(offset, store.tagOffset) &&
                   write->getValueOperand()->getType() == tagType) {
          stores.push_back(write);
        }
      }
    }
    eraseMarker(call, structure);
    for (llvm::StoreInst *write : stores) {
      llvm::IRBuilder<> builder(write);
      const llvm::DebugLoc location = write->getDebugLoc();
      builder.SetCurrentDebugLocation(location);
      llvm::Value *old = builder.CreateAlignedLoad(
          tagType, write->getPointerOperand(), llvm::Align(store.tagWidth));
      for (const SafeUnit::TagStore::Union &each : store.unions) {
        llvm::Instruction *next = write->getNextNode();
        builder.SetInsertPoint(next);
        llvm::Value *mask = llvm::ConstantInt::get(tagType, each.mask);
        llvm::Value *changed = builder.CreateICmpNE(
            builder.CreateAnd(old, mask),
            builder.CreateAnd(write->getValueOperand(), mask));
        llvm::Instruction *clear = llvm::SplitBlockAndInsertIfThen(
            changed, next->getIterator(), false);
        if (each.lendable)
          unlent(
              clear,
              [&](llvm::IRBuilder<> &cold) {
                return cold.CreateGEP(
                    module.i8, structure,
                    llvm::ConstantInt::get(module.i64, each.offset));
              },
              llvm::ConstantInt::get(module.i64, each.size), location);
        llvm::IRBuilder<> zero(clear);
        zero.SetCurrentDebugLocation(location);
        zero.CreateMemSet(
            zero.CreateGEP(module.i8, structure,
                           llvm::ConstantInt::get(module.i64, each.offset)),
            llvm::ConstantInt::get(module.i8, 0), each.size,
            llvm::MaybeAlign(1));
      }
    }
  }
};

} // namespace

void expandTypeMarkers(ModuleContext &module, llvm::Function &function) {
  if (module.options.safe == nullptr || function.isDeclaration())
    return;
  Expansion(module, function).run();
}

void dropTypeMarkerDeclarations(const llvm::Module &ir) {
  for (const llvm::StringRef name :
       {CastMarker, MemberMarker, TagMarker, MovedMarker, StartsMarker,
        UnlinksMarker, GivenMarker, TakenMarker, MemoryMarker, AloneMarker,
        PartsMarker, LendMarker, WholeMarker, KeepsMarker})
    if (llvm::Function *function = ir.getFunction(name);
        function != nullptr && function->use_empty())
      function->eraseFromParent();
}

/// RFC 0056 amendment 49: PositionMetadata on the instruction of `use`: a
/// store of the pointer, or a call with the numbers of such arguments.
static void notePosition(ModuleContext &module, const llvm::Use &use) {
  if (llvm::isa<llvm::StoreInst, llvm::CallBase>(use.getUser()))
    noteNumber(module, use, PositionMetadata);
}

void readArrivals(ModuleContext &module, const llvm::Module &ir) {
  // (What a fast unit of C++ believes rests on where a pointer came from.)
  const bool found = module.options.safe != nullptr &&
                     (module.options.safe->foundBounds ||
                      (module.options.safe->fast && module.options.safe->cxx));
  if (llvm::Function *marker = ir.getFunction(ArrivalMarker)) {
    std::vector<llvm::CallInst *> calls;
    for (llvm::User *user : marker->users())
      if (auto *call = llvm::dyn_cast<llvm::CallInst>(user);
          call != nullptr && call->getCalledFunction() == marker)
        calls.push_back(call);
    for (llvm::CallInst *call : calls) {
      llvm::Value *pointer = call->getArgOperand(0);
      const auto *index =
          llvm::dyn_cast<llvm::ConstantInt>(call->getArgOperand(1));
      if (found && index != nullptr && !llvm::isa<llvm::Constant>(pointer) &&
          index->getZExtValue() < module.options.safe->arrivals.size())
        module.arrivals.insert(
            {pointer, static_cast<unsigned>(index->getZExtValue())});
      eraseMarker(*call, pointer);
    }
    if (marker->use_empty())
      marker->eraseFromParent();
  }
  // Amendment 49: the instruction that takes the marked pointer says so.
  if (llvm::Function *marker = ir.getFunction(PositionMarker)) {
    std::vector<llvm::CallInst *> calls;
    for (llvm::User *user : marker->users())
      if (auto *call = llvm::dyn_cast<llvm::CallInst>(user);
          call != nullptr && call->getCalledFunction() == marker)
        calls.push_back(call);
    for (llvm::CallInst *call : calls) {
      // (Amendment 75: a member, by what the whole unit says of it.)
      const auto *member =
          llvm::dyn_cast<llvm::ConstantInt>(call->getArgOperand(1));
      const auto &positions = module.options.safe->storedPositions;
      const bool declared =
          member == nullptr || member->isZero() ||
          (member->getZExtValue() <= positions.size() &&
           positions[static_cast<std::size_t>(member->getZExtValue()) - 1]);
      if (found && declared)
        for (const llvm::Use &use : call->uses())
          notePosition(module, use);
      eraseMarker(*call, call->getArgOperand(0));
    }
    if (marker->use_empty())
      marker->eraseFromParent();
  }
  // RFC 0054 amendment 32: a function that is not safe gives out part of a
  // block.
  if (llvm::Function *marker = ir.getFunction(DividesMarker)) {
    std::vector<llvm::CallInst *> calls;
    for (llvm::User *user : marker->users())
      if (auto *call = llvm::dyn_cast<llvm::CallInst>(user);
          call != nullptr && call->getCalledFunction() == marker)
        calls.push_back(call);
    for (llvm::CallInst *call : calls) {
      llvm::Value *pointer = call->getArgOperand(0);
      llvm::IRBuilder<> builder(call);
      builder.CreateCall(
          module.runtime("divides", llvm::FunctionType::get(
                                        llvm::Type::getVoidTy(module.context),
                                        {module.ptr}, false)),
          {pointer});
      eraseMarker(*call, pointer);
    }
    if (marker->use_empty())
      marker->eraseFromParent();
  }
  // RFC 0056 amendment 74: the pointer in a place is null or points to an
  // object: it is read there, as an arrival.
  if (llvm::Function *marker = ir.getFunction(PlaceMarker)) {
    std::vector<llvm::CallInst *> calls;
    for (llvm::User *user : marker->users())
      if (auto *call = llvm::dyn_cast<llvm::CallInst>(user);
          call != nullptr && call->getCalledFunction() == marker)
        calls.push_back(call);
    for (llvm::CallInst *call : calls) {
      llvm::Value *place = call->getArgOperand(0);
      if (const auto *said =
              llvm::dyn_cast<llvm::ConstantInt>(call->getArgOperand(1));
          said != nullptr && found) {
        const std::uint64_t index = said->getZExtValue() & UINT32_MAX;
        llvm::IRBuilder<> builder(call);
        llvm::LoadInst *pointer = builder.CreateLoad(module.ptr, place);
        if (index < module.options.safe->arrivals.size())
          module.arrivals.insert({pointer, static_cast<unsigned>(index)});
        guardReference(module, *call, pointer, said->getZExtValue() >> 32U,
                       /*orNull=*/true);
      }
      eraseMarker(*call, place);
    }
    if (marker->use_empty())
      marker->eraseFromParent();
  }
  // RFC 0048 amendment 31: a reference is made to an object.
  for (const llvm::StringLiteral &name : {RefersMarker, HoldsMarker}) {
    llvm::Function *marker = ir.getFunction(name);
    if (marker == nullptr)
      continue;
    std::vector<llvm::CallInst *> calls;
    for (llvm::User *user : marker->users())
      if (auto *call = llvm::dyn_cast<llvm::CallInst>(user);
          call != nullptr && call->getCalledFunction() == marker)
        calls.push_back(call);
    for (llvm::CallInst *call : calls) {
      llvm::Value *pointer = call->getArgOperand(0);
      if (const auto *bytes =
              llvm::dyn_cast<llvm::ConstantInt>(call->getArgOperand(1)))
        guardReference(module, *call, pointer, bytes->getZExtValue(),
                       /*orNull=*/name == HoldsMarker);
      eraseMarker(*call, pointer);
    }
    if (marker->use_empty())
      marker->eraseFromParent();
  }
  // Amendment 29: an array a safe function converts to a pointer, or a
  // string call writes to (RFC 0037 amendment 17), is one object of its
  // bytes.
  if (llvm::Function *marker = ir.getFunction(ExtentMarker)) {
    std::vector<llvm::CallInst *> calls;
    for (llvm::User *user : marker->users())
      if (auto *call = llvm::dyn_cast<llvm::CallInst>(user);
          call != nullptr && call->getCalledFunction() == marker)
        calls.push_back(call);
    for (llvm::CallInst *call : calls) {
      llvm::Value *pointer = call->getArgOperand(0);
      auto *bytes = llvm::dyn_cast<llvm::ConstantInt>(call->getArgOperand(1));
      if (bytes == nullptr) {
        eraseMarker(*call, pointer);
        continue;
      }
      llvm::IRBuilder<> builder(call);
      llvm::CallInst *object =
          builder.CreateCall(objectMarker(module), {pointer, bytes, bytes});
      object->setDebugLoc(call->getDebugLoc());
      eraseMarker(*call, object);
    }
    if (marker->use_empty())
      marker->eraseFromParent();
  }
}

/// Whether `loop` runs nothing that may change what the records answer: it
/// calls nothing but the passes' markers, intrinsics and functions that
/// only read memory.
static bool callsNothing(const llvm::Loop &loop) {
  for (const llvm::BasicBlock *block : loop.blocks())
    for (const llvm::Instruction &instruction : *block) {
      const auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction);
      if (call == nullptr || llvm::isa<llvm::IntrinsicInst>(call) ||
          ModuleContext::markerOf(*call) || call->onlyReadsMemory())
        continue;
      const llvm::Function *callee = call->getCalledFunction();
      if (callee != nullptr && callee->getName() == BoundMarker)
        continue;
      return false;
    }
  return true;
}

/// The one pointer that `value` is made from by steps (through phis and
/// selects, null on some paths) and whose definition comes before every one
/// of them; null when there is none.
static const llvm::Value *steppedFrom(const llvm::Value *value,
                                      const llvm::DominatorTree &tree) {
  const llvm::Value *root = nullptr;
  llvm::SmallVector<const llvm::Value *, 8> work{value};
  llvm::SmallPtrSet<const llvm::Value *, 8> seen{value};
  llvm::SmallVector<const llvm::PHINode *, 4> joined;
  const auto push = [&](const llvm::Value *next) {
    if (seen.insert(next).second)
      work.push_back(next);
  };
  while (!work.empty()) {
    const llvm::Value *next = work.pop_back_val();
    if (const auto *gep = llvm::dyn_cast<llvm::GEPOperator>(next)) {
      push(gep->getPointerOperand());
    } else if (const auto *phi = llvm::dyn_cast<llvm::PHINode>(next)) {
      joined.push_back(phi);
      for (const llvm::Value *incoming : phi->incoming_values())
        push(incoming);
    } else if (const auto *select = llvm::dyn_cast<llvm::SelectInst>(next)) {
      push(select->getTrueValue());
      push(select->getFalseValue());
    } else if (!llvm::isa<llvm::ConstantPointerNull>(next)) {
      if (root != nullptr || llvm::isa<llvm::UndefValue>(next))
        return nullptr;
      root = next;
    }
  }
  const auto *made = llvm::dyn_cast_or_null<llvm::Instruction>(root);
  return made == nullptr || llvm::all_of(joined,
                                         [&](const llvm::PHINode *phi) {
                                           return tree.dominates(made, phi);
                                         })
             ? root
             : nullptr;
}

/// Amendment 49: a question about a pointer stepped from one whose bound the
/// function has asked for before has that answer: a member's cursor that a
/// loop steps, once the optimizer keeps the member in a register, is asked
/// about once. (What the function stores as a position is inside its object,
/// so the runtime would answer the same, but for the object's end, which may
/// be another's start.) The questions so answered leave `calls`.
static void joinQuestions(llvm::Function &function,
                          llvm::SmallVectorImpl<llvm::CallInst *> &calls) {
  if (calls.size() < 2)
    return;
  const llvm::DominatorTree tree(function);
  const auto alike = [](const llvm::CallInst &a, const llvm::CallInst &b) {
    const auto isString = [](const llvm::CallInst &call) {
      const auto *record =
          llvm::dyn_cast<llvm::GlobalVariable>(call.getArgOperand(2));
      const auto *fields =
          record != nullptr && record->hasInitializer()
              ? llvm::dyn_cast<llvm::ConstantStruct>(record->getInitializer())
              : nullptr;
      return fields == nullptr || !fields->getOperand(2)->isNullValue();
    };
    // (A caller may hold a row of a matrix for one, `sum(m[0], 3)`, and all of
    // it for the other, `sum(&m[0][0], 9)`.)
    return a.getArgOperand(1) == b.getArgOperand(1) &&
           a.getArgOperand(3) == b.getArgOperand(3) &&
           a.getArgOperand(4) == b.getArgOperand(4) && !isString(a) &&
           !isString(b);
  };
  llvm::SmallVector<llvm::CallInst *, 4> answered;
  for (llvm::CallInst *call : calls) {
    const llvm::Value *root = steppedFrom(call->getArgOperand(0), tree);
    if (root == nullptr)
      continue;
    const auto *const earlier =
        llvm::find_if(calls, [&](llvm::CallInst *other) {
          return other != call && !llvm::is_contained(answered, other) &&
                 other->getArgOperand(0) == root && alike(*call, *other) &&
                 tree.dominates(other, call);
        });
    if (earlier == calls.end())
      continue;
    call->replaceAllUsesWith(*earlier);
    answered.push_back(call);
  }
  llvm::erase_if(calls, [&](const llvm::CallInst *call) {
    return llvm::is_contained(answered, call);
  });
  for (llvm::CallInst *call : answered)
    call->eraseFromParent();
}

/// §2: a question in a loop that calls nothing, about a pointer the loop
/// does not change, is asked before the loop. (The optimizer moves a call
/// that reads memory out of a loop only when the loop stores nothing, and
/// no store of the program reaches the records.)
static void hoistQuestions(llvm::Function &function,
                           llvm::ArrayRef<llvm::CallInst *> calls) {
  llvm::DominatorTree tree(function);
  const llvm::LoopInfo loops(tree);
  llvm::SmallPtrSet<const llvm::Loop *, 8> quiet;
  llvm::SmallPtrSet<const llvm::Loop *, 8> noisy;
  for (llvm::CallInst *call : calls)
    for (llvm::Loop *loop = loops.getLoopFor(call->getParent());
         loop != nullptr; loop = loops.getLoopFor(call->getParent())) {
      llvm::BasicBlock *before = loop->getLoopPreheader();
      if (before == nullptr ||
          llvm::any_of(call->operands(), [&](const llvm::Use &operand) {
            const auto *made = llvm::dyn_cast<llvm::Instruction>(operand);
            return made != nullptr && loop->contains(made);
          }))
        break;
      // (Asked each time round, not on a path the loop seldom takes.)
      llvm::SmallVector<llvm::BasicBlock *, 4> latches;
      loop->getLoopLatches(latches);
      if (llvm::any_of(latches, [&](const llvm::BasicBlock *latch) {
            return !tree.dominates(call->getParent(), latch);
          }))
        break;
      if (!quiet.contains(loop)) {
        if (noisy.contains(loop) || !callsNothing(*loop)) {
          noisy.insert(loop);
          break;
        }
        quiet.insert(loop);
      }
      call->moveBefore(before->getTerminator()->getIterator());
    }
}

namespace {
/// The last answer that the questions about one declaration got: its start,
/// its bytes, and how many blocks had ended.
struct LastAnswer {
  llvm::AllocaInst *low;
  llvm::AllocaInst *size;
  llvm::AllocaInst *ended;
};
} // namespace

/// What a question asks about: its element's layout, and the text of the
/// declaration its pointer was read from.
using QuestionSubject = std::pair<const llvm::Value *, const llvm::Value *>;

/// The subject of `call`, when its answer is one for every element of the run
/// it gives. (A string's end moves with its zero byte.)
static std::optional<QuestionSubject> subjectOf(const llvm::CallInst &call) {
  const auto *held = llvm::dyn_cast<llvm::ConstantInt>(call.getArgOperand(3));
  const auto *record =
      llvm::dyn_cast<llvm::GlobalVariable>(call.getArgOperand(2));
  const auto *fields =
      record != nullptr && record->hasInitializer()
          ? llvm::dyn_cast<llvm::ConstantStruct>(record->getInitializer())
          : nullptr;
  if (held == nullptr || !held->isZero() || fields == nullptr ||
      !fields->getOperand(2)->isNullValue() ||
      elementSize(*call.getArgOperand(1)) == 0)
    return std::nullopt;
  llvm::SmallVector<const llvm::Value *, 4> work{fields->getOperand(4)};
  while (!work.empty()) {
    const llvm::Value *next = work.pop_back_val();
    if (llvm::isa<llvm::GlobalVariable>(next) && next != record)
      return QuestionSubject{call.getArgOperand(1), next};
    if (const auto *expression = llvm::dyn_cast<llvm::ConstantExpr>(next))
      work.append(expression->op_begin(), expression->op_end());
  }
  return std::nullopt;
}

static bool holdsArray(const llvm::Type *type) {
  return type->isArrayTy() ||
         (type->isStructTy() &&
          llvm::any_of(type->subtypes(), [](const llvm::Type *part) {
            return holdsArray(part);
          }));
}

namespace {
/// What an instruction may do to the answers a function has.
enum class Ending : std::uint8_t {
  None,
  /// The runtime counts it, if it does: a release, or a function of the
  /// program, whose releases are the runtime's and which counts what else
  /// may end an answer.
  Counted,
  /// It ends them.
  Certain,
};
} // namespace

/// Whether `instruction` may show the thread what another one did, or give
/// another one a block of its own.
static bool synchronizes(const llvm::Instruction &instruction) {
  llvm::AtomicOrdering ordering = llvm::AtomicOrdering::NotAtomic;
  if (const auto *load = llvm::dyn_cast<llvm::LoadInst>(&instruction))
    ordering = load->getOrdering();
  else if (const auto *store = llvm::dyn_cast<llvm::StoreInst>(&instruction))
    ordering = store->getOrdering();
  else if (const auto *fence = llvm::dyn_cast<llvm::FenceInst>(&instruction))
    ordering = fence->getOrdering();
  else if (const auto *rmw = llvm::dyn_cast<llvm::AtomicRMWInst>(&instruction))
    ordering = rmw->getOrdering();
  else if (const auto *swap =
               llvm::dyn_cast<llvm::AtomicCmpXchgInst>(&instruction))
    ordering = swap->getMergedOrdering();
  return llvm::isStrongerThanMonotonic(ordering);
}

/// Whether the runtime's function `name` allocates or releases, and so counts
/// the blocks it ends itself.
static bool keepsHeap(llvm::StringRef name) {
  static constexpr std::array<llvm::StringLiteral, 7> Prefixes = {
      "take", "give", "alloc", "calloc", "realloc", "free", "new"};
  return name.consume_front("__weavec_rt_") &&
         (name.starts_with("delete") ||
          llvm::any_of(Prefixes, [name](llvm::StringRef prefix) {
            return name.starts_with(prefix);
          }));
}

/// Whether the runtime's function `name` asks about a type, and may give a
/// block one, which it counts as an end (amendment 69).
static bool typesBlocks(llvm::StringRef name) {
  static constexpr std::array<llvm::StringLiteral, 5> Names = {
      "cast", "opens", "begins", "divides", "written"};
  return name.consume_front("__weavec_rt_") && llvm::is_contained(Names, name);
}

/// Whether the runtime's function `name` only looks, or stops the program
/// (amendment 69).
static bool onlyChecks(llvm::StringRef name) {
  static constexpr std::array<llvm::StringLiteral, 13> Names = {
      "bound",    "guard",        "guard_jump", "range",  "range_ok",
      "color_ok", "string_entry", "strlen",     "wcslen", "overlap",
      "jump",     "parts",        "lent_check"};
  return name.consume_front("__weavec_rt_") &&
         (name.ends_with("_fail") || llvm::is_contained(Names, name));
}

/// Whether the function only loads and stores at `address`, a local's: no
/// question is about a pointer into it (amendment 69: the optimizer keeps the
/// padding of a struct in such an array).
static bool onlyAccessed(const llvm::Value &address) {
  return llvm::all_of(address.users(), [&](const llvm::User *user) {
    if (const auto *store = llvm::dyn_cast<llvm::StoreInst>(user))
      return store->getValueOperand() != &address;
    return llvm::isa<llvm::LoadInst, llvm::MemIntrinsic,
                     llvm::LifetimeIntrinsic>(user) ||
           (llvm::isa<llvm::GetElementPtrInst>(user) && onlyAccessed(*user));
  });
}

/// Whether a question of this function is about `address`, a local's: about the
/// number that the function it was given to, inlined here, takes for the first
/// of an array (amendment 78).
static bool isAsked(const llvm::Value &address) {
  llvm::SmallVector<const llvm::Value *, 8> work = {&address};
  llvm::SmallPtrSet<const llvm::Value *, 8> seen;
  while (!work.empty()) {
    const llvm::Value *each = work.pop_back_val();
    if (!seen.insert(each).second)
      continue;
    for (const llvm::User *user : each->users()) {
      if (llvm::isa<llvm::GetElementPtrInst, llvm::PHINode, llvm::SelectInst,
                    llvm::CastInst>(user))
        work.push_back(user);
      else if (const auto *call = llvm::dyn_cast<llvm::CallInst>(user);
               call != nullptr && call->getCalledFunction() != nullptr &&
               call->getCalledFunction()->getName() == BoundMarker &&
               call->getArgOperand(0) == each)
        return true;
    }
  }
  return false;
}

/// Whether `call` ends the lifetime of an array that a question may have been
/// about, or of a number that one was about: its space may be another local's
/// from here (amendments 69 and 78).
static bool endsArray(const llvm::IntrinsicInst &call) {
  if (call.getIntrinsicID() != llvm::Intrinsic::lifetime_end)
    return false;
  const auto *local = llvm::dyn_cast<llvm::AllocaInst>(call.getArgOperand(0));
  return local == nullptr ||
         (!local->hasMetadata(HeldMetadata) &&
          (holdsArray(local->getAllocatedType()) ? !onlyAccessed(*local)
                                                 : isAsked(*local)));
}

/// What `instruction` may do to an answer: release its block, or let its
/// space be another local's.
static Ending endingOf(const ModuleContext &module,
                       const llvm::Instruction &instruction) {
  if (synchronizes(instruction))
    return Ending::Certain;
  const auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction);
  if (call == nullptr)
    return Ending::None;
  if (const auto *intrinsic = llvm::dyn_cast<llvm::IntrinsicInst>(call))
    return intrinsic->getIntrinsicID() == llvm::Intrinsic::stackrestore ||
                   endsArray(*intrinsic)
               ? Ending::Certain
               : Ending::None;
  if (ModuleContext::markerOf(*call) || call->onlyReadsMemory() ||
      call->hasFnAttr(llvm::Attribute::NoFree))
    return Ending::None;
  const llvm::Function *callee = call->getCalledFunction();
  if (callee == nullptr)
    return Ending::Certain;
  const llvm::StringRef name = callee->getName();
  if (keepsHeap(name) || typesBlocks(name))
    return Ending::Counted;
  if (onlyChecks(name))
    return Ending::None;
  if (ModuleContext::isRuntimeName(name) || namesStandardLibrary(name))
    return Ending::Certain;
  const std::optional<core::LibraryMatch> row =
      libraryRow(module, libraryName(name), call->arg_size());
  // (A row with a typed form allocates or releases: the runtime does.)
  return row && (row->entry == nullptr || !row->entry->typed) ? Ending::Certain
                                                              : Ending::Counted;
}

/// Amendment 51: a library's function may have waited for another thread, which
/// released a block, or given it one. The callers of the function that called
/// it do not see that, so it is counted.
static void countEnds(ModuleContext &module, llvm::Function &function) {
  llvm::SmallVector<llvm::Instruction *, 8> ends;
  for (llvm::Instruction &instruction : llvm::instructions(function)) {
    const auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction);
    const llvm::Function *callee =
        call != nullptr ? call->getCalledFunction() : nullptr;
    if (synchronizes(instruction) ||
        (callee != nullptr && !llvm::isa<llvm::IntrinsicInst>(call) &&
         callee->isDeclaration() && !call->isMustTailCall() &&
         !call->doesNotReturn() &&
         endingOf(module, instruction) == Ending::Certain))
      ends.push_back(&instruction);
  }
  for (llvm::Instruction *end : ends) {
    llvm::Instruction *after = end->getNextNode();
    if (const auto *invoke = llvm::dyn_cast<llvm::InvokeInst>(end))
      after = &*invoke->getNormalDest()->getFirstInsertionPt();
    if (after == nullptr)
      continue;
    llvm::IRBuilder<> builder(after);
    builder.SetCurrentDebugLocation(end->getDebugLoc());
    llvm::Value *word = heldWord(module, builder, EndedField);
    builder.CreateStore(builder.CreateAdd(builder.CreateLoad(module.i64, word),
                                          builder.getInt64(1)),
                        word);
  }
}

/// Amendment 51: the function keeps the last answer about a declaration while
/// no block ended, and asks again only about a pointer that is not to an
/// element of that run. An interpreter's
/// instruction pointer and stack, or a parser's cursor, are read from their
/// struct at each step, and each read was a question.
static void keepAnswers(ModuleContext &module, llvm::Function &function,
                        llvm::ArrayRef<llvm::CallInst *> calls) {
  if (function.hasOptNone() || calls.empty())
    return;
  llvm::DominatorTree tree(function);
  const llvm::LoopInfo loops(tree);
  llvm::MapVector<QuestionSubject, llvm::SmallVector<llvm::CallInst *, 4>>
      subjects;
  for (llvm::CallInst *call : calls)
    if (const auto subject = subjectOf(*call))
      subjects[*subject].push_back(call);
  // (One question, asked once.)
  subjects.remove_if([&](const auto &subject) {
    return subject.second.size() == 1 &&
           loops.getLoopFor(subject.second.front()->getParent()) == nullptr;
  });
  if (subjects.empty())
    return;
  llvm::SmallVector<llvm::Instruction *, 8> ends;
  bool counted = false;
  for (llvm::Instruction &instruction : llvm::instructions(function)) {
    const Ending ending = endingOf(module, instruction);
    if (ending == Ending::Certain)
      ends.push_back(&instruction);
    counted = counted || ending == Ending::Counted;
  }
  llvm::IRBuilder<> entry(&*function.getEntryBlock().getFirstInsertionPt());
  llvm::Type *word = module.i64;
  llvm::SmallVector<llvm::AllocaInst *, 8> locals;
  for (auto &[subject, questions] : subjects) {
    const LastAnswer last = {.low = entry.CreateAlloca(word),
                             .size = entry.CreateAlloca(word),
                             .ended = entry.CreateAlloca(word)};
    for (llvm::AllocaInst *local : {last.low, last.size, last.ended}) {
      entry.CreateStore(entry.getInt64(0), local);
      locals.push_back(local);
    }
    for (llvm::Instruction *end : ends)
      llvm::IRBuilder<>(end).CreateStore(entry.getInt64(0), last.size);
    const std::uint64_t each = elementSize(*subject.first);
    for (llvm::CallInst *call : questions) {
      llvm::IRBuilder<> builder(call);
      builder.SetCurrentDebugLocation(call->getDebugLoc());
      llvm::Value *offset = builder.CreateSub(
          builder.CreatePtrToInt(call->getArgOperand(0), word),
          builder.CreateLoad(word, last.low));
      llvm::Value *other =
          builder.CreateICmpUGE(offset, builder.CreateLoad(word, last.size));
      if (each != 1)
        other =
            builder.CreateOr(other, builder.CreateIsNotNull(builder.CreateURem(
                                        offset, builder.getInt64(each))));
      llvm::Value *ended = nullptr;
      if (counted) {
        ended = builder.CreateLoad(word, heldWord(module, builder, EndedField));
        other = builder.CreateOr(
            other,
            builder.CreateICmpNE(ended, builder.CreateLoad(word, last.ended)));
      }
      llvm::Instruction *then = llvm::SplitBlockAndInsertIfThen(
          other, call->getIterator(), /*Unreachable=*/false,
          llvm::MDBuilder(module.context).createUnlikelyBranchWeights());
      llvm::Value *answer = llvm::PoisonValue::get(call->getType());
      builder.SetInsertPoint(call);
      llvm::Value *low = builder.CreateLoad(word, last.low);
      answer = builder.CreateInsertValue(answer, low, 0);
      answer = builder.CreateInsertValue(
          answer, builder.CreateAdd(low, builder.CreateLoad(word, last.size)),
          1);
      call->replaceAllUsesWith(answer);
      call->moveBefore(then->getIterator());
      llvm::IRBuilder<> asked(then);
      llvm::Value *found = asked.CreateExtractValue(call, 0);
      asked.CreateStore(found, last.low);
      asked.CreateStore(
          asked.CreateSub(asked.CreateExtractValue(call, 1), found), last.size);
      if (ended != nullptr)
        asked.CreateStore(ended, last.ended);
    }
  }
  tree.recalculate(function);
  llvm::PromoteMemToReg(locals, tree);
}

/// Whether `instruction` ends the scope of a local that the thread records:
/// another of another type may be there afterwards.
static bool endsRecorded(const llvm::Instruction &instruction) {
  const auto *call = llvm::dyn_cast<llvm::IntrinsicInst>(&instruction);
  if (call == nullptr ||
      call->getIntrinsicID() != llvm::Intrinsic::lifetime_end)
    return false;
  const auto *local = llvm::dyn_cast<llvm::AllocaInst>(call->getArgOperand(0));
  return local == nullptr ||
         llvm::any_of(local->users(), [](const llvm::User *user) {
           const auto *push = llvm::dyn_cast<llvm::CallInst>(user);
           return push != nullptr && push->getCalledFunction() != nullptr &&
                  push->getCalledFunction()->getName() == PushName;
         });
}

/// RFC 0054 amendment 53: the function keeps the last answer that a checked
/// conversion to one type got while no block ended: a scanner converts its
/// `struct encoding *` to the larger struct that it is a part of for each byte.
static void keepCasts(ModuleContext &module, llvm::Function &function) {
  if (function.hasOptNone())
    return;
  llvm::MapVector<const llvm::Value *, llvm::SmallVector<llvm::CallInst *, 4>>
      types;
  for (llvm::Instruction &instruction : llvm::instructions(function))
    if (auto *call = llvm::dyn_cast<llvm::CallInst>(&instruction);
        call != nullptr && call->getCalledFunction() != nullptr &&
        call->getCalledFunction()->getName() == "__weavec_rt_cast")
      types[call->getArgOperand(1)].push_back(call);
  if (types.empty())
    return;
  llvm::DominatorTree tree(function);
  const llvm::LoopInfo loops(tree);
  types.remove_if([&](const auto &type) {
    return type.second.size() == 1 &&
           loops.getLoopFor(type.second.front()->getParent()) == nullptr;
  });
  if (types.empty())
    return;
  llvm::SmallVector<llvm::Instruction *, 8> ends;
  for (llvm::Instruction &instruction : llvm::instructions(function))
    if (endingOf(module, instruction) == Ending::Certain ||
        endsRecorded(instruction))
      ends.push_back(&instruction);
  llvm::IRBuilder<> entry(&*function.getEntryBlock().getFirstInsertionPt());
  llvm::SmallVector<llvm::AllocaInst *, 8> locals;
  const auto local = [&](llvm::Type *type) {
    llvm::AllocaInst *made = entry.CreateAlloca(type);
    entry.CreateStore(llvm::Constant::getNullValue(type), made);
    locals.push_back(made);
    return made;
  };
  for (const auto &[type, calls] : types) {
    // (No object is at null: nothing was asked yet.)
    llvm::AllocaInst *object = local(module.ptr);
    llvm::AllocaInst *extent = local(module.i64);
    llvm::AllocaInst *count = local(module.i64);
    for (llvm::Instruction *end : ends)
      llvm::IRBuilder<>(end).CreateStore(
          llvm::ConstantPointerNull::get(module.ptr), object);
    for (llvm::CallInst *call : calls) {
      llvm::IRBuilder<> builder(call);
      builder.SetCurrentDebugLocation(call->getDebugLoc());
      llvm::Value *other = builder.CreateOr(
          builder.CreateICmpNE(call->getArgOperand(0),
                               builder.CreateLoad(module.ptr, object)),
          builder.CreateICmpNE(
              builder.CreateLoad(module.i64,
                                 heldWord(module, builder, EndedField)),
              builder.CreateLoad(module.i64, count)));
      llvm::Instruction *then = llvm::SplitBlockAndInsertIfThen(
          other, call->getIterator(), /*Unreachable=*/false,
          llvm::MDBuilder(module.context).createUnlikelyBranchWeights());
      builder.SetInsertPoint(call);
      call->replaceAllUsesWith(builder.CreateLoad(module.i64, extent));
      call->moveBefore(then->getIterator());
      llvm::IRBuilder<> asked(then);
      asked.CreateStore(call->getArgOperand(0), object);
      asked.CreateStore(call, extent);
      // (The conversion may have given the block its type: read afterwards.)
      asked.CreateStore(
          asked.CreateLoad(module.i64, heldWord(module, asked, EndedField)),
          count);
    }
  }
  tree.recalculate(function);
  llvm::PromoteMemToReg(locals, tree);
}

void expandBounds(ModuleContext &module, llvm::Module &ir) {
  for (llvm::Function &function : ir)
    if (!skips(function)) {
      countEnds(module, function);
      keepCasts(module, function);
    }
  llvm::Function *marker = ir.getFunction(BoundMarker);
  if (marker == nullptr)
    return;
  std::vector<llvm::CallInst *> calls;
  for (llvm::User *user : marker->users())
    if (auto *call = llvm::dyn_cast<llvm::CallInst>(user);
        call != nullptr && call->getCalledFunction() == marker)
      calls.push_back(call);
  {
    llvm::MapVector<llvm::Function *, llvm::SmallVector<llvm::CallInst *, 4>>
        byFunction;
    for (llvm::CallInst *call : calls)
      byFunction[call->getFunction()].push_back(call);
    calls.clear();
    for (auto &[function, each] : byFunction) {
      joinQuestions(*function, each);
      hoistQuestions(*function, each);
      keepAnswers(module, *function, each);
      calls.insert(calls.end(), each.begin(), each.end());
    }
  }
  llvm::FunctionCallee ask = module.boundFunction();
  for (llvm::CallInst *call : calls) {
    llvm::Value *heldLow = call->getArgOperand(3);
    llvm::Value *heldHigh = call->getArgOperand(4);
    const auto *none = llvm::dyn_cast<llvm::ConstantInt>(heldLow);
    llvm::IRBuilder<> builder(call);
    builder.SetCurrentDebugLocation(call->getDebugLoc());
    const std::array<llvm::Value *, 3> arguments = {
        call->getArgOperand(0), call->getArgOperand(1), call->getArgOperand(2)};
    // Nothing was held: the runtime's records answer.
    if (none != nullptr && none->isZero()) {
      llvm::CallInst *asked = builder.CreateCall(ask, arguments);
      asked->takeName(call);
      eraseMarker(*call, asked);
      continue;
    }
    // §6: the bound the caller held, unless its element is zero.
    llvm::Value *held = builder.CreateICmpNE(
        heldLow, llvm::ConstantInt::get(module.i64, 0), "weavec.held");
    llvm::BasicBlock *before = call->getParent();
    llvm::Instruction *then = llvm::SplitBlockAndInsertIfThen(
        builder.CreateNot(held), call->getIterator(), /*Unreachable=*/false,
        llvm::MDBuilder(module.context).createUnlikelyBranchWeights());
    llvm::IRBuilder<> slow(then);
    slow.SetCurrentDebugLocation(call->getDebugLoc());
    llvm::CallInst *asked = slow.CreateCall(ask, arguments);
    llvm::Value *askedLow = slow.CreateExtractValue(asked, 0);
    llvm::Value *askedHigh = slow.CreateExtractValue(asked, 1);
    llvm::IRBuilder<> join(call);
    join.SetCurrentDebugLocation(call->getDebugLoc());
    llvm::PHINode *low = join.CreatePHI(module.i64, 2);
    llvm::PHINode *high = join.CreatePHI(module.i64, 2);
    low->addIncoming(heldLow, before);
    low->addIncoming(askedLow, then->getParent());
    high->addIncoming(heldHigh, before);
    high->addIncoming(askedHigh, then->getParent());
    llvm::Value *answer = llvm::PoisonValue::get(call->getType());
    answer = join.CreateInsertValue(answer, low, 0);
    answer = join.CreateInsertValue(answer, high, 1);
    eraseMarker(*call, answer);
  }
  if (marker->use_empty())
    marker->eraseFromParent();
}

void dropObjects(const llvm::Module &ir) {
  llvm::Function *marker = ir.getFunction(ObjectMarker);
  if (marker == nullptr)
    return;
  std::vector<llvm::CallInst *> calls;
  for (llvm::User *user : marker->users())
    if (auto *call = llvm::dyn_cast<llvm::CallInst>(user))
      calls.push_back(call);
  for (llvm::CallInst *call : calls)
    eraseMarker(*call, call->getArgOperand(0));
  if (marker->use_empty())
    marker->eraseFromParent();
}

llvm::Value *checkedExtent(llvm::Value &value) {
  const auto *call = llvm::dyn_cast<llvm::CallInst>(&value);
  if (call == nullptr || call->getCalledFunction() == nullptr ||
      call->getCalledFunction()->getName() != ObjectMarker)
    return nullptr;
  return call->getArgOperand(2);
}

std::optional<std::uint64_t> checkedObject(const llvm::Value &value) {
  const auto *call = llvm::dyn_cast<llvm::CallInst>(&value);
  if (call == nullptr || call->getCalledFunction() == nullptr ||
      call->getCalledFunction()->getName() != ObjectMarker)
    return std::nullopt;
  const auto *size = llvm::dyn_cast<llvm::ConstantInt>(call->getArgOperand(1));
  return size != nullptr ? std::optional(size->getZExtValue()) : std::nullopt;
}

/// The text of a `llvm.var.annotation`.
static llvm::StringRef varAnnotation(const llvm::IntrinsicInst &call) {
  const auto *global = llvm::dyn_cast<llvm::GlobalVariable>(
      call.getArgOperand(1)->stripPointerCasts());
  if (global == nullptr || !global->hasInitializer())
    return {};
  const auto *text =
      llvm::dyn_cast<llvm::ConstantDataArray>(global->getInitializer());
  return text != nullptr && text->isCString() ? text->getAsCString()
                                              : llvm::StringRef();
}

void recordLocals(ModuleContext &module, llvm::Function &function) {
  std::vector<llvm::IntrinsicInst *> marks;
  for (llvm::Instruction &instruction : llvm::instructions(function))
    if (auto *intrinsic = llvm::dyn_cast<llvm::IntrinsicInst>(&instruction);
        intrinsic != nullptr &&
        intrinsic->getIntrinsicID() == llvm::Intrinsic::var_annotation &&
        varAnnotation(*intrinsic) == RecordedAnnotation)
      marks.push_back(intrinsic);
  if (marks.empty())
    return;
  const SafeUnit *unit = module.options.safe.get();
  for (llvm::IntrinsicInst *mark : marks) {
    auto *alloca = llvm::dyn_cast<llvm::AllocaInst>(
        mark->getArgOperand(0)->stripPointerCasts());
    std::int64_t index = -1;
    if (const auto *global = llvm::dyn_cast<llvm::GlobalVariable>(
            mark->getArgOperand(4)->stripPointerCasts());
        global != nullptr && global->hasInitializer())
      if (const auto *value = llvm::dyn_cast<llvm::ConstantInt>(
              global->getInitializer()->getAggregateElement(0U)))
        index = value->getSExtValue();
    mark->eraseFromParent();
    if (alloca == nullptr || unit == nullptr || index < 0 ||
        static_cast<std::size_t>(index) >= unit->recordedLocals.size() ||
        !(isSafe(module, function) || definesSafe(module, function)))
      continue;
    llvm::Constant *layout = layoutGlobal(
        module, unit->recordedLocals[static_cast<std::size_t>(index)]);
    if (layout == nullptr)
      continue;
    llvm::FunctionCallee push = module.runtime(
        "frame_push",
        llvm::FunctionType::get(module.i32,
                                {module.ptr, module.ptr, module.i64}, false));
    const std::uint64_t bytes = alloca->getAllocationSize(module.layout)
                                    .value_or(llvm::TypeSize::getFixed(0))
                                    .getFixedValue();
    llvm::FunctionCallee pop = module.runtime(
        "frame_pop",
        llvm::FunctionType::get(llvm::Type::getVoidTy(module.context),
                                {module.i32}, false));
    // The depth to pop back to, kept beside the function's locals.
    llvm::IRBuilder<> entry(&*function.getEntryBlock().getFirstInsertionPt());
    llvm::AllocaInst *depth =
        entry.CreateAlloca(module.i32, nullptr, alloca->getName() + ".record");
    entry.CreateStore(llvm::ConstantInt::getAllOnesValue(module.i32), depth);
    std::vector<llvm::IntrinsicInst *> starts;
    std::vector<llvm::IntrinsicInst *> ends;
    for (llvm::User *user : alloca->users())
      if (auto *intrinsic = llvm::dyn_cast<llvm::IntrinsicInst>(user)) {
        if (intrinsic->getIntrinsicID() == llvm::Intrinsic::lifetime_start)
          starts.push_back(intrinsic);
        else if (intrinsic->getIntrinsicID() == llvm::Intrinsic::lifetime_end)
          ends.push_back(intrinsic);
      }
    const auto pushAt = [&](llvm::Instruction *after) {
      llvm::IRBuilder<> builder(after);
      builder.CreateStore(
          builder.CreateCall(push, {alloca, layout,
                                    llvm::ConstantInt::get(module.i64, bytes)}),
          depth);
    };
    const auto popAt = [&](llvm::Instruction *before) {
      llvm::IRBuilder<> builder(before);
      builder.CreateCall(pop, {builder.CreateLoad(module.i32, depth)});
    };
    if (starts.empty())
      pushAt(alloca->getNextNode() == depth
                 ? depth->getNextNode()->getNextNode()
                 : alloca->getNextNode());
    for (llvm::IntrinsicInst *start : starts)
      pushAt(start->getNextNode());
    for (llvm::IntrinsicInst *end : ends)
      popAt(end);
    for (llvm::BasicBlock &block : function)
      if (llvm::isa<llvm::ReturnInst, llvm::ResumeInst>(block.getTerminator()))
        popAt(block.getTerminator());
  }
}

/// RFC 0054 amendment 52: `call`, which records the local `address`, as the
/// runtime's `__weavec_rt_frame_push` does where the last record is of a frame
/// that still runs, on this stack: it is above the stack pointer, and near.
static void recordLocal(ModuleContext &module, llvm::CallInst &call) {
  constexpr std::uint64_t RecordBytes = 24;
  constexpr std::uint64_t Records = 1024;
  constexpr std::uint64_t Nearby = 1U << 20U;
  llvm::IRBuilder<> builder(&call);
  llvm::Value *count = heldWord(module, builder, RecordedField);
  llvm::Value *recorded = builder.CreateLoad(module.i64, count, "recorded");
  llvm::Value *next = builder.CreateGEP(
      module.i8,
      builder.CreateLoad(module.ptr, heldWord(module, builder, LocalsField)),
      builder.CreateMul(recorded, builder.getInt64(RecordBytes)), "record");
  llvm::Value *last =
      builder.CreateLoad(module.i64,
                         builder.CreateConstGEP1_64(
                             module.i8, next, std::uint64_t{0} - RecordBytes),
                         "last");
  llvm::Value *stack =
      builder.CreatePtrToInt(builder.CreateStackSave(), module.i64);
  llvm::Value *near = builder.CreateAnd(
      builder.CreateICmpULT(builder.CreateSub(last, stack),
                            builder.getInt64(Nearby)),
      builder.CreateICmpULT(recorded, builder.getInt64(Records)));
  llvm::Value *depth = builder.CreateTrunc(recorded, module.i32);
  llvm::Instruction *here = nullptr;
  llvm::Instruction *slow = nullptr;
  llvm::SplitBlockAndInsertIfThenElse(
      near, call.getIterator(), &here, &slow,
      llvm::MDBuilder(module.context).createLikelyBranchWeights());
  builder.SetInsertPoint(here);
  builder.CreateStore(call.getArgOperand(0), next);
  builder.CreateStore(call.getArgOperand(2),
                      builder.CreateConstGEP1_64(module.i8, next, 8));
  builder.CreateStore(call.getArgOperand(1),
                      builder.CreateConstGEP1_64(module.i8, next, 16));
  builder.CreateStore(builder.CreateAdd(recorded, builder.getInt64(1)), count);
  llvm::BasicBlock *after = call.getParent();
  call.moveBefore(slow->getIterator());
  builder.SetInsertPoint(after, after->getFirstInsertionPt());
  llvm::PHINode *made = builder.CreatePHI(module.i32, 2);
  call.replaceAllUsesWith(made);
  made->addIncoming(depth, here->getParent());
  made->addIncoming(&call, slow->getParent());
}

void expandRecords(ModuleContext &module, llvm::Function &function) {
  if (function.hasOptNone() || function.hasOptSize())
    return;
  std::vector<llvm::CallInst *> calls;
  for (llvm::Instruction &instruction : llvm::instructions(function))
    if (auto *call = llvm::dyn_cast<llvm::CallInst>(&instruction);
        call != nullptr && call->getCalledFunction() != nullptr &&
        (call->getCalledFunction()->getName() == PushName ||
         call->getCalledFunction()->getName() == PopName))
      calls.push_back(call);
  for (llvm::CallInst *call : calls) {
    if (call->getCalledFunction()->getName() == PushName) {
      // (A local that was placed in typed memory, or that is a coroutine's.)
      if (const auto *local = llvm::dyn_cast<llvm::AllocaInst>(
              llvm::getUnderlyingObject(call->getArgOperand(0)));
          local != nullptr && local->isStaticAlloca())
        recordLocal(module, *call);
      continue;
    }
    llvm::IRBuilder<> builder(call);
    llvm::Value *count = heldWord(module, builder, RecordedField);
    llvm::Value *now = builder.CreateLoad(module.i64, count, "recorded");
    builder.CreateStore(
        builder.CreateBinaryIntrinsic(
            llvm::Intrinsic::umin, now,
            builder.CreateZExt(call->getArgOperand(0), module.i64)),
        count);
    call->eraseFromParent();
  }
}

void noteAllocations(ModuleContext &module, llvm::Module &ir) {
  if (module.options.safe == nullptr || fastUnit(module))
    return;
  // LLVM's token pass, which instruments the functions that carry this
  // attribute, does nothing: the metadata is for the record below.
  for (llvm::Function &function : ir)
    function.removeFnAttr(llvm::Attribute::SanitizeAllocToken);
  std::vector<llvm::CallBase *> calls;
  for (llvm::Function &function : ir)
    for (llvm::Instruction &instruction : llvm::instructions(function))
      if (auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction);
          call != nullptr &&
          call->hasMetadata(llvm::LLVMContext::MD_alloc_token))
        calls.push_back(call);
  for (llvm::CallBase *call : calls) {
    const llvm::MDNode *token =
        call->getMetadata(llvm::LLVMContext::MD_alloc_token);
    call->setMetadata(llvm::LLVMContext::MD_alloc_token, nullptr);
    const auto *name =
        token->getNumOperands() != 0
            ? llvm::dyn_cast<llvm::MDString>(token->getOperand(0))
            : nullptr;
    if (name == nullptr || !call->getType()->isPointerTy() ||
        saidUntyped(module, *call) ||
        !module.options.safe->layouts.contains(name->getString()))
      continue;
    // A block an array `new` puts a cookie in records no type: its
    // elements do not begin it.
    if (arrayNew(*call) &&
        module.options.safe->cookieTypes.contains(name->getString()))
      continue;
    llvm::GlobalVariable *record = typeRecord(
        module, typeKey(module, name->getString(), false), name->getString());
    llvm::Instruction *after = nullptr;
    if (auto *invoke = llvm::dyn_cast<llvm::InvokeInst>(call)) {
      llvm::BasicBlock *edge =
          llvm::SplitEdge(invoke->getParent(), invoke->getNormalDest());
      after = &*edge->getFirstInsertionPt();
    } else {
      after = call->getNextNode();
    }
    llvm::IRBuilder<> builder(after);
    builder.SetCurrentDebugLocation(call->getDebugLoc());
    builder.CreateCall(
        module.runtime("note_type", llvm::FunctionType::get(
                                        llvm::Type::getVoidTy(module.context),
                                        {module.ptr, module.ptr}, false)),
        {call, record});
  }
}

} // namespace weavec::frontend::guard

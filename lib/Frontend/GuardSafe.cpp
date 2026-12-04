//===- GuardSafe.cpp - Safe functions' bounds -----------------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0041 §4–§8, as amended. In a safe function, before the optimizer:
//
//   1. its locals that can live in registers are promoted, and its address
//      arithmetic loses `inbounds`, so that no check below reads a value
//      the optimizer may treat as poison;
//   2. a local whose address may outlive its scope (stored in memory,
//      returned, passed to an escaping parameter, kept through a
//      `lifetimebound` result, or used where the local may be out of scope)
//      is allocated from the runtime's heap for the scope instead (§6);
//   3. GuardInsert guards it as any function;
//   4. its bounded pointer parameters are validated at entry against the
//      shadow (a range or string guard) and escaping ones tested not to
//      point into the stack (§5);
//   5. each guard whose pointer derives, through arithmetic, phis and
//      selects, from a root with known bounds (a validated parameter, a
//      local, a global the unit defines, an allocation, a call whose result
//      the table bounds) is replaced by a comparison against the bounds:
//      `pointer-out-of-bounds` when it fails. Verify mode keeps the guard as
//      its monitor, and `-fweavec-safe-checks=full` keeps it as a guard.
//
// Every other access keeps its guard: a pointer loaded from memory or
// returned by a call the table does not bound is checked against the
// shadow, as in guarded code.
//
//===----------------------------------------------------------------------===//

#include "GuardPassImpl.h"
#include "weavec/Core/LibrarySpec.h"
#include "weavec/Frontend/SafeCheck.h"

#include "llvm/Analysis/TargetLibraryInfo.h"
#include "llvm/Analysis/ValueTracking.h"
#include "llvm/IR/DIBuilder.h"
#include "llvm/IR/DiagnosticInfo.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/GetElementPtrTypeIterator.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/MDBuilder.h"
#include "llvm/IR/Operator.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"
#include "llvm/Transforms/Utils/PromoteMemToReg.h"

namespace weavec::frontend::guard {

// RFC 0043 G7: measures what the reference tests cost (`-mllvm
// -weavec-reference-tests=0`); not a user's switch.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static llvm::cl::opt<bool> referenceTests("weavec-reference-tests",
                                          llvm::cl::init(true),
                                          llvm::cl::Hidden);

/// Amendment 18: a safe function with validated parameters is split into
/// its body (internal, `weavec-safe-body` naming the public symbol) and an
/// entry with the public symbol that validates them and calls the body.
static constexpr llvm::StringLiteral BodyAttribute = "weavec-safe-body";
static constexpr llvm::StringLiteral EntryAttribute = "weavec-safe-entry";

/// The table's entry for `function`, a body by its public symbol.
static const FunctionBounds *tableOf(const ModuleContext &module,
                                     const llvm::Function &function) {
  if (module.options.safe == nullptr)
    return nullptr;
  if (function.hasFnAttribute(BodyAttribute))
    return module.options.safe->find(
        function.getFnAttribute(BodyAttribute).getValueAsString());
  return module.options.safe->find(function.getName());
}

bool isSafe(const ModuleContext &module, const llvm::Function &function) {
  if (module.options.safe == nullptr || function.hasFnAttribute(EntryAttribute))
    return false;
  return function.hasFnAttribute(BodyAttribute) ||
         module.options.safe->isSafe(function.getName());
}

/// The table's entry for the function `call` calls directly, or null.
static const FunctionBounds *calleeBounds(const ModuleContext &module,
                                          const llvm::CallBase &call) {
  const llvm::Function *callee = call.getCalledFunction();
  if (callee == nullptr)
    return nullptr;
  return tableOf(module, *callee);
}

/// Whether a parameter's bytes are checked against the shadow at entry.
static bool validated(const PointerBounds &bounds) {
  return bounds.kind == PointerBounds::Kind::Counted ||
         bounds.kind == PointerBounds::Kind::Ended;
}

/// RFC 0042 §6: in a typed unit, a single pointer of known size and a
/// string are checked at the entry too, so that the body believes them.
static bool typedValidated(const PointerBounds &bounds) {
  return validated(bounds) ||
         (bounds.kind == PointerBounds::Kind::Single &&
          bounds.pointeeSize != 0) ||
         bounds.kind == PointerBounds::Kind::NullTerminated;
}

/// Whether a typed function's callers call its body: it takes or returns a
/// pointer (a typed unit's other units bind to the body by this rule too).
static bool hasTypedBody(const FunctionBounds &table) {
  return table.result.kind != PointerBounds::Kind::None ||
         llvm::any_of(table.parameters, [](const PointerBounds &bounds) {
           return bounds.kind != PointerBounds::Kind::None;
         });
}

/// `count` elements of `element` bytes; in a typed unit saturated, so that
/// a count whose bytes overflow cannot pass a check (RFC 0042 §7: the index
/// form compares the count itself).
static llvm::Value *timesElement(const ModuleContext &module,
                                 llvm::IRBuilder<> &builder, llvm::Value *count,
                                 std::uint64_t element) {
  llvm::Value *size = llvm::ConstantInt::get(module.i64, element);
  if (element == 1)
    return builder.CreateMul(count, size);
  llvm::Value *product = builder.CreateBinaryIntrinsic(
      llvm::Intrinsic::umul_with_overflow, count, size);
  return builder.CreateSelect(builder.CreateExtractValue(product, 1),
                              llvm::Constant::getAllOnesValue(module.i64),
                              builder.CreateExtractValue(product, 0));
}

/// The count `bounds` gives (a counted pointer's), as an i64, a negative
/// signed count 0; null when it gives none.
static llvm::Value *boundCount(const ModuleContext &module,
                               const PointerBounds &bounds,
                               llvm::IRBuilder<> &builder,
                               llvm::ArrayRef<llvm::Value *> arguments) {
  if (bounds.kind != PointerBounds::Kind::Counted)
    return nullptr;
  // RFC 0047 §1.4: a member function's result, counted by its object's
  // member, read where the bounds are made.
  if (bounds.count < 0 && bounds.memberOffset >= 0) {
    const std::uint64_t width = bounds.memberWidth;
    if (arguments.empty() || !arguments[0]->getType()->isPointerTy() ||
        (width != 1 && width != 2 && width != 4 && width != 8))
      return nullptr;
    llvm::Value *count = builder.CreateLoad(
        llvm::IntegerType::get(module.context,
                               static_cast<unsigned>(width * 8)),
        builder.CreateGEP(
            module.i8, arguments[0],
            llvm::ConstantInt::get(
                module.i64, static_cast<std::uint64_t>(bounds.memberOffset))),
        "weavec.member.count");
    return bounds.countSigned
               ? builder.CreateBinaryIntrinsic(
                     llvm::Intrinsic::smax,
                     builder.CreateSExtOrTrunc(count, module.i64),
                     llvm::ConstantInt::get(module.i64, 0))
               : builder.CreateZExtOrTrunc(count, module.i64);
  }
  if (bounds.count < 0)
    return llvm::ConstantInt::get(module.i64, bounds.constant);
  if (static_cast<std::size_t>(bounds.count) >= arguments.size())
    return nullptr;
  llvm::Value *value = arguments[static_cast<std::size_t>(bounds.count)];
  if (!value->getType()->isIntegerTy())
    return nullptr;
  return bounds.countSigned ? builder.CreateBinaryIntrinsic(
                                  llvm::Intrinsic::smax,
                                  builder.CreateSExtOrTrunc(value, module.i64),
                                  llvm::ConstantInt::get(module.i64, 0))
                            : builder.CreateZExtOrTrunc(value, module.i64);
}

/// The bytes `bounds` gives `pointer`, with `arguments` the values of the
/// parameters it names; null when it gives none.
static llvm::Value *boundBytes(const ModuleContext &module,
                               const PointerBounds &bounds,
                               llvm::Value *pointer, llvm::IRBuilder<> &builder,
                               llvm::ArrayRef<llvm::Value *> arguments) {
  llvm::Value *bytes = nullptr;
  if (bounds.kind == PointerBounds::Kind::Counted) {
    // A negative signed count is an empty range.
    llvm::Value *count = boundCount(module, bounds, builder, arguments);
    if (count == nullptr)
      return nullptr;
    bytes = timesElement(module, builder, count, bounds.elementSize);
  } else if (bounds.kind == PointerBounds::Kind::Ended &&
             static_cast<std::size_t>(bounds.end) < arguments.size()) {
    llvm::Value *end = builder.CreatePtrToInt(
        arguments[static_cast<std::size_t>(bounds.end)], module.i64);
    llvm::Value *start = builder.CreatePtrToInt(pointer, module.i64);
    // An end before the start is an empty range.
    bytes = builder.CreateSelect(builder.CreateICmpULT(end, start),
                                 llvm::ConstantInt::get(module.i64, 0),
                                 builder.CreateSub(end, start));
  }
  if (bytes != nullptr && bounds.orNull)
    bytes = builder.CreateSelect(builder.CreateIsNull(pointer),
                                 llvm::ConstantInt::get(module.i64, 0), bytes);
  return bytes;
}

/// A function's arguments by the table's parameter index: a hidden result
/// pointer (`sret`) is no parameter. Empty when the ABI split or merged a
/// parameter (a 16-byte struct passed in two registers on x86-64): no
/// argument is then checked or believed by its index.
static llvm::SmallVector<llvm::Value *, 8>
sourceArguments(llvm::Function &function, std::size_t count) {
  llvm::SmallVector<llvm::Value *, 8> values;
  for (llvm::Argument &argument : function.args())
    if (!argument.hasStructRetAttr())
      values.push_back(&argument);
  if (values.size() != count)
    values.clear();
  return values;
}

/// A call's arguments by its callee's parameter index (as above).
static llvm::SmallVector<llvm::Value *, 8>
sourceArguments(const llvm::CallBase &call, std::size_t count) {
  llvm::SmallVector<llvm::Value *, 8> values;
  for (unsigned i = 0; i < call.arg_size(); ++i)
    if (!call.paramHasAttr(i, llvm::Attribute::StructRet))
      values.push_back(call.getArgOperand(i));
  if (values.size() != count)
    values.clear();
  return values;
}

/// The location a function's own checks report: its first line.
static llvm::DebugLoc functionLocation(const llvm::Function &function) {
  if (llvm::DISubprogram *subprogram = function.getSubprogram())
    return llvm::DILocation::get(function.getContext(), subprogram->getLine(),
                                 0, subprogram);
  return {};
}

/// The first instruction at or after `at` that is not an alloca: code
/// inserted there keeps a block's allocas together and follows them all.
static llvm::Instruction *afterAllocas(llvm::Instruction *at) {
  while (llvm::isa<llvm::AllocaInst>(at))
    at = at->getNextNode();
  return at;
}

//===----------------------------------------------------------------------===//
// Locals placed on the heap (§6)
//===----------------------------------------------------------------------===//

/// Whether the address of `alloca` may outlive its scope.
static bool mayOutlive(const ModuleContext &module, llvm::AllocaInst &alloca,
                       Scopes &scopes) {
  llvm::SmallVector<const llvm::Value *, 16> work{&alloca};
  llvm::SmallPtrSet<const llvm::Value *, 16> seen{&alloca};
  auto derive = [&](const llvm::Value *value) {
    if (seen.insert(value).second)
      work.push_back(value);
  };
  while (!work.empty()) {
    const llvm::Value *value = work.pop_back_val();
    for (const llvm::Use &use : value->uses()) {
      const auto *user = llvm::dyn_cast<llvm::Instruction>(use.getUser());
      if (user == nullptr)
        return true;
      if (const auto *intrinsic = llvm::dyn_cast<llvm::IntrinsicInst>(user)) {
        if (intrinsic->isLifetimeStartOrEnd() ||
            intrinsic->isDebugOrPseudoInst() ||
            llvm::isa<llvm::VAStartInst, llvm::VAEndInst, llvm::VACopyInst>(
                intrinsic))
          continue;
        // Queries that keep nothing (fortification's object size).
        switch (intrinsic->getIntrinsicID()) {
        case llvm::Intrinsic::objectsize:
        case llvm::Intrinsic::is_constant:
        case llvm::Intrinsic::prefetch:
          continue;
        default:
          break;
        }
        if (llvm::isa<llvm::MemIntrinsic>(intrinsic)) {
          if (scopes.mayBeOutOfScope(alloca, *user))
            return true;
          continue;
        }
        return true;
      }
      // Address arithmetic is not a use: what uses its result is.
      if (llvm::isa<llvm::GetElementPtrInst, llvm::PHINode, llvm::SelectInst,
                    llvm::AddrSpaceCastInst>(user)) {
        derive(user);
        continue;
      }
      if (scopes.mayBeOutOfScope(alloca, *user))
        return true;
      if (llvm::isa<llvm::LoadInst, llvm::ICmpInst>(user))
        continue;
      // A pointer difference or comparison as integers: a safe function
      // cannot make the integer a pointer again (`int-to-pointer`).
      if (llvm::isa<llvm::PtrToIntInst>(user) &&
          llvm::all_of(user->users(), [](const llvm::User *inner) {
            return llvm::isa<llvm::BinaryOperator, llvm::ICmpInst>(inner);
          }))
        continue;
      if (const auto *store = llvm::dyn_cast<llvm::StoreInst>(user)) {
        if (store->getValueOperand() == value)
          return true;
        continue;
      }
      if (const auto *call = llvm::dyn_cast<llvm::CallBase>(user)) {
        if (call->isCallee(&use))
          return true;
        const unsigned index = call->getArgOperandNo(&use);
        // The callee writes its result there and keeps nothing.
        if (call->paramHasAttr(index, llvm::Attribute::StructRet))
          continue;
        const FunctionBounds *table = calleeBounds(module, *call);
        // An argument the table cannot place may escape.
        if (table != nullptr && !table->parameters.empty() &&
            sourceArguments(*call, table->parameters.size()).empty())
          return true;
        std::size_t source = index;
        for (unsigned i = 0; i < index; ++i)
          if (call->paramHasAttr(i, llvm::Attribute::StructRet))
            --source;
        if (table != nullptr && source < table->parameters.size()) {
          const PointerBounds &parameter = table->parameters[source];
          if (parameter.escapes)
            return true;
          if (parameter.lifetimeBound)
            derive(call);
        }
        continue;
      }
      // A return, ptrtoint, an atomic operation's operand and the rest.
      return true;
    }
  }
  return false;
}

/// The name a remark gives a local.
static std::string localName(const llvm::AllocaInst &alloca) {
  if (alloca.hasName())
    return alloca.getName().str();
  return "a local";
}

/// Replaces `alloca` by a block of the runtime's heap for each of its
/// scopes, released when the scope (or the function) ends. RFC 0048 §5.1:
/// in a fast unit, a block of the pool of the local's type, `type` (its
/// IR type's name when empty), which a release returns there.
static void placeOnHeap(ModuleContext &module, llvm::Function &function,
                        llvm::AllocaInst &alloca, llvm::StringRef type = {}) {
  llvm::LLVMContext &context = module.context;
  const std::uint64_t alignment = alloca.getAlign().value();
  std::string name = type.str();
  if (fastUnit(module) && name.empty()) {
    llvm::raw_string_ostream text(name);
    alloca.getAllocatedType()->print(text);
  }
  // A type its name does not tell from another of the unit's is not typed.
  const bool typed =
      fastUnit(module) && alignment <= 16 && typeIdentified(module, name);
  llvm::FunctionCallee allocate = module.module.getOrInsertFunction(
      "calloc", module.ptr, module.i64, module.i64);
  llvm::FunctionCallee alignedAllocate = module.module.getOrInsertFunction(
      "aligned_alloc", module.ptr, module.i64, module.i64);
  llvm::FunctionCallee release = module.module.getOrInsertFunction(
      "free", llvm::Type::getVoidTy(context), module.ptr);
  llvm::GlobalVariable *record = nullptr;
  if (typed) {
    record = typeRecord(module, typeKey(module, name, /*array=*/false), name);
    // RFC 0055 §7: the short path's entry, as a `malloc` (form 0).
    allocate = module.runtime(
        "take", llvm::FunctionType::get(
                    module.ptr, {module.i64, module.ptr, module.i32}, false));
    release = module.runtime(
        "give", llvm::FunctionType::get(
                    llvm::Type::getVoidTy(context),
                    {module.ptr, module.i64, module.i32, module.ptr}, false));
  }

  llvm::IRBuilder<> entry(&*function.getEntryBlock().getFirstInsertionPt());
  llvm::AllocaInst *slot =
      entry.CreateAlloca(module.ptr, nullptr, alloca.getName() + ".heap");
  // Null from the function's start, after its allocas: every return
  // releases the slot, and a path may return without reaching the local.
  entry.SetInsertPoint(afterAllocas(slot));
  entry.CreateStore(llvm::ConstantPointerNull::get(module.ptr), slot);

  // The bytes, computed where the block is allocated.
  auto bytesAt = [&](llvm::IRBuilder<> &builder) -> llvm::Value * {
    const std::uint64_t element =
        module.layout.getTypeAllocSize(alloca.getAllocatedType())
            .getFixedValue();
    llvm::Value *count =
        builder.CreateZExtOrTrunc(alloca.getArraySize(), module.i64);
    llvm::Value *bytes =
        builder.CreateMul(count, llvm::ConstantInt::get(module.i64, element));
    // At least one byte: a zero-sized local still has an address.
    return builder.CreateBinaryIntrinsic(llvm::Intrinsic::umax, bytes,
                                         llvm::ConstantInt::get(module.i64, 1));
  };
  // RFC 0054 §1.2: a block that is not pooled still records its type.
  llvm::GlobalVariable *noted =
      !typed && !name.empty() && module.options.safe != nullptr &&
              module.options.safe->layouts.contains(name)
          ? typeRecord(module, typeKey(module, name, /*array=*/false), name)
          : nullptr;
  auto allocateAt = [&](llvm::IRBuilder<> &builder) {
    llvm::Value *bytes = bytesAt(builder);
    llvm::Value *block = nullptr;
    if (typed) {
      block = builder.CreateCall(
          allocate, {bytes, record, llvm::ConstantInt::get(module.i32, 0)});
    } else if (alignment <= 16) {
      block = builder.CreateCall(
          allocate, {llvm::ConstantInt::get(module.i64, 1), bytes});
    } else {
      auto *const align = llvm::ConstantInt::get(module.i64, alignment);
      llvm::Value *rounded = builder.CreateMul(
          builder.CreateUDiv(
              builder.CreateAdd(
                  bytes, llvm::ConstantInt::get(module.i64, alignment - 1)),
              align),
          align);
      block = builder.CreateCall(alignedAllocate, {align, rounded});
      builder.CreateMemSet(block, llvm::ConstantInt::get(module.i8, 0), rounded,
                           llvm::MaybeAlign(alignment));
    }
    if (noted != nullptr)
      builder.CreateCall(
          module.runtime("note_type", llvm::FunctionType::get(
                                          llvm::Type::getVoidTy(module.context),
                                          {module.ptr, module.ptr}, false)),
          {block, noted});
    builder.CreateStore(block, slot);
  };
  auto releaseAt = [&](llvm::IRBuilder<> &builder) {
    llvm::Value *block = builder.CreateLoad(module.ptr, slot);
    if (typed)
      builder.CreateCall(
          release, {block, llvm::ConstantInt::getAllOnesValue(module.i64),
                    llvm::ConstantInt::get(module.i32, 0),
                    module.site(builder.getCurrentDebugLocation(), SiteTyped)});
    else
      builder.CreateCall(release, {block});
    builder.CreateStore(llvm::ConstantPointerNull::get(module.ptr), slot);
  };

  std::vector<llvm::IntrinsicInst *> lifetimes;
  std::vector<llvm::Use *> uses;
  for (llvm::Use &use : alloca.uses()) {
    if (auto *intrinsic = llvm::dyn_cast<llvm::IntrinsicInst>(use.getUser());
        intrinsic != nullptr && intrinsic->isLifetimeStartOrEnd())
      lifetimes.push_back(intrinsic);
    else
      uses.push_back(&use);
  }
  const bool scoped = llvm::any_of(lifetimes, [](llvm::IntrinsicInst *i) {
    return i->getIntrinsicID() == llvm::Intrinsic::lifetime_start;
  });
  if (!scoped && alloca.isStaticAlloca()) {
    allocateAt(entry);
  } else if (!scoped) {
    // A dynamic local (an array of variable length) has no lifetime
    // markers: its block lives until the local is allocated again (a loop's
    // next iteration) or the function returns.
    llvm::IRBuilder<> builder(alloca.getNextNode());
    releaseAt(builder);
    allocateAt(builder);
  }
  for (llvm::IntrinsicInst *lifetime : lifetimes) {
    llvm::IRBuilder<> builder(lifetime);
    if (lifetime->getIntrinsicID() == llvm::Intrinsic::lifetime_start)
      allocateAt(builder);
    else
      releaseAt(builder);
  }
  for (llvm::BasicBlock &block : function)
    if (llvm::isa<llvm::ReturnInst>(block.getTerminator())) {
      llvm::IRBuilder<> builder(block.getTerminator());
      releaseAt(builder);
    }
  for (llvm::Use *use : uses) {
    auto *user = llvm::cast<llvm::Instruction>(use->getUser());
    llvm::Instruction *before = user;
    if (const auto *phi = llvm::dyn_cast<llvm::PHINode>(user))
      before = phi->getIncomingBlock(*use)->getTerminator();
    llvm::IRBuilder<> builder(before);
    use->set(builder.CreateLoad(module.ptr, slot, alloca.getName() + ".at"));
  }
  for (llvm::IntrinsicInst *lifetime : lifetimes)
    lifetime->eraseFromParent();

  const llvm::Instruction *located = &alloca;
  for (const llvm::User *user : slot->users())
    if (const auto *instruction = llvm::dyn_cast<llvm::Instruction>(user);
        instruction != nullptr && instruction->getDebugLoc()) {
      located = instruction;
      break;
    }
  llvm::OptimizationRemark remark("weavec-safe", "HeapLocal", located);
  remark << "local '" << localName(alloca)
         << "' is placed on the heap: its address may outlive its scope";
  context.diagnose(remark);
  if (module.options.ledger)
    ++module.options.ledger->placedLocals;
  alloca.eraseFromParent();
}

void placeLocals(ModuleContext &module, llvm::Function &function) {
  std::vector<std::pair<llvm::AllocaInst *, std::string>> placed;
  std::vector<llvm::IntrinsicInst *> marks;
  for (llvm::Instruction &instruction : llvm::instructions(function)) {
    auto *intrinsic = llvm::dyn_cast<llvm::IntrinsicInst>(&instruction);
    if (intrinsic == nullptr ||
        intrinsic->getIntrinsicID() != llvm::Intrinsic::var_annotation)
      continue;
    llvm::StringRef text;
    if (!llvm::getConstantStringInfo(intrinsic->getArgOperand(1), text) ||
        !text.starts_with(PlacedAnnotation))
      continue;
    marks.push_back(intrinsic);
    if (auto *alloca = llvm::dyn_cast<llvm::AllocaInst>(
            intrinsic->getArgOperand(0)->stripPointerCasts());
        alloca != nullptr && llvm::none_of(placed, [&](const auto &each) {
          return each.first == alloca;
        }))
      placed.emplace_back(
          alloca, text.drop_front(PlacedAnnotation.size()).ltrim().str());
  }
  for (llvm::IntrinsicInst *mark : marks)
    mark->eraseFromParent();
  for (auto &[alloca, type] : placed)
    placeOnHeap(module, function, *alloca, type);
}

/// RFC 0041 §5, RFC 0048 §7: an escaping parameter does not point into the
/// thread's stack: the runtime decides for an address near the stack
/// pointer, at most 64 MiB above it.
static void escapeCheck(ModuleContext &module, llvm::IRBuilder<> &builder,
                        llvm::Value *pointer, const llvm::DebugLoc &location) {
  llvm::Value *address = builder.CreatePtrToInt(pointer, module.i64);
  llvm::Function *stackSave = llvm::Intrinsic::getOrInsertDeclaration(
      &module.module, llvm::Intrinsic::stacksave, {module.ptr});
  llvm::Value *low = builder.CreateSub(
      builder.CreatePtrToInt(builder.CreateCall(stackSave), module.i64),
      llvm::ConstantInt::get(module.i64, 65536));
  llvm::Value *near = builder.CreateICmpULT(
      builder.CreateSub(address, low),
      llvm::ConstantInt::get(module.i64, std::uint64_t{64} << 20U));
  llvm::Instruction *slow = llvm::SplitBlockAndInsertIfThen(
      near, builder.GetInsertPoint(), /*Unreachable=*/false,
      llvm::MDBuilder(module.context).createUnlikelyBranchWeights());
  llvm::IRBuilder<> call(slow);
  call.CreateCall(module.escapeCheckFunction(),
                  {address, module.site(location, 0)});
  builder.SetInsertPoint(slow->getParent()->getSingleSuccessor(),
                         slow->getParent()->getSingleSuccessor()->begin());
}

/// Amendment 18: the public symbol of a safe function with validated
/// parameters becomes an entry that checks them against the shadow and
/// calls the body, which keeps the definition (internal). Every use of the
/// function in the unit (calls from guarded code, its address) now names the
/// entry; a safe caller with bounds for the arguments calls the body
/// (SafeBounds::callBody).
static void splitEntry(ModuleContext &module, llvm::Function &function) {
  const FunctionBounds *table = tableOf(module, function);
  // RFC 0048 §7: a fast C++ unit's inline functions too (one definition in
  // each unit that uses it): a unit that compiles one as guarded code emits
  // the same public symbol, so the linker may keep either, and a fast
  // unit's safe callers call the body, of a name only fast units give it.
  const bool inlined = shadowless(module) && module.options.safe->cxx &&
                       function.hasLinkOnceODRLinkage();
  // (A `musttail` call stays the caller's tail call: no entry stands
  // before it.)
  if (table == nullptr || function.isVarArg() ||
      llvm::any_of(function,
                   [](const llvm::BasicBlock &block) {
                     return block.getTerminatingMustTailCall() != nullptr;
                   }) ||
      !(function.hasExternalLinkage() || function.hasLocalLinkage() ||
        inlined) ||
      !hasTypedBody(*table) ||
      sourceArguments(function, table->parameters.size()).size() !=
          table->parameters.size())
    return;
  // RFC 0042 §6: a typed unit's body is external with its function, so
  // that typed callers in other units call it.
  const bool external = function.hasExternalLinkage();
  const std::string name = function.getName().str();
  function.setName(name + ".weavec.safe");
  llvm::Function *entry =
      llvm::Function::Create(function.getFunctionType(), function.getLinkage(),
                             function.getAddressSpace(), name, &module.module);
  entry->copyAttributesFrom(&function);
  function.replaceAllUsesWith(entry);
  if (inlined) {
    function.setVisibility(llvm::GlobalValue::HiddenVisibility);
    if (llvm::Comdat *comdat = function.getComdat()) {
      entry->setComdat(comdat);
      function.setComdat(module.module.getOrInsertComdat(function.getName()));
    }
  } else if (!external) {
    function.setLinkage(llvm::GlobalValue::InternalLinkage);
    function.setVisibility(llvm::GlobalValue::DefaultVisibility);
    function.setDLLStorageClass(llvm::GlobalValue::DefaultStorageClass);
  }
  function.addFnAttr(BodyAttribute, name);
  entry->addFnAttr(EntryAttribute);
  if (const llvm::DISubprogram *subprogram = function.getSubprogram()) {
    llvm::DIBuilder debug(module.module, /*AllowUnresolved=*/false,
                          subprogram->getUnit());
    llvm::DISubprogram *own = debug.createFunction(
        subprogram->getScope(), name, subprogram->getLinkageName(),
        subprogram->getFile(), subprogram->getLine(), subprogram->getType(),
        subprogram->getScopeLine(), llvm::DINode::FlagArtificial,
        subprogram->getSPFlags());
    entry->setSubprogram(own);
    debug.finalizeSubprogram(own);
  }
  const llvm::DebugLoc location = functionLocation(*entry);
  llvm::IRBuilder<> builder(
      llvm::BasicBlock::Create(module.context, "entry", entry));
  builder.SetCurrentDebugLocation(location);
  llvm::SmallVector<llvm::Value *, 8> arguments;
  for (llvm::Argument &argument : entry->args())
    arguments.push_back(&argument);
  llvm::CallInst *call = builder.CreateCall(&function, arguments);
  call->setCallingConv(function.getCallingConv());
  call->setAttributes(function.getAttributes());
  if (call->getType()->isVoidTy())
    builder.CreateRetVoid();
  else
    builder.CreateRet(call);
  builder.SetInsertPoint(call);
  arguments = sourceArguments(*entry, table->parameters.size());
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    const PointerBounds &parameter = table->parameters[i];
    if (parameter.escapes && arguments[i]->getType()->isPointerTy())
      escapeCheck(module, builder, arguments[i], location);
    if (!typedValidated(parameter) || !arguments[i]->getType()->isPointerTy())
      continue;
    // RFC 0042 §6: a string is scanned against the shadow once, at the
    // entry from code that is not typed. RFC 0048 §3: in a fast unit, in
    // constant time when it points into a live heap block, which ends in a
    // zero byte at the latest.
    if (parameter.kind == PointerBounds::Kind::NullTerminated) {
      const unsigned row = module.row(*entry, location, "entry", 0,
                                      LedgerRow::Outcome::Guarded, "string");
      module.insertString(builder, arguments[i],
                          llvm::Constant::getAllOnesValue(module.i64), row,
                          (parameter.orNull ? MarkerNullOk : 0) |
                              (shadowless(module) ? MarkerHeapString : 0));
      continue;
    }
    llvm::Value *bytes =
        parameter.kind == PointerBounds::Kind::Single
            ? builder.CreateSelect(
                  builder.CreateIsNull(arguments[i]),
                  llvm::ConstantInt::get(module.i64, 0),
                  llvm::ConstantInt::get(module.i64, parameter.pointeeSize))
            : boundBytes(module, parameter, arguments[i], builder, arguments);
    if (bytes == nullptr)
      continue;
    const unsigned row = module.row(*entry, location, "entry", 0,
                                    LedgerRow::Outcome::Guarded, "range");
    module.insertRange(call, arguments[i], bytes, 0, row)
        ->setDebugLoc(location);
  }
}

void prepareSafe(ModuleContext &module, llvm::Function &function) {
  {
    llvm::DominatorTree tree(function);
    std::vector<llvm::AllocaInst *> promotable;
    for (llvm::Instruction &instruction : function.getEntryBlock())
      if (auto *alloca = llvm::dyn_cast<llvm::AllocaInst>(&instruction);
          alloca != nullptr && llvm::isAllocaPromotable(alloca))
        promotable.push_back(alloca);
    if (!promotable.empty())
      llvm::PromoteMemToReg(promotable, tree);
  }
  prepareTyped(module, function);
  for (llvm::BasicBlock &block : function)
    for (llvm::Instruction &instruction : block)
      if (auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(&instruction))
        gep->setNoWrapFlags(llvm::GEPNoWrapFlags::none());
  // RFC 0047 §1.4: a C++ local stays in its frame; `escape` and the result
  // check (RFC 0045 Y4) keep its address in it.
  Scopes scopes;
  std::vector<llvm::AllocaInst *> outliving;
  for (llvm::BasicBlock &block : function)
    for (llvm::Instruction &instruction : block)
      if (auto *alloca = llvm::dyn_cast<llvm::AllocaInst>(&instruction);
          alloca != nullptr && !module.options.safe->cxx &&
          mayOutlive(module, *alloca, scopes))
        outliving.push_back(alloca);
  for (llvm::AllocaInst *alloca : outliving)
    placeOnHeap(module, function, *alloca);
  splitEntry(module, function);
}

//===----------------------------------------------------------------------===//
// Bounds (§4, §5)
//===----------------------------------------------------------------------===//

namespace {

/// [lo, hi) of a pointer value.
struct Bounds {
  llvm::Value *lo = nullptr;
  llvm::Value *hi = nullptr;
};

/// RFC 0042 §4: a root of a size the compiler knows. An access at a
/// constant offset inside it needs no check; inside its first 4 KiB when the
/// root may be null, where a null pointer's access faults.
struct ConstantSize {
  std::uint64_t bytes = 0;
  bool mayBeNull = false;
};

/// RFC 0042 §7: a counted root's count, for the comparison's index form.
struct RootCount {
  llvm::Value *count = nullptr;
  std::uint64_t elementSize = 0;
};

/// A null pointer's accesses below this fault (RFC 0037 §6).
constexpr std::uint64_t NullPage = 4096;

class SafeBounds {
public:
  SafeBounds(ModuleContext &module, llvm::Function &function)
      : module(module), function(function), table(tableOf(module, function)),
        location(functionLocation(function)) {}

  void run() {
    // The guards GuardInsert placed; the validations below are guards of
    // their own and stay.
    std::vector<llvm::CallInst *> markers;
    std::vector<llvm::CallInst *> strings;
    std::vector<llvm::CallInst *> calls;
    std::vector<llvm::StoreInst *> stores;
    std::vector<llvm::ReturnInst *> returns;
    for (llvm::Instruction &instruction : llvm::instructions(function)) {
      if (auto *call = llvm::dyn_cast<llvm::CallInst>(&instruction)) {
        const auto marker = ModuleContext::markerOf(*call);
        const llvm::Function *callee = call->getCalledFunction();
        if (marker == MarkerGuard || marker == MarkerRange)
          markers.push_back(call);
        else if (marker == MarkerString)
          strings.push_back(call);
        else if (callee != nullptr && (callee->hasFnAttribute(EntryAttribute) ||
                                       typedElsewhere(*callee)))
          calls.push_back(call);
      }
      if (auto *store = llvm::dyn_cast<llvm::StoreInst>(&instruction))
        stores.push_back(store);
      if (auto *ret = llvm::dyn_cast<llvm::ReturnInst>(&instruction))
        returns.push_back(ret);
    }
    validateParameters();
    // Before the checks below change the blocks: the strings, and the
    // bounds of each counted pointer loaded from a field, built beside its
    // count (unused ones are dead code).
    {
      findStrings(markers);
      std::vector<llvm::Instruction *> loads;
      for (llvm::Instruction &instruction : llvm::instructions(function))
        if (boundedField(&instruction) != nullptr)
          loads.push_back(&instruction);
      for (llvm::Instruction *load : loads)
        (void)boundsOf(load);
    }
    for (llvm::CallInst *marker : markers)
      bound(*marker);
    {
      for (llvm::CallInst *marker : strings)
        boundString(*marker);
      for (llvm::StoreInst *store : stores)
        convertStore(*store);
      for (llvm::ReturnInst *ret : returns)
        convertReturn(*ret);
    }
    for (llvm::CallInst *call : calls)
      callBody(*call);
    inHand();
    testReferences();
  }

  /// Whether `term` measures argument `index` as a string.
  static bool measures(const core::LibTerm &term, unsigned index) {
    if (term.kind == core::LibTerm::Kind::StringLength)
      return term.arg == index;
    return llvm::any_of(term.operands, [&](const core::LibTerm &operand) {
      return measures(operand, index);
    });
  }

  /// RFC 0048 §6.4: a read-only call of the library table that reads its
  /// pointer arguments as strings, each of which is a string position or a
  /// literal here, calls the C library: the late pass neither guards nor
  /// redirects it.
  void inHand() {
    // (Verify mode keeps the wrappers' checks.)
    if (!shadowless(module) || module.verify())
      return;
    for (llvm::Instruction &instruction : llvm::instructions(function)) {
      auto *call = llvm::dyn_cast<llvm::CallInst>(&instruction);
      const llvm::Function *callee =
          call != nullptr ? call->getCalledFunction() : nullptr;
      if (callee == nullptr || !callee->isDeclarationForLinker())
        continue;
      const std::optional<core::LibraryMatch> match =
          core::LibrarySpec::shipped().lookup(libraryName(callee->getName()),
                                              call->arg_size());
      if (!match || match->entry == nullptr || match->alias != nullptr ||
          !match->entry->wrapper ||
          match->entry->params.size() != call->arg_size())
        continue;
      bool held = true;
      for (unsigned i = 0; i < call->arg_size() && held; ++i) {
        const core::LibraryParam &param = match->entry->params[i];
        if (param.type != core::LibraryParam::Type::Pointer)
          continue;
        held = (param.access == core::LibraryParam::Access::Read ||
                param.access == core::LibraryParam::Access::None) &&
               param.effect == core::LibraryParam::Effect::Borrow &&
               (param.string || (param.bytes && measures(*param.bytes, i))) &&
               stringLike(call->getArgOperand(i));
      }
      if (held)
        call->setMetadata(InHandMetadata,
                          llvm::MDNode::get(module.context, {}));
    }
  }

private:
  ModuleContext &module;
  llvm::Function &function;
  const FunctionBounds *table;
  llvm::DebugLoc location;
  llvm::DenseMap<const llvm::Value *, Bounds> known;
  llvm::DenseMap<const llvm::Value *, bool> rootable;
  llvm::DenseMap<const llvm::Value *, ConstantSize> constantSizes;
  llvm::DenseMap<const llvm::Value *, RootCount> counts;
  /// RFC 0042 §4, §8: the values that point into a string at or before its
  /// terminator wherever they are used, and the string roots.
  llvm::DenseSet<const llvm::Value *> stringValues;
  llvm::DenseSet<const llvm::Value *> stringRoots;
  /// RFC 0048 §2.1: the reference parameters and `this`, each an object
  /// of its type (whose `dereferenceable` bytes leave out the tail a
  /// derived class may reuse).
  llvm::DenseSet<const llvm::Value *> referents;
  /// Accesses through a string that `strlen` measured where they are.
  llvm::DenseMap<const llvm::CallInst *, llvm::CallInst *> measured;
  /// The branches on an `i1` phi (a `&&` or `||`).
  llvm::SmallVector<const llvm::CondBrInst *, 8> phiBranches;

  llvm::Instruction *entryPoint() {
    return afterAllocas(&*function.getEntryBlock().getFirstInsertionPt());
  }

  llvm::Value *bytesOf(const PointerBounds &bounds, llvm::Value *pointer,
                       llvm::IRBuilder<> &builder,
                       llvm::ArrayRef<llvm::Value *> arguments) {
    return boundBytes(module, bounds, pointer, builder, arguments);
  }

  /// RFC 0042: whether `callee` is typed, so that its result keeps the
  /// bound it declares: a typed function of the unit, its entry or body, or
  /// another typed unit's body.
  bool typedCallee(const llvm::Function &callee) const {
    if (isSafe(module, callee) || callee.hasFnAttribute(EntryAttribute))
      return true;
    return callee.isDeclaration() && callee.getName().ends_with(".weavec.safe");
  }

  /// RFC 0042 §6: a function this unit declares `WEAVEC_SAFE` and does not
  /// define, whose callers call its body in its own typed unit.
  bool typedElsewhere(const llvm::Function &callee) const {
    if (!callee.isDeclaration() || callee.isVarArg())
      return false;
    const FunctionBounds *bounds = module.options.safe->find(callee.getName());
    return bounds != nullptr && bounds->declaredTyped && hasTypedBody(*bounds);
  }

  /// §5: a bounded parameter's bytes are checked against the shadow at
  /// entry, an escaping one against the stack.
  void validateParameters() {
    // RFC 0048 §2.1: a reference parameter and `this` are objects of their
    // types (Y-A1); GuardInsert believes their accesses at constant offsets,
    // and one at a computed offset (a virtual base's) keeps its guard.
    if (shadowless(module) && module.options.safe->cxx)
      for (llvm::Argument &argument : function.args())
        if (argument.getDereferenceableBytes() != 0 &&
            argument.getType()->isPointerTy())
          referents.insert(&argument);
    if (table == nullptr)
      return;
    const llvm::SmallVector<llvm::Value *, 8> arguments =
        sourceArguments(function, table->parameters.size());
    llvm::IRBuilder<> builder(entryPoint());
    builder.SetCurrentDebugLocation(location);
    const bool body = function.hasFnAttribute(BodyAttribute);
    for (std::size_t i = 0; i < arguments.size(); ++i) {
      const PointerBounds &bounds = table->parameters[i];
      llvm::Value *pointer = arguments[i];
      if (!pointer->getType()->isPointerTy())
        continue;
      // (A body's safe callers pass no stack address to it: its entry
      // checks the others.)
      if (bounds.escapes && !body)
        escapeCheck(module, builder, pointer, location);
      // RFC 0042: a typed body believes what its entry or its typed
      // callers checked: a single pointer's object, a string.
      if (body && bounds.kind == PointerBounds::Kind::Single &&
          bounds.pointeeSize != 0) {
        known[pointer] = singleBounds(builder, pointer, bounds.pointeeSize);
        continue;
      }
      if (body && bounds.kind == PointerBounds::Kind::NullTerminated) {
        stringRoots.insert(pointer);
        continue;
      }
      // A string's accesses keep their guards (amendment 13): scanning it
      // at each entry made string helpers slower than guarded code.
      if (bounds.kind == PointerBounds::Kind::NullTerminated)
        continue;
      llvm::Value *bytes = bytesOf(bounds, pointer, builder, arguments);
      if (bytes == nullptr)
        continue;
      // A null `_OR_NULL` pointer may come with any count: its count is
      // empty for the index form too. (Another counted parameter is never
      // null with a nonzero count: its entry and its typed callers check.)
      if (llvm::Value *count = boundCount(module, bounds, builder, arguments))
        counts[pointer] = {.count = bounds.orNull
                                        ? emptyIfNull(builder, pointer, count)
                                        : count,
                           .elementSize = bounds.elementSize};
      // A body's callers checked its parameters (its entry, or a safe
      // caller at the call).
      if (body) {
        known[pointer] = {.lo = pointer,
                          .hi = builder.CreateGEP(module.i8, pointer, bytes)};
        continue;
      }
      const unsigned row = module.row(function, location, "entry", 0,
                                      LedgerRow::Outcome::Guarded, "range");
      module.insertRange(&*builder.GetInsertPoint(), pointer, bytes, 0, row)
          ->setDebugLoc(location);
      known[pointer] = {.lo = pointer,
                        .hi = builder.CreateGEP(module.i8, pointer, bytes)};
    }
  }

  /// `value` (an i64 size or count), or 0 when `pointer` is null.
  llvm::Value *emptyIfNull(llvm::IRBuilder<> &builder, llvm::Value *pointer,
                           llvm::Value *value) const {
    return builder.CreateSelect(builder.CreateIsNull(pointer),
                                llvm::ConstantInt::get(module.i64, 0), value);
  }

  /// The bounds of a single pointer to `size` bytes, which may be null: a
  /// null one's are empty when an offset past the null page fits inside.
  Bounds singleBounds(llvm::IRBuilder<> &builder, llvm::Value *pointer,
                      std::uint64_t size) {
    constantSizes[pointer] = {.bytes = size, .mayBeNull = true};
    llvm::Value *hi = builder.CreateGEP(
        module.i8, pointer, llvm::ConstantInt::get(module.i64, size));
    if (size > NullPage)
      hi = builder.CreateSelect(builder.CreateIsNull(pointer), pointer, hi);
    return {.lo = pointer, .hi = hi};
  }

  /// A global's size: one the unit defines; in a typed function also an
  /// extern declared with its size (C makes the definition agree).
  std::optional<std::uint64_t> globalSize(const llvm::Value *value) const {
    if (auto size = exactSize(value, module.layout))
      return size;
    const auto *global = llvm::dyn_cast<llvm::GlobalVariable>(value);
    if (global == nullptr || !global->isDeclaration() ||
        !global->getValueType()->isSized())
      return std::nullopt;
    const std::uint64_t size =
        module.layout.getTypeAllocSize(global->getValueType()).getFixedValue();
    return size != 0 ? std::optional(size) : std::nullopt;
  }

  /// The allocation size `call` makes, from its `allocsize` attribute.
  static std::optional<std::pair<unsigned, std::optional<unsigned>>>
  allocationSize(const llvm::CallBase &call) {
    llvm::Attribute size = call.getFnAttr(llvm::Attribute::AllocSize);
    if (!size.isValid())
      return std::nullopt;
    return size.getAllocSizeArgs();
  }

  /// RFC 0042 §5: the field a typed function's pointer load reads, when it
  /// gives the pointer bounds.
  const TypedField *boundedField(const llvm::Value *value) const {
    const auto *load = llvm::dyn_cast<llvm::LoadInst>(value);
    if (load == nullptr || !load->getType()->isPointerTy())
      return nullptr;
    const TypedField *field = typedFieldOf(module, load->getPointerOperand());
    if (field == nullptr || field->count)
      return nullptr;
    if (field->field.kind == FieldBounds::Kind::Single)
      return field->field.elementSize > 0 ? field : nullptr;
    if (field->field.kind == FieldBounds::Kind::Counted &&
        module.typedState.countAt.contains(load))
      return field;
    return nullptr;
  }

  /// Whether `value` has bounds of its own: a validated parameter, a local,
  /// a global the unit defines, an allocation, or a call whose result the
  /// table bounds; in a typed function also a pointer loaded from a field
  /// whose declaration bounds it, and a call's single result. A call's
  /// bounds are computed after it, which an invoke has no place for in its
  /// block.
  bool isRoot(const llvm::Value *value) {
    // (An undefined value is an uninitialized local's, on a path that does
    // not use it.)
    if (known.contains(value) ||
        llvm::isa<llvm::ConstantPointerNull, llvm::UndefValue>(value))
      return true;
    if (const auto *alloca = llvm::dyn_cast<llvm::AllocaInst>(value))
      return alloca->getAllocatedType()->isSized();
    if (llvm::isa<llvm::GlobalVariable>(value))
      return globalSize(value).has_value();
    if (boundedField(value) != nullptr)
      return true;
    // RFC 0054 §2.2: a checked conversion's object.
    if (checkedObject(*value))
      return true;
    if (const auto *call = llvm::dyn_cast<llvm::CallInst>(value)) {
      const FunctionBounds *callee = calleeBounds(module, *call);
      if (allocationSize(*call).has_value())
        return true;
      // A count no argument can be paired with gives no bounds.
      if (callee == nullptr ||
          sourceArguments(*call, callee->parameters.size()).size() !=
              callee->parameters.size())
        return false;
      return callee->result.kind == PointerBounds::Kind::Counted ||
             (callee->result.kind == PointerBounds::Kind::Single &&
              callee->result.pointeeSize != 0);
    }
    return false;
  }

  /// What `value` derives from through arithmetic, phis and selects; empty
  /// for anything else.
  static llvm::SmallVector<const llvm::Value *, 4>
  derivedFrom(const llvm::Value *value) {
    llvm::SmallVector<const llvm::Value *, 4> from;
    if (const auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(value))
      from.push_back(gep->getPointerOperand());
    else if (const auto *phi = llvm::dyn_cast<llvm::PHINode>(value))
      from.append(phi->value_op_begin(), phi->value_op_end());
    else if (const auto *select = llvm::dyn_cast<llvm::SelectInst>(value))
      from.append({select->getTrueValue(), select->getFalseValue()});
    return from;
  }

  /// An array of at most one element (-fstrict-flex-arrays=1's flexible).
  static bool flexible(const llvm::Type *type) {
    const auto *array = llvm::dyn_cast<llvm::ArrayType>(type);
    return array != nullptr && array->getNumElements() <= 1;
  }

  /// Whether a step of `gep` selects a struct's last field that is a
  /// flexible array, followed by another step (`last`: as its last step).
  static bool trailing(const llvm::GEPOperator &gep, bool last) {
    for (auto step = llvm::gep_type_begin(gep); step != llvm::gep_type_end(gep);
         ++step) {
      const llvm::StructType *outer = step.getStructTypeOrNull();
      const auto *index = llvm::dyn_cast<llvm::ConstantInt>(step.getOperand());
      if (outer != nullptr && index != nullptr &&
          index->getZExtValue() + 1 == outer->getNumElements() &&
          flexible(outer->getElementType(
              static_cast<unsigned>(index->getZExtValue()))) &&
          (std::next(step) == llvm::gep_type_end(gep)) == last)
        return true;
    }
    return false;
  }

  static bool isDerived(const llvm::Value *value) {
    // A struct's flexible last field (`T data[]`, `T data[1]`) may run past
    // the struct: its elements keep their guards.
    if (const auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(value)) {
      const auto *field =
          llvm::dyn_cast<llvm::GEPOperator>(gep->getPointerOperand());
      if (trailing(*llvm::cast<llvm::GEPOperator>(gep), false) ||
          (field != nullptr && flexible(gep->getSourceElementType()) &&
           trailing(*field, true)))
        return false;
      for (auto type = llvm::gep_type_begin(gep);
           type != llvm::gep_type_end(gep); ++type)
        if (const auto *array =
                llvm::dyn_cast<llvm::ArrayType>(type.getIndexedType());
            array != nullptr && array->getNumElements() == 0)
          return false;
    }
    return llvm::isa<llvm::GetElementPtrInst, llvm::PHINode, llvm::SelectInst>(
        value);
  }

  /// Whether `value` derives only from roots (isRoot). Decided for all the
  /// values it derives from at once, as the greatest fixpoint over their
  /// cycles, so that no answer rests on an assumption another refutes.
  bool rooted(const llvm::Value *value) {
    if (const auto found = rootable.find(value); found != rootable.end())
      return found->second;
    llvm::SmallVector<const llvm::Value *, 16> closure;
    llvm::SmallVector<const llvm::Value *, 16> work{value};
    llvm::SmallPtrSet<const llvm::Value *, 16> seen{value};
    while (!work.empty()) {
      const llvm::Value *next = work.pop_back_val();
      closure.push_back(next);
      if (isRoot(next))
        continue;
      for (const llvm::Value *from : derivedFrom(next))
        if (!rootable.contains(from) && seen.insert(from).second)
          work.push_back(from);
    }
    for (const llvm::Value *member : closure)
      rootable[member] = isRoot(member) || isDerived(member);
    for (bool changed = true; changed;) {
      changed = false;
      for (const llvm::Value *member : closure)
        if (rootable.lookup(member) && !isRoot(member) &&
            !llvm::all_of(derivedFrom(member), [&](const llvm::Value *from) {
              return rootable.lookup(from);
            })) {
          rootable[member] = false;
          changed = true;
        }
    }
    return rootable.lookup(value);
  }

  /// The bounds of `value`, which `rooted` accepted: built from the roots
  /// (isRoot) through what it derives from.
  Bounds boundsOf(llvm::Value *value) {
    if (const auto found = known.find(value); found != known.end())
      return found->second;
    if (llvm::isa<llvm::ConstantPointerNull, llvm::UndefValue>(value)) {
      llvm::Value *null = llvm::ConstantPointerNull::get(module.ptr);
      return {.lo = null, .hi = null};
    }
    if (auto *global = llvm::dyn_cast<llvm::GlobalVariable>(value)) {
      const std::uint64_t size = *globalSize(global);
      constantSizes[value] = {.bytes = size, .mayBeNull = false};
      Bounds bounds{
          .lo = global,
          .hi = llvm::ConstantExpr::getGetElementPtr(
              module.i8, global, llvm::ConstantInt::get(module.i64, size))};
      return known[value] = bounds;
    }
    if (auto *alloca = llvm::dyn_cast<llvm::AllocaInst>(value)) {
      // After the run of allocas it is in, so that they stay together.
      llvm::IRBuilder<> builder(afterAllocas(alloca->getNextNode()));
      const std::uint64_t element =
          module.layout.getTypeAllocSize(alloca->getAllocatedType())
              .getFixedValue();
      if (const auto *constant =
              llvm::dyn_cast<llvm::ConstantInt>(alloca->getArraySize()))
        constantSizes[value] = {.bytes = element * constant->getZExtValue(),
                                .mayBeNull = false};
      llvm::Value *bytes = builder.CreateMul(
          builder.CreateZExtOrTrunc(alloca->getArraySize(), module.i64),
          llvm::ConstantInt::get(module.i64, element));
      return known[value] = {.lo = alloca,
                             .hi = builder.CreateGEP(module.i8, alloca, bytes)};
    }
    if (const TypedField *field = boundedField(value))
      return known[value] =
                 fieldBounds(*llvm::cast<llvm::LoadInst>(value), field->field);
    if (!isRoot(value)) {
      if (auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(value))
        return known[value] = boundsOf(gep->getPointerOperand());
      if (auto *phi = llvm::dyn_cast<llvm::PHINode>(value)) {
        llvm::IRBuilder<> builder(phi);
        llvm::PHINode *lo =
            builder.CreatePHI(module.ptr, phi->getNumIncomingValues());
        llvm::PHINode *hi =
            builder.CreatePHI(module.ptr, phi->getNumIncomingValues());
        known[value] = {.lo = lo, .hi = hi};
        for (unsigned i = 0; i < phi->getNumIncomingValues(); ++i) {
          const Bounds incoming = boundsOf(phi->getIncomingValue(i));
          lo->addIncoming(incoming.lo, phi->getIncomingBlock(i));
          hi->addIncoming(incoming.hi, phi->getIncomingBlock(i));
        }
        return {.lo = lo, .hi = hi};
      }
      if (auto *select = llvm::dyn_cast<llvm::SelectInst>(value)) {
        const Bounds yes = boundsOf(select->getTrueValue());
        const Bounds no = boundsOf(select->getFalseValue());
        llvm::IRBuilder<> builder(select);
        return known[value] = {.lo = builder.CreateSelect(
                                   select->getCondition(), yes.lo, no.lo),
                               .hi = builder.CreateSelect(
                                   select->getCondition(), yes.hi, no.hi)};
      }
    }
    auto *call = llvm::cast<llvm::CallInst>(value);
    llvm::IRBuilder<> builder(call->getNextNode());
    // RFC 0054 §2.2: a checked conversion's object, among the objects of its
    // type the runtime found after it (amendment 22); accesses inside the
    // one object need no check.
    if (const auto size = checkedObject(*call)) {
      constantSizes[value] = {.bytes = *size, .mayBeNull = true};
      return known[value] = {.lo = call,
                             .hi = builder.CreateGEP(module.i8, call,
                                                     checkedExtent(*call))};
    }
    llvm::Value *bytes = nullptr;
    const FunctionBounds *callee = calleeBounds(module, *call);
    const llvm::SmallVector<llvm::Value *, 8> arguments =
        callee != nullptr ? sourceArguments(*call, callee->parameters.size())
                          : llvm::SmallVector<llvm::Value *, 8>{};
    const bool trusted = call->getCalledFunction() != nullptr &&
                         typedCallee(*call->getCalledFunction());
    if (const auto size = allocationSize(*call)) {
      bytes = builder.CreateZExtOrTrunc(call->getArgOperand(size->first),
                                        module.i64);
      if (size->second)
        bytes = builder.CreateMul(
            bytes, builder.CreateZExtOrTrunc(call->getArgOperand(*size->second),
                                             module.i64));
      if (const auto *constant = llvm::dyn_cast<llvm::ConstantInt>(bytes))
        constantSizes[value] = {.bytes = constant->getZExtValue(),
                                .mayBeNull = true};
      // A failed allocation has no bytes.
      bytes =
          builder.CreateSelect(builder.CreateIsNull(call),
                               llvm::ConstantInt::get(module.i64, 0), bytes);
    } else if (callee->result.kind == PointerBounds::Kind::Single) {
      // RFC 0042 §6: the single result of a function that is not typed is
      // checked against the shadow; a typed one's checked its return.
      builder.SetCurrentDebugLocation(call->getDebugLoc());
      const Bounds bounds =
          singleBounds(builder, call, callee->result.pointeeSize);
      // RFC 0048 §7: a fast unit believes the pointer a project function
      // that is not safe returns, as it believes a reference (Y-A1).
      if (!trusted && !shadowless(module))
        guardResult(
            builder, *call,
            builder.CreateSelect(builder.CreateIsNull(call),
                                 llvm::ConstantInt::get(module.i64, 0),
                                 llvm::ConstantInt::get(
                                     module.i64, callee->result.pointeeSize)));
      return known[value] = bounds;
    } else {
      bytes = bytesOf(callee->result, call, builder, arguments);
      if (bytes == nullptr)
        bytes = llvm::ConstantInt::get(module.i64, 0);
      // A typed callee may return null with any count (its return's check
      // allows null): a null result's bounds are empty.
      {
        bytes = emptyIfNull(builder, call, bytes);
        if (llvm::Value *count =
                boundCount(module, callee->result, builder, arguments))
          counts[value] = {.count = emptyIfNull(builder, call, count),
                           .elementSize = callee->result.elementSize};
      }
      // A declared result bound is checked against the shadow, a safe
      // callee's too: no rule makes a function return what it declares
      // (a typed callee's return is checked, RFC 0042 §6).
      if (!trusted)
        guardResult(builder, *call, bytes);
    }
    return known[value] = {.lo = call,
                           .hi = builder.CreateGEP(module.i8, call, bytes)};
  }

  void guardResult(llvm::IRBuilder<> &builder, llvm::CallInst &call,
                   llvm::Value *bytes) {
    builder.SetCurrentDebugLocation(call.getDebugLoc());
    const unsigned row = module.row(function, call.getDebugLoc(), "result", 0,
                                    LedgerRow::Outcome::Guarded, "range");
    module.insertRange(&*builder.GetInsertPoint(), &call, bytes, 0, row)
        ->setDebugLoc(call.getDebugLoc());
  }

  /// RFC 0042 §5: a pointer loaded from a field, bounded as the field's
  /// declaration says, with the count read beside it; a null one's bounds
  /// are empty.
  Bounds fieldBounds(llvm::LoadInst &load, const FieldBounds &field) {
    if (field.kind == FieldBounds::Kind::Single) {
      llvm::IRBuilder<> builder(load.getNextNode());
      builder.SetCurrentDebugLocation(load.getDebugLoc());
      return singleBounds(builder, &load,
                          static_cast<std::uint64_t>(field.elementSize));
    }
    // After the count, read beside the load or (in a pair) before it.
    llvm::Value *count = module.typedState.countAt.lookup(&load);
    auto *after = llvm::dyn_cast<llvm::Instruction>(count);
    llvm::IRBuilder<> builder(after != nullptr &&
                                      after->getParent() == load.getParent() &&
                                      load.comesBefore(after)
                                  ? after->getNextNode()
                                  : load.getNextNode());
    builder.SetCurrentDebugLocation(load.getDebugLoc());
    if ((field.flags & FieldBounds::CountSigned) != 0)
      count = builder.CreateBinaryIntrinsic(
          llvm::Intrinsic::smax, count, llvm::ConstantInt::get(module.i64, 0));
    count = builder.CreateSelect(builder.CreateIsNull(&load),
                                 llvm::ConstantInt::get(module.i64, 0), count);
    counts[&load] = {.count = count,
                     .elementSize =
                         static_cast<std::uint64_t>(field.elementSize)};
    llvm::Value *bytes = timesElement(
        module, builder, count, static_cast<std::uint64_t>(field.elementSize));
    return {.lo = &load, .hi = builder.CreateGEP(module.i8, &load, bytes)};
  }

  /// RFC 0042 §8: the values that point at or before a string's terminator
  /// wherever they are used: a string root (a parameter, a field, a typed
  /// callee's result), and what is derived from one through phis, selects
  /// and steps forward by a constant, each byte stepped over tested not to
  /// be zero where the step is used (the loop's own test, in `for (; *s;
  /// s++)`). A step whose use no test covers is not one: the accesses
  /// through it keep their guards. Also the accesses that `strlen` of their
  /// string measured.
  void findStrings(llvm::ArrayRef<llvm::CallInst *> markers) {
    for (llvm::Instruction &instruction : llvm::instructions(function)) {
      if (auto *load = llvm::dyn_cast<llvm::LoadInst>(&instruction)) {
        const TypedField *field =
            load->getType()->isPointerTy()
                ? typedFieldOf(module, load->getPointerOperand())
                : nullptr;
        if (field != nullptr && !field->count &&
            field->field.kind == FieldBounds::Kind::NullTerminated)
          stringRoots.insert(load);
      } else if (auto *call = llvm::dyn_cast<llvm::CallInst>(&instruction)) {
        const llvm::Function *callee = call->getCalledFunction();
        const FunctionBounds *bounds = calleeBounds(module, *call);
        if (callee != nullptr && bounds != nullptr && typedCallee(*callee) &&
            bounds->result.kind == PointerBounds::Kind::NullTerminated)
          stringRoots.insert(call);
      }
    }
    if (stringRoots.empty())
      return;
    // Candidates: forward from the roots.
    llvm::SmallVector<const llvm::Value *, 32> work(stringRoots.begin(),
                                                    stringRoots.end());
    llvm::DenseMap<const llvm::Value *, std::uint64_t> steps;
    llvm::SmallVector<const llvm::Value *, 32> candidates;
    llvm::DenseSet<const llvm::Value *> seen(stringRoots.begin(),
                                             stringRoots.end());
    while (!work.empty()) {
      const llvm::Value *value = work.pop_back_val();
      candidates.push_back(value);
      for (const llvm::User *user : value->users()) {
        if (seen.contains(user))
          continue;
        if (const auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(user)) {
          llvm::APInt offset(64, 0);
          if (gep->getPointerOperand() != value ||
              !gep->accumulateConstantOffset(module.layout, offset) ||
              offset.isNegative() ||
              offset.getZExtValue() > (shadowless(module) ? 32U : 8U))
            continue;
          steps[gep] = offset.getZExtValue();
        } else if (!llvm::isa<llvm::PHINode, llvm::SelectInst>(user)) {
          continue;
        }
        seen.insert(user);
        work.push_back(user);
      }
    }
    llvm::DominatorTree tree(function);
    for (const llvm::BasicBlock &block : function)
      if (const auto *branch =
              llvm::dyn_cast<llvm::CondBrInst>(block.getTerminator());
          branch != nullptr && llvm::isa<llvm::PHINode>(branch->getCondition()))
        phiBranches.push_back(branch);
    for (const llvm::Value *value : candidates)
      stringValues.insert(value);
    // A step is a string position where each use it is put to is covered.
    // RFC 0048 §3: in a fast unit every step is one, the bytes it steps
    // over tested where it is made when no use is covered.
    llvm::SmallVector<llvm::GetElementPtrInst *, 8> unchecked;
    for (const auto &[value, step] : steps) {
      const auto *gep = llvm::cast<llvm::GetElementPtrInst>(value);
      for (const llvm::Use &use : gep->uses())
        if (!coveredUse(use, gep->getPointerOperand(), step, tree)) {
          if (shadowless(module))
            // The pass makes the steps it checks; they are its own.
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
            unchecked.push_back(const_cast<llvm::GetElementPtrInst *>(gep));
          else
            stringValues.erase(gep);
          break;
        }
    }
    // Phis and selects of positions only, as the greatest fixpoint.
    for (bool changed = true; changed;) {
      changed = false;
      for (const llvm::Value *value : candidates) {
        if (!stringValues.contains(value) || stringRoots.contains(value))
          continue;
        bool all = true;
        if (const auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(value))
          all = stringValues.contains(gep->getPointerOperand());
        else if (llvm::isa<llvm::PHINode, llvm::SelectInst>(value))
          all = joinsStrings(value);
        if (!all) {
          stringValues.erase(value);
          changed = true;
        }
      }
    }
    // `size_t n = strlen(s)`: an access through `s` it dominates is inside
    // [s, s + n + 1).
    const llvm::TargetLibraryInfoImpl library(module.module.getTargetTriple());
    const llvm::TargetLibraryInfo info(library);
    for (const llvm::CallInst *marker : markers) {
      llvm::Value *pointer = marker->getArgOperand(0);
      while (auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(pointer))
        pointer = gep->getPointerOperand();
      if (!stringRoots.contains(pointer) ||
          (ModuleContext::markerOf(*marker) == MarkerGuard &&
           stringValues.contains(marker->getArgOperand(0))))
        continue;
      for (llvm::User *user : pointer->users()) {
        // `strlen` itself, or the string marker GuardInsert made of it.
        auto *call = llvm::dyn_cast<llvm::CallInst>(user);
        llvm::LibFunc libraryFunction{};
        const auto *max =
            call != nullptr && ModuleContext::markerOf(*call) == MarkerString
                ? llvm::dyn_cast<llvm::ConstantInt>(call->getArgOperand(1))
                : nullptr;
        const bool length =
            call != nullptr &&
            ((max != nullptr && max->isAllOnesValue()) ||
             (call->getCalledFunction() != nullptr &&
              info.getLibFunc(*call->getCalledFunction(), libraryFunction) &&
              libraryFunction == llvm::LibFunc_strlen));
        if (length && call->getArgOperand(0) == pointer &&
            tree.dominates(call, marker)) {
          measured[marker] = call;
          break;
        }
      }
    }
    // (Last: the checks split blocks.)
    for (llvm::GetElementPtrInst *gep : unchecked)
      if (stringValues.contains(gep))
        checkStep(*gep, steps.lookup(gep));
  }

  /// RFC 0048 §3: where `gep` steps `step` bytes from a string position,
  /// each byte stepped over is tested not to be the terminator, in order
  /// (each read is at or before it, by the one before), so that the step is
  /// a position too; `pointer-out-of-bounds` at the terminator.
  void checkStep(llvm::GetElementPtrInst &gep, std::uint64_t step) {
    llvm::Value *base = gep.getPointerOperand();
    llvm::Instruction *at = gep.getNextNode();
    while (llvm::isa<llvm::PHINode>(at))
      at = at->getNextNode();
    for (std::uint64_t i = 0; i < step; ++i) {
      llvm::IRBuilder<> builder(at);
      builder.SetCurrentDebugLocation(gep.getDebugLoc());
      llvm::Value *byte = builder.CreateConstGEP1_64(module.i8, base, i);
      llvm::Value *zero =
          builder.CreateICmpEQ(builder.CreateLoad(module.i8, byte),
                               llvm::ConstantInt::get(module.i8, 0));
      failWhen(*at, zero, module.boundsFailFunction(), byte,
               llvm::ConstantInt::get(module.i64, 1), {.lo = base, .hi = byte},
               /*write=*/false);
    }
  }

  /// Whether the byte at `base + at` was tested not to be zero on every
  /// path to `block`: a load of it compared with zero (or with another
  /// constant for equality), or switched on, whose edge dominates `block`.
  bool testedNonzero(const llvm::Value *base, std::uint64_t at,
                     const llvm::BasicBlock *block,
                     const llvm::DominatorTree &tree,
                     const llvm::DataLayout &layout) const {
    llvm::SmallVector<const llvm::LoadInst *, 4> loads;
    for (const llvm::User *user : base->users()) {
      if (const auto *load = llvm::dyn_cast<llvm::LoadInst>(user);
          load != nullptr && at == 0 && load->getPointerOperand() == base)
        loads.push_back(load);
      if (const auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(user)) {
        llvm::APInt offset(64, 0);
        if (gep->getPointerOperand() == base &&
            gep->accumulateConstantOffset(layout, offset) && offset == at)
          for (const llvm::User *inner : gep->users())
            if (const auto *load = llvm::dyn_cast<llvm::LoadInst>(inner))
              loads.push_back(load);
      }
    }
    // The edges taken only when the byte is not zero, and the conditions
    // true only then.
    llvm::SmallVector<llvm::BasicBlockEdge, 4> edges;
    llvm::SmallPtrSet<const llvm::Value *, 4> truths;
    for (const llvm::LoadInst *load : loads) {
      if (!load->getType()->isIntegerTy(8))
        continue;
      llvm::SmallVector<const llvm::Value *, 4> values{load};
      for (const llvm::User *user : load->users())
        if (llvm::isa<llvm::SExtInst, llvm::ZExtInst>(user))
          values.push_back(user);
      for (const llvm::Value *value : values)
        for (const llvm::User *user : value->users()) {
          if (const auto *compare = llvm::dyn_cast<llvm::ICmpInst>(user)) {
            const auto *constant =
                llvm::dyn_cast<llvm::ConstantInt>(compare->getOperand(1));
            if (constant == nullptr || compare->getOperand(0) != value)
              continue;
            unsigned successor = 2;
            if (compare->getPredicate() == llvm::ICmpInst::ICMP_NE &&
                constant->isZero())
              successor = 0;
            else if (compare->getPredicate() == llvm::ICmpInst::ICMP_EQ)
              successor = constant->isZero() ? 1 : 0;
            if (successor == 2)
              continue;
            if (successor == 0)
              truths.insert(compare);
            for (const llvm::User *branchUser : compare->users())
              if (const auto *branch =
                      llvm::dyn_cast<llvm::CondBrInst>(branchUser))
                edges.emplace_back(branch->getParent(),
                                   branch->getSuccessor(successor));
          } else if (const auto *switched =
                         llvm::dyn_cast<llvm::SwitchInst>(user)) {
            for (const auto &each : switched->cases())
              if (!each.getCaseValue()->isZero())
                edges.emplace_back(switched->getParent(),
                                   each.getCaseSuccessor());
          }
        }
    }
    auto covered = [&](const llvm::BasicBlock *at) {
      return llvm::any_of(edges, [&](const llvm::BasicBlockEdge &edge) {
        return tree.dominates(edge, at);
      });
    };
    if (covered(block))
      return true;
    // `while (*p && f(*p))`: the branch on the `&&`'s phi is taken only
    // through a test of the byte.
    for (const llvm::CondBrInst *branch : phiBranches) {
      const auto *phi = llvm::cast<llvm::PHINode>(branch->getCondition());
      const bool implied = llvm::all_of(
          llvm::zip(phi->incoming_values(), phi->blocks()),
          [&](const auto &incoming) {
            const llvm::Value *value = std::get<0>(incoming);
            const auto *constant = llvm::dyn_cast<llvm::ConstantInt>(value);
            return (constant != nullptr && constant->isZero()) ||
                   truths.contains(value) || covered(std::get<1>(incoming));
          });
      if (implied &&
          tree.dominates(llvm::BasicBlockEdge(branch->getParent(),
                                              branch->getSuccessor(0)),
                         block))
        return true;
    }
    return false;
  }

  /// Whether a use of a step of `step` bytes from `base` is covered: it is
  /// a comparison or an integer, or every byte stepped over was tested
  /// where it is used.
  bool coveredUse(const llvm::Use &use, const llvm::Value *base,
                  std::uint64_t step, const llvm::DominatorTree &tree) const {
    const auto *user = llvm::dyn_cast<llvm::Instruction>(use.getUser());
    if (user == nullptr)
      return false;
    if (llvm::isa<llvm::ICmpInst, llvm::PtrToIntInst>(user) ||
        user->isDebugOrPseudoInst())
      return true;
    const llvm::BasicBlock *block = user->getParent();
    if (const auto *phi = llvm::dyn_cast<llvm::PHINode>(user))
      block = phi->getIncomingBlock(use);
    for (std::uint64_t at = 0; at < step; ++at)
      if (!testedNonzero(base, at, block, tree, module.layout))
        return false;
    return true;
  }

  /// RFC 0042: a library call's string argument that is a string position
  /// or a literal needs no scan of the shadow.
  void boundString(llvm::CallInst &marker) {
    llvm::Value *pointer = marker.getArgOperand(0);
    const auto *flags = llvm::cast<llvm::ConstantInt>(marker.getArgOperand(2));
    if (module.options.safe->full || !stringLike(pointer) ||
        ((flags->getZExtValue() & MarkerNullOk) != 0 && !marker.use_empty()))
      return;
    const auto *row = llvm::cast<llvm::ConstantInt>(marker.getArgOperand(3));
    if (module.verify()) {
      marker.setArgOperand(
          2, llvm::ConstantInt::get(module.i32,
                                    flags->getZExtValue() | MarkerProven));
      return;
    }
    module.copy(static_cast<unsigned>(row->getZExtValue()), false, "typed");
    if (!marker.use_empty()) {
      llvm::IRBuilder<> builder(&marker);
      llvm::FunctionCallee length =
          module.module.getOrInsertFunction("strlen", module.i64, module.ptr);
      marker.replaceAllUsesWith(builder.CreateBinaryIntrinsic(
          llvm::Intrinsic::umin, builder.CreateCall(length, {pointer}),
          marker.getArgOperand(1)));
    }
    marker.eraseFromParent();
  }

  /// Whether each value the phi or select `value` joins is a string
  /// position or a literal, null or undefined, through other phis and
  /// selects (a function's result slot, which Clang joins in a chain of
  /// them on its way to the return).
  bool joinsStrings(const llvm::Value *value) const {
    llvm::SmallVector<const llvm::Value *, 8> work;
    llvm::SmallPtrSet<const llvm::Value *, 8> seen{value};
    const auto push = [&](const llvm::Value *each) {
      if (seen.insert(each).second)
        work.push_back(each);
    };
    const auto inputs = [&](const llvm::Value *joined) {
      if (const auto *phi = llvm::dyn_cast<llvm::PHINode>(joined))
        for (const llvm::Value *incoming : phi->incoming_values())
          push(incoming);
      else if (const auto *select = llvm::dyn_cast<llvm::SelectInst>(joined))
        for (const llvm::Value *each :
             {select->getTrueValue(), select->getFalseValue()})
          push(each);
    };
    inputs(value);
    while (!work.empty()) {
      const llvm::Value *next = work.pop_back_val();
      if (stringLike(next) || llvm::isa<llvm::UndefValue>(next))
        continue;
      if (!llvm::isa<llvm::PHINode, llvm::SelectInst>(next))
        return false;
      inputs(next);
    }
    return true;
  }

  /// A string position, a string literal (or a constant offset into one
  /// before its zero byte), or null.
  bool stringLike(const llvm::Value *value) const {
    if (stringValues.contains(value) ||
        llvm::isa<llvm::ConstantPointerNull>(value))
      return true;
    llvm::APInt offset(64, 0);
    const auto *global = llvm::dyn_cast<llvm::GlobalVariable>(
        value->stripAndAccumulateConstantOffsets(module.layout, offset,
                                                 /*AllowNonInbounds=*/true));
    if (global == nullptr || !global->isConstant() ||
        !global->hasDefinitiveInitializer())
      return false;
    const auto *text =
        llvm::dyn_cast<llvm::ConstantDataSequential>(global->getInitializer());
    if (text == nullptr || !text->isString() || offset.isNegative())
      return false;
    const llvm::StringRef bytes = text->getRawDataValues();
    return offset.getZExtValue() < bytes.size() &&
           bytes.find('\0', offset.getZExtValue()) != llvm::StringRef::npos;
  }

  /// Amendment 18: a call of a safe function's entry from this safe
  /// function calls its body instead when every validated argument has known
  /// bounds here, after checking them against the bytes the callee's bounds
  /// give it: one comparison each, not a scan of the shadow. RFC 0042 §6: a
  /// typed function's single and string arguments too, and a typed callee of
  /// another unit's body.
  void callBody(llvm::CallInst &call) {
    const llvm::Function *callee = call.getCalledFunction();
    const FunctionBounds *bounds = tableOf(module, *callee);
    llvm::Function *body = nullptr;
    const std::string name = (callee->getName() + ".weavec.safe").str();
    if (callee->hasFnAttribute(EntryAttribute)) {
      body = module.module.getFunction(name);
    } else {
      body = llvm::dyn_cast<llvm::Function>(
          module.module
              .getOrInsertFunction(name, callee->getFunctionType(),
                                   callee->getAttributes())
              .getCallee());
    }
    if (body == nullptr || bounds == nullptr)
      return;
    const llvm::SmallVector<llvm::Value *, 8> arguments =
        sourceArguments(call, bounds->parameters.size());
    if (arguments.empty() && !bounds->parameters.empty())
      return;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
      const PointerBounds &parameter = bounds->parameters[i];
      const bool single = parameter.kind == PointerBounds::Kind::Single &&
                          parameter.pointeeSize != 0;
      const bool string = parameter.kind == PointerBounds::Kind::NullTerminated;
      if (single && !rooted(arguments[i]))
        return;
      if (string && !stringLike(arguments[i]) && !rooted(arguments[i]))
        return;
      if (validated(parameter) && !rooted(arguments[i]))
        return;
    }
    for (std::size_t i = 0; i < arguments.size(); ++i) {
      const PointerBounds &parameter = bounds->parameters[i];
      llvm::Value *pointer = arguments[i];
      if (parameter.kind == PointerBounds::Kind::Single &&
          parameter.pointeeSize != 0) {
        convert(call, pointer,
                llvm::ConstantInt::get(module.i64, parameter.pointeeSize));
        continue;
      }
      if (parameter.kind == PointerBounds::Kind::NullTerminated) {
        convertString(call, pointer);
        continue;
      }
      if (!validated(parameter))
        continue;
      const Bounds have = boundsOf(pointer);
      llvm::IRBuilder<> builder(&call);
      builder.SetCurrentDebugLocation(call.getDebugLoc());
      llvm::Value *bytes = bytesOf(parameter, pointer, builder, arguments);
      if (bytes == nullptr)
        return;
      check(call, pointer, bytes, have, /*write=*/false);
    }
    call.setCalledFunction(body);
  }

  /// The condition that `bytes` bytes at `pointer` do not lie inside
  /// `bounds`, before `before`; null when they statically do. RFC 0042 §4,
  /// §7: in a typed function an access at a constant offset from a root of
  /// known size is decided here, an element at an index of a counted root
  /// is compared by its index, and the byte form saturates nothing that
  /// the optimizer could otherwise fold with the program's own test.
  llvm::Value *outside(llvm::Instruction &before, llvm::Value *pointer,
                       llvm::Value *bytes, const Bounds &bounds) {
    llvm::IRBuilder<> builder(&before);
    builder.SetCurrentDebugLocation(before.getDebugLoc());
    const auto *width = llvm::dyn_cast<llvm::ConstantInt>(bytes);
    if (width != nullptr) {
      const std::uint64_t w = width->getZExtValue();
      llvm::APInt offset(64, 0);
      const llvm::Value *base = pointer->stripAndAccumulateConstantOffsets(
          module.layout, offset, /*AllowNonInbounds=*/true);
      if (const auto found = constantSizes.find(base);
          found != constantSizes.end() && bounds.lo == base) {
        std::uint64_t limit = found->second.bytes;
        if (found->second.mayBeNull)
          limit = std::min(limit, NullPage);
        if (!offset.isNegative() && offset.getZExtValue() + w <= limit)
          return nullptr;
      }
      // `&p[i]` then a member at a constant offset: the element's index.
      std::uint64_t outer = 0;
      llvm::Value *indexed = pointer;
      if (auto *member = llvm::dyn_cast<llvm::GetElementPtrInst>(pointer)) {
        llvm::APInt constant(64, 0);
        auto *inner = llvm::dyn_cast<llvm::GetElementPtrInst>(
            member->getPointerOperand());
        if (inner != nullptr && inner->getPointerOperand() == bounds.lo &&
            member->accumulateConstantOffset(module.layout, constant) &&
            !constant.isNegative()) {
          outer = constant.getZExtValue();
          indexed = inner;
        }
      }
      if (auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(indexed);
          gep != nullptr && gep->getNumIndices() >= 1 &&
          gep->getPointerOperand() == bounds.lo &&
          counts.contains(gep->getPointerOperand())) {
        const RootCount count = counts.lookup(gep->getPointerOperand());
        const std::uint64_t element =
            module.layout.getTypeAllocSize(gep->getSourceElementType())
                .getFixedValue();
        llvm::SmallVector<llvm::Value *, 4> rest{
            llvm::ConstantInt::get(module.i64, 0)};
        bool constant = true;
        for (const auto *index = std::next(gep->idx_begin());
             index != gep->idx_end(); ++index) {
          constant = constant && llvm::isa<llvm::ConstantInt>(*index);
          rest.push_back(*index);
        }
        if (constant && element == count.elementSize && element != 0) {
          const std::int64_t inner = module.layout.getIndexedOffsetInType(
              gep->getSourceElementType(), rest);
          if (inner >= 0 &&
              static_cast<std::uint64_t>(inner) + outer + w <= element)
            return builder.CreateICmpUGE(
                builder.CreateSExtOrTrunc(gep->getOperand(1), module.i64),
                count.count);
        }
      }
      llvm::Value *lo = builder.CreatePtrToInt(bounds.lo, module.i64);
      llvm::Value *size =
          builder.CreateSub(builder.CreatePtrToInt(bounds.hi, module.i64), lo);
      llvm::Value *at =
          builder.CreateSub(builder.CreatePtrToInt(pointer, module.i64), lo);
      // No bytes (a null `_OR_NULL` argument, an empty range) lie inside
      // when the pointer is at most the end.
      if (w == 0)
        return builder.CreateICmpUGT(at, size);
      if (w > 1)
        size = builder.CreateBinaryIntrinsic(
            llvm::Intrinsic::usub_sat, size,
            llvm::ConstantInt::get(module.i64, w - 1));
      return builder.CreateICmpUGE(at, size);
    }
    llvm::Value *lo = builder.CreatePtrToInt(bounds.lo, module.i64);
    llvm::Value *size =
        builder.CreateSub(builder.CreatePtrToInt(bounds.hi, module.i64), lo);
    llvm::Value *limit = builder.CreateBinaryIntrinsic(
        llvm::Intrinsic::usub_sat,
        builder.CreateAdd(size, llvm::ConstantInt::get(module.i64, 1)), bytes);
    llvm::Value *offset =
        builder.CreateSub(builder.CreatePtrToInt(pointer, module.i64), lo);
    return builder.CreateICmpUGE(offset, limit);
  }

  /// Calls `fail` (pointer, bytes, lo, hi, site) before `before` when
  /// `condition` holds.
  void failWhen(llvm::Instruction &before, llvm::Value *condition,
                llvm::FunctionCallee fail, llvm::Value *pointer,
                llvm::Value *bytes, const Bounds &bounds, bool write) {
    const bool trap = module.options.mode != GuardOptions::Mode::Report;
    llvm::Instruction *then = llvm::SplitBlockAndInsertIfThen(
        condition, before.getIterator(), /*Unreachable=*/trap,
        llvm::MDBuilder(module.context).createUnlikelyBranchWeights());
    llvm::IRBuilder<> builder(then);
    builder.SetCurrentDebugLocation(before.getDebugLoc());
    ModuleContext::callSlow(
        builder, fail,
        {builder.CreatePtrToInt(pointer, module.i64),
         builder.CreateZExtOrTrunc(bytes, module.i64),
         builder.CreatePtrToInt(bounds.lo, module.i64),
         builder.CreatePtrToInt(bounds.hi, module.i64),
         module.site(before.getDebugLoc(), write ? SiteWrite : 0)});
  }

  /// Whether a loaded pointer is used for more than a comparison or a copy
  /// into memory.
  static bool usedBeyondCopies(const llvm::LoadInst &load) {
    return llvm::any_of(load.users(), [&](const llvm::User *user) {
      // The bounds this pass built beside it and nothing used.
      if (const auto *instruction = llvm::dyn_cast<llvm::Instruction>(user);
          instruction != nullptr && instruction->use_empty() &&
          !instruction->mayHaveSideEffects())
        return false;
      if (llvm::isa<llvm::ICmpInst>(user))
        return false;
      const auto *store = llvm::dyn_cast<llvm::StoreInst>(user);
      return store == nullptr || store->getValueOperand() != &load;
    });
  }

  /// RFC 0043 §7: a pointer loaded from a field that is neither an owner nor
  /// borrowed is a reference; before it is used, its shadow byte is tested
  /// not to say "released heap block" (`heap-use-after-free`). A released
  /// block is not reused while something refers to it, so the test is
  /// exact for the heap.
  void testReferences() {
    // RFC 0048 §2.1, RFC 0055 §2 (D2): a fast unit believes what it loads,
    // in C as in C++ (by Y2 it reaches memory of its type); the checked
    // build tests it (O4), and so does a unit in verify mode.
    if (!referenceTests || (shadowless(module) && !module.verify()))
      return;
    std::vector<llvm::LoadInst *> loads;
    for (llvm::Instruction &instruction : llvm::instructions(function)) {
      auto *load = llvm::dyn_cast<llvm::LoadInst>(&instruction);
      if (load == nullptr || !load->getType()->isPointerTy())
        continue;
      const TypedField *field = typedFieldOf(module, load->getPointerOperand());
      if (field == nullptr || field->count ||
          (field->field.flags & (FieldBounds::Owner | FieldBounds::Borrowed)) !=
              0 ||
          (field->field.kind == FieldBounds::Kind::Single &&
           field->field.elementSize == 0 && field->field.pointee == 0) ||
          !usedBeyondCopies(*load))
        continue;
      loads.push_back(load);
    }
    if (loads.empty())
      return;
    FunctionContext context(module, function);
    const bool trap = module.options.mode != GuardOptions::Mode::Report;
    for (llvm::LoadInst *load : loads) {
      llvm::IRBuilder<> builder(load->getNextNode());
      const llvm::DebugLoc at = load->getDebugLoc();
      builder.SetCurrentDebugLocation(at);
      llvm::Value *address = builder.CreatePtrToInt(load, module.i64);
      llvm::Value *nonNull = builder.CreateIsNotNull(load);
      // Null's shadow is not read: the field's own is, in its place.
      llvm::Value *probe = builder.CreateSelect(
          nonNull, address,
          builder.CreatePtrToInt(load->getPointerOperand(), module.i64));
      llvm::Value *shadow =
          builder.CreateLoad(module.i8, context.shadowAddress(builder, probe));
      llvm::Value *released = builder.CreateAnd(
          nonNull,
          builder.CreateICmpEQ(
              shadow, llvm::ConstantInt::get(module.i8, ShadowHeapReleased)));
      llvm::Instruction *then = llvm::SplitBlockAndInsertIfThen(
          released, builder.GetInsertPoint(), /*Unreachable=*/trap,
          llvm::MDBuilder(module.context).createUnlikelyBranchWeights());
      llvm::IRBuilder<> fail(then);
      fail.SetCurrentDebugLocation(at);
      ModuleContext::callSlow(fail, module.referenceFailFunction(),
                              {address, module.site(at, 0)});
      module.copy(module.row(function, at, "reference", 8,
                             LedgerRow::Outcome::Guarded, "reference"),
                  /*stays=*/true, "reference");
    }
  }

  /// Traps (`pointer-out-of-bounds`) before `before` unless `bytes` bytes at
  /// `pointer` lie inside `bounds`.
  void check(llvm::Instruction &before, llvm::Value *pointer,
             llvm::Value *bytes, const Bounds &bounds, bool write) {
    if (llvm::Value *condition = outside(before, pointer, bytes, bounds))
      failWhen(before, condition, module.boundsFailFunction(), pointer, bytes,
               bounds, write);
  }

  /// RFC 0042 §6: `value`, about to be stored, passed or returned where a
  /// pointer to `bytes` bytes is declared, covers them or is null
  /// (`bounds-conversion`); a value without bounds here is checked against
  /// the shadow.
  void convert(llvm::Instruction &before, llvm::Value *value,
               llvm::Value *bytes) {
    if (llvm::isa<llvm::ConstantPointerNull>(value) ||
        llvm::isa<llvm::UndefValue>(value))
      return;
    // RFC 0048 §3: a string position has its current byte.
    if (const auto *one = llvm::dyn_cast<llvm::ConstantInt>(bytes);
        one != nullptr && one->getZExtValue() <= 1 && stringLike(value))
      return;
    // RFC 0048 §2.1: a reference parameter or `this` is an object of its
    // type, as is what typed memory gave (a pointer loaded or a project
    // function's result), converted to a pointer to it.
    if (shadowless(module) && module.options.safe->cxx) {
      llvm::APInt offset(64, 0);
      const llvm::Value *root = value->stripAndAccumulateConstantOffsets(
          module.layout, offset, /*AllowNonInbounds=*/true);
      if (offset.isZero() &&
          (referents.contains(root) || (!rooted(root) && typedPointer(root))))
        return;
    }
    if (!rooted(value)) {
      llvm::IRBuilder<> builder(&before);
      builder.SetCurrentDebugLocation(before.getDebugLoc());
      const unsigned row =
          module.row(function, before.getDebugLoc(), "convert", 0,
                     LedgerRow::Outcome::Guarded, "typed-unbounded");
      module.insertRange(
          &before, value,
          builder.CreateSelect(builder.CreateIsNull(value),
                               llvm::ConstantInt::get(module.i64, 0), bytes),
          0, row);
      return;
    }
    const Bounds bounds = boundsOf(value);
    llvm::Value *condition = outside(before, value, bytes, bounds);
    if (condition == nullptr)
      return;
    llvm::IRBuilder<> builder(&before);
    builder.SetCurrentDebugLocation(before.getDebugLoc());
    condition = builder.CreateAnd(condition, builder.CreateIsNotNull(value));
    failWhen(before, condition, module.convertFailFunction(), value, bytes,
             bounds, /*write=*/false);
  }

  /// RFC 0042 §6: `value` goes where a string is declared: a string or a
  /// literal as it is; a bounded value is searched for its zero byte; a
  /// value without bounds is scanned against the shadow.
  void convertString(llvm::Instruction &before, llvm::Value *value) {
    if (stringLike(value) || llvm::isa<llvm::UndefValue>(value))
      return;
    llvm::IRBuilder<> builder(&before);
    builder.SetCurrentDebugLocation(before.getDebugLoc());
    // RFC 0048 §3: in a fast unit, a value in a live heap block is a
    // string in constant time: it ends in a zero byte at the latest on the
    // byte after its block.
    if (!rooted(value)) {
      const unsigned row =
          module.row(function, before.getDebugLoc(), "convert", 0,
                     LedgerRow::Outcome::Guarded, "typed-unbounded");
      module.insertString(
          builder, value, llvm::Constant::getAllOnesValue(module.i64), row,
          MarkerNullOk | (shadowless(module) ? MarkerHeapString : 0));
      return;
    }
    const Bounds bounds = boundsOf(value);
    builder.CreateCall(module.convertStringFunction(),
                       {builder.CreatePtrToInt(value, module.i64),
                        builder.CreatePtrToInt(bounds.hi, module.i64),
                        module.site(before.getDebugLoc(), 0)});
  }

  /// The bytes `count` (a stored count, of the field's type) gives a
  /// pointer of `field`.
  llvm::Value *countBytes(llvm::IRBuilder<> &builder, llvm::Value *count,
                          std::int64_t element, std::uint64_t flags) {
    const bool signedCount = (flags & FieldBounds::CountSigned) != 0;
    count = signedCount ? builder.CreateSExtOrTrunc(count, module.i64)
                        : builder.CreateZExtOrTrunc(count, module.i64);
    if (signedCount)
      count = builder.CreateBinaryIntrinsic(
          llvm::Intrinsic::smax, count, llvm::ConstantInt::get(module.i64, 0));
    return timesElement(module, builder, count,
                        static_cast<std::uint64_t>(element));
  }

  /// RFC 0042 §6: a store that keeps memory typed. Into a pointer field:
  /// the value covers its bound (the new count of its pair, or the current
  /// one); into a count alone: the count does not grow.
  void convertStore(llvm::StoreInst &store) {
    llvm::SmallVector<const TypedField *, 2> fields;
    bool other = false;
    typedFieldsOf(module, store.getPointerOperand(), fields, other);
    const TypedState &state = module.typedState;
    llvm::Value *value = store.getValueOperand();
    for (const TypedField *field : fields) {
      llvm::IRBuilder<> builder(&store);
      builder.SetCurrentDebugLocation(store.getDebugLoc());
      if (field->count) {
        if (state.pairs.contains(&store) || !value->getType()->isIntegerTy())
          continue;
        llvm::Value *old = state.oldCount.lookup(&store);
        if (old == nullptr)
          continue;
        // A count that grows alone: each pointer it bounds must have the
        // bytes in its object, which the shadow says (amendment 2); one that
        // shrinks needs nothing more.
        for (const CountBounds &count : field->counts) {
          llvm::IRBuilder<> at(&store);
          at.SetCurrentDebugLocation(store.getDebugLoc());
          llvm::Value *now =
              countBytes(at, value, count.elementSize, count.flags);
          llvm::Value *before = old;
          if ((count.flags & FieldBounds::CountSigned) != 0)
            before =
                at.CreateBinaryIntrinsic(llvm::Intrinsic::smax, before,
                                         llvm::ConstantInt::get(module.i64, 0));
          llvm::Value *was =
              timesElement(module, at, before,
                           static_cast<std::uint64_t>(count.elementSize));
          llvm::Instruction *then = llvm::SplitBlockAndInsertIfThen(
              at.CreateICmpUGT(now, was), store.getIterator(),
              /*Unreachable=*/false,
              llvm::MDBuilder(module.context).createUnlikelyBranchWeights());
          llvm::IRBuilder<> grow(then);
          grow.SetCurrentDebugLocation(store.getDebugLoc());
          llvm::Value *current = grow.CreateLoad(
              module.ptr,
              grow.CreateGEP(module.i8, store.getPointerOperand(),
                             llvm::ConstantInt::get(module.i64,
                                                    static_cast<std::uint64_t>(
                                                        count.pointerOffset))));
          const unsigned row =
              module.row(function, store.getDebugLoc(), "convert", 0,
                         LedgerRow::Outcome::Guarded, "typed-unbounded");
          module.insertRange(then, current, emptyIfNull(grow, current, now), 0,
                             row);
        }
        continue;
      }
      if (!value->getType()->isPointerTy())
        continue;
      const FieldBounds &bounds = field->field;
      switch (bounds.kind) {
      case FieldBounds::Kind::Single:
        if (bounds.elementSize > 0)
          convert(store, value,
                  llvm::ConstantInt::get(module.i64, static_cast<std::uint64_t>(
                                                         bounds.elementSize)));
        break;
      case FieldBounds::Kind::NullTerminated:
        convertString(store, value);
        break;
      case FieldBounds::Kind::Counted: {
        if (llvm::Instruction *pair = state.pairs.lookup(&store)) {
          // At the later store of the pair, with its new count.
          auto *count = llvm::cast<llvm::StoreInst>(pair);
          llvm::Instruction &at =
              state.seconds.contains(count) ? *count : store;
          llvm::IRBuilder<> later(&at);
          later.SetCurrentDebugLocation(at.getDebugLoc());
          convert(at, value,
                  countBytes(later, count->getValueOperand(),
                             bounds.elementSize, bounds.flags));
          break;
        }
        if (bounds.countWidth == 0) {
          convert(store, value,
                  timesElement(module, builder,
                               llvm::ConstantInt::get(
                                   module.i64, static_cast<std::uint64_t>(
                                                   bounds.countOffset)),
                               static_cast<std::uint64_t>(bounds.elementSize)));
          break;
        }
        if (llvm::Value *count = state.countAt.lookup(&store)) {
          if ((bounds.flags & FieldBounds::CountSigned) != 0)
            count = builder.CreateBinaryIntrinsic(
                llvm::Intrinsic::smax, count,
                llvm::ConstantInt::get(module.i64, 0));
          convert(store, value,
                  timesElement(module, builder, count,
                               static_cast<std::uint64_t>(bounds.elementSize)));
        }
        break;
      }
      }
    }
  }

  /// RFC 0042 §6: a typed body returns what its declaration bounds.
  void convertReturn(llvm::ReturnInst &ret) {
    llvm::Value *value = ret.getReturnValue();
    // (Nothing goes between a `musttail` call and its `ret`: the callee's
    // own return is checked.)
    if (table == nullptr || value == nullptr ||
        !value->getType()->isPointerTy() ||
        ret.getParent()->getTerminatingMustTailCall() != nullptr)
      return;
    const PointerBounds &result = table->result;
    if (result.kind == PointerBounds::Kind::Single && result.pointeeSize != 0) {
      convert(ret, value,
              llvm::ConstantInt::get(module.i64, result.pointeeSize));
      return;
    }
    if (result.kind == PointerBounds::Kind::NullTerminated) {
      convertString(ret, value);
      return;
    }
    const llvm::SmallVector<llvm::Value *, 8> arguments =
        sourceArguments(function, table->parameters.size());
    llvm::IRBuilder<> builder(&ret);
    builder.SetCurrentDebugLocation(ret.getDebugLoc());
    if (llvm::Value *bytes = bytesOf(result, value, builder, arguments))
      convert(ret, value, bytes);
  }

  /// Replaces the guard `marker` by a check against its pointer's bounds,
  /// when they are known. In a typed function, an access through a string
  /// position needs none, and a guard that stays says why in the ledger.
  void bound(llvm::CallInst &marker) {
    llvm::Value *pointer = marker.getArgOperand(0);
    const auto *flags = llvm::cast<llvm::ConstantInt>(marker.getArgOperand(2));
    const unsigned rowArgument =
        ModuleContext::markerOf(marker) == MarkerGuard ? 4 : 3;
    const auto *row =
        llvm::cast<llvm::ConstantInt>(marker.getArgOperand(rowArgument));
    const bool guard = ModuleContext::markerOf(marker) == MarkerGuard;
    if (!rooted(pointer) && typedAccess(marker)) {
      removeMarker(marker, *flags, *row);
      return;
    }
    if (!rooted(pointer)) {
      if (const auto found = measured.find(&marker); found != measured.end()) {
        llvm::CallInst *length = found->second;
        llvm::Value *string = length->getArgOperand(0);
        llvm::IRBuilder<> builder(length->getNextNode());
        known[pointer] = {.lo = string,
                          .hi = builder.CreateGEP(
                              module.i8, string,
                              builder.CreateAdd(length, llvm::ConstantInt::get(
                                                            module.i64, 1)))};
        rootable[pointer] = true;
      } else if (!stringValues.contains(pointer) ||
                 ((!guard ||
                   llvm::cast<llvm::ConstantInt>(marker.getArgOperand(1))
                           ->getZExtValue() > 1) &&
                  (flags->getZExtValue() & MarkerScan) == 0)) {
        module.reason(static_cast<unsigned>(row->getZExtValue()),
                      "typed-unbounded");
        return;
      } else {
        // A string position: its byte is its object's, or the zero byte;
        // a library search of the string stops at its terminator.
        if (module.options.safe->full)
          return;
        removeMarker(marker, *flags, *row);
        return;
      }
    }
    if (!rooted(pointer))
      return;
    const Bounds bounds = boundsOf(pointer);
    llvm::IRBuilder<> builder(&marker);
    builder.SetCurrentDebugLocation(marker.getDebugLoc());
    llvm::Value *width =
        builder.CreateZExtOrTrunc(marker.getArgOperand(1), module.i64);
    // One comparison against a loop-invariant limit (amendment 3).
    check(marker, pointer, width, bounds,
          (flags->getZExtValue() & MarkerWrite) != 0);
    if (module.options.safe->full)
      return;
    removeMarker(marker, *flags, *row);
  }

  /// The type an access's type tag names: "vtable pointer" for a load of
  /// an object's vtable pointer ("" without a tag).
  static llvm::StringRef tagged(const llvm::Value *value) {
    const auto *access = llvm::dyn_cast_or_null<llvm::Instruction>(value);
    const llvm::MDNode *tag =
        access != nullptr ? access->getMetadata(llvm::LLVMContext::MD_tbaa)
                          : nullptr;
    const auto *type = tag != nullptr && tag->getNumOperands() != 0
                           ? llvm::dyn_cast<llvm::MDNode>(tag->getOperand(0))
                           : nullptr;
    const auto *name = type != nullptr && type->getNumOperands() != 0
                           ? llvm::dyn_cast<llvm::MDString>(type->getOperand(0))
                           : nullptr;
    return name != nullptr ? name->getString() : "";
  }

  /// The load or store a guard marker stands before.
  static const llvm::Instruction *accessAfter(const llvm::CallInst &marker) {
    const llvm::Value *pointer = marker.getArgOperand(0);
    for (const llvm::Instruction *next = marker.getNextNode(); next != nullptr;
         next = next->getNextNode()) {
      if (const auto *call = llvm::dyn_cast<llvm::CallInst>(next);
          call != nullptr && ModuleContext::markerOf(*call))
        continue;
      if (const auto *load = llvm::dyn_cast<llvm::LoadInst>(next))
        return load->getPointerOperand() == pointer ? load : nullptr;
      if (const auto *store = llvm::dyn_cast<llvm::StoreInst>(next))
        return store->getPointerOperand() == pointer ? store : nullptr;
      return nullptr;
    }
    return nullptr;
  }

  /// RFC 0048 §2.1: a pointer the function did not compute: loaded from
  /// memory, a call's result of the program's own code (directly, or
  /// through a virtual call), a parameter whose entry was checked, or a
  /// phi or select of those. Typed memory says it is null or points to an
  /// object of its type (V1).
  bool typedPointer(const llvm::Value *value) {
    llvm::SmallVector<const llvm::Value *, 8> work{value};
    llvm::SmallPtrSet<const llvm::Value *, 8> seen{value};
    while (!work.empty()) {
      const llvm::Value *next = work.pop_back_val();
      if (const auto *phi = llvm::dyn_cast<llvm::PHINode>(next)) {
        for (const llvm::Value *incoming : phi->incoming_values())
          if (seen.insert(incoming).second)
            work.push_back(incoming);
        continue;
      }
      if (const auto *select = llvm::dyn_cast<llvm::SelectInst>(next)) {
        for (const llvm::Value *each :
             {select->getTrueValue(), select->getFalseValue()})
          if (seen.insert(each).second)
            work.push_back(each);
        continue;
      }
      // (A pointer loaded from the function's own local is the function's
      // value, which may be a position: not typed memory.)
      if (const auto *load = llvm::dyn_cast<llvm::LoadInst>(next)) {
        if (llvm::isa<llvm::AllocaInst>(
                llvm::getUnderlyingObject(load->getPointerOperand())))
          return false;
        continue;
      }
      if (llvm::isa<llvm::ConstantPointerNull>(next) || known.contains(next) ||
          checkedObject(*next))
        continue;
      const auto *call = llvm::dyn_cast<llvm::CallBase>(next);
      if (call == nullptr || llvm::isa<llvm::IntrinsicInst>(call))
        return false;
      const llvm::Function *callee = call->getCalledFunction();
      // (Of an indirect call, a virtual one's: its target is a slot of the
      // vtable its object names.)
      const auto *target =
          llvm::dyn_cast<llvm::LoadInst>(call->getCalledOperand());
      llvm::APInt slot(64, 0);
      if (callee == nullptr) {
        if (target == nullptr ||
            tagged(
                target->getPointerOperand()->stripAndAccumulateConstantOffsets(
                    module.layout, slot, /*AllowNonInbounds=*/true)) !=
                "vtable pointer")
          return false;
        continue;
      }
      const llvm::StringRef name = callee->getName();
      const SafeUnit &safe = *module.options.safe;
      if (fastCodeOf(module, *callee) == FastCode::Safe ||
          safe.cxxOther.contains(name) || safe.find(name) != nullptr)
        continue;
      return false;
    }
    return true;
  }

  /// RFC 0048 §2.1: whether the guard `marker` is of a load or store at a
  /// constant offset through a pointer the function did not compute, that
  /// the access's type tag places in a member of the class the tag names
  /// (or at the class's vtable pointer): such a pointer points to one
  /// object of its type, which holds the member. Within the null page.
  bool typedAccess(const llvm::CallInst &marker) {
    if (!shadowless(module) || !module.options.safe->cxx ||
        ModuleContext::markerOf(marker) != MarkerGuard)
      return false;
    const auto *width =
        llvm::dyn_cast<llvm::ConstantInt>(marker.getArgOperand(1));
    // A virtual function's slot, at a constant offset in the vtable an
    // object's vtable pointer names: the class's layout puts it there.
    llvm::APInt slot(64, 0);
    if (width != nullptr &&
        tagged(marker.getArgOperand(0)->stripAndAccumulateConstantOffsets(
            module.layout, slot, /*AllowNonInbounds=*/true)) ==
            "vtable pointer" &&
        !slot.isNegative() &&
        slot.getZExtValue() + width->getZExtValue() <= NullPage)
      return true;
    const llvm::Instruction *access = accessAfter(marker);
    const llvm::MDNode *tag =
        access != nullptr ? access->getMetadata(llvm::LLVMContext::MD_tbaa)
                          : nullptr;
    const llvm::StringRef name = tagged(access);
    if (width == nullptr || tag == nullptr || tag->getNumOperands() < 3 ||
        !(name.starts_with("_ZTS") || name == "vtable pointer"))
      return false;
    const auto *tagOffset =
        llvm::mdconst::dyn_extract<llvm::ConstantInt>(tag->getOperand(2));
    if (tagOffset == nullptr)
      return false;
    llvm::APInt offset(64, 0);
    const llvm::Value *root =
        marker.getArgOperand(0)->stripAndAccumulateConstantOffsets(
            module.layout, offset, /*AllowNonInbounds=*/true);
    if (offset.isNegative() || offset != tagOffset->getValue() ||
        offset.getZExtValue() + width->getZExtValue() > NullPage)
      return false;
    return typedPointer(root);
  }

  /// A guard a rule made redundant: verify mode's monitor, or gone.
  void removeMarker(llvm::CallInst &marker, const llvm::ConstantInt &flags,
                    const llvm::ConstantInt &row) {
    // RFC 0048 §9: a fast C++ unit believes what it holds, a released
    // block of its type included: its monitors are a believed access's.
    if (module.verify()) {
      marker.setArgOperand(
          2, llvm::ConstantInt::get(
                 module.i32, flags.getZExtValue() | MarkerProven |
                                 (shadowless(module) && module.options.safe->cxx
                                      ? MarkerBelieved
                                      : 0)));
      return;
    }
    module.copy(static_cast<unsigned>(row.getZExtValue()), false, "typed");
    marker.eraseFromParent();
  }
};

} // namespace

void boundSafe(ModuleContext &module, llvm::Function &function) {
  SafeBounds(module, function).run();
}

} // namespace weavec::frontend::guard

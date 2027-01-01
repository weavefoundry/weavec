//===- GuardInsert.cpp - Guards before the optimizer ----------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0035 §2.1. Before the optimizer runs, every access gets a marker: a
// load, store or atomic operation a guard of its bytes, a memory intrinsic a
// guard or range of each operand, a masked or gathered lane a range of its
// element under its mask bit. An access to a stack or global object at a
// constant offset inside it gets none, and no ledger row: it names its
// object, and the object must stay promotable to registers. Accesses in
// unsafe regions get a row and no marker. GuardPrune removes, after
// inlining, the markers that have become such accesses.
//
//===----------------------------------------------------------------------===//

#include "GuardPassImpl.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/Analysis/ValueTracking.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Operator.h"

namespace weavec::frontend::guard {

namespace {

/// On a copy that `copyPassed` made, whose destination is apart from all.
constexpr llvm::StringLiteral PassedMetadata = "weavec.passed.copy";

/// One access before the optimizer.
struct Found {
  llvm::Instruction *instruction = nullptr;
  llvm::Value *pointer = nullptr;
  /// Constant bytes; 0 when `length` gives them at run time.
  std::uint64_t width = 0;
  llvm::Value *length = nullptr;
  llvm::Align alignment{1};
  bool write = false;
  llvm::StringRef operation;
  /// A lane: whether it runs (an i1), or null.
  llvm::Value *enabled = nullptr;
  /// A copy's source, for its disjointness (`operation` "disjoint").
  llvm::Value *source = nullptr;
};

} // namespace

/// Adds the accesses of `instruction` to `out`; a lane's address and
/// condition are computed before it.
static void collect(llvm::Instruction &instruction,
                    const llvm::DataLayout &layout, std::vector<Found> &out) {
  auto add = [&](llvm::Value *pointer, llvm::Type *type, llvm::Align alignment,
                 bool write, llvm::StringRef operation) {
    if (pointer->getType()->getPointerAddressSpace() != 0)
      return;
    // (The runtime's own, RFC 0062 §4, through the intrinsic that gives a
    // thread's copy.)
    if (const auto *global = llvm::dyn_cast<llvm::GlobalVariable>(
            llvm::getUnderlyingObject(pointer));
        global != nullptr &&
        (global->getName() == HeldName || global->getName() == LeadsName))
      return;
    const llvm::TypeSize size = layout.getTypeStoreSize(type);
    if (size.isScalable() || size.getFixedValue() == 0)
      return;
    out.push_back(Found{.instruction = &instruction,
                        .pointer = pointer,
                        .width = size.getFixedValue(),
                        .alignment = alignment,
                        .write = write,
                        .operation = operation});
  };
  // A volatile access to a constant address is a memory-mapped register's
  // (RFC 0035 section 2.1), which no object of the program holds.
  auto device = [](bool isVolatile, const llvm::Value *pointer) {
    return isVolatile && llvm::isa<llvm::Constant>(pointer) &&
           !llvm::isa<llvm::GlobalValue>(pointer->stripPointerCasts()) &&
           !llvm::isa<llvm::GlobalValue>(llvm::getUnderlyingObject(pointer));
  };
  if (auto *load = llvm::dyn_cast<llvm::LoadInst>(&instruction)) {
    if (device(load->isVolatile(), load->getPointerOperand()))
      return;
    add(load->getPointerOperand(), load->getType(), load->getAlign(), false,
        "load");
    return;
  }
  if (auto *store = llvm::dyn_cast<llvm::StoreInst>(&instruction)) {
    if (device(store->isVolatile(), store->getPointerOperand()))
      return;
    add(store->getPointerOperand(), store->getValueOperand()->getType(),
        store->getAlign(), true, "store");
    return;
  }
  if (auto *rmw = llvm::dyn_cast<llvm::AtomicRMWInst>(&instruction)) {
    add(rmw->getPointerOperand(), rmw->getValOperand()->getType(),
        rmw->getAlign(), true, "rmw");
    return;
  }
  if (auto *exchange = llvm::dyn_cast<llvm::AtomicCmpXchgInst>(&instruction)) {
    add(exchange->getPointerOperand(), exchange->getNewValOperand()->getType(),
        exchange->getAlign(), true, "rmw");
    return;
  }
  auto range = [&](llvm::Value *pointer, llvm::Value *length,
                   llvm::MaybeAlign alignment, bool write,
                   llvm::StringRef operation) {
    if (pointer->getType()->getPointerAddressSpace() != 0)
      return;
    Found found{.instruction = &instruction,
                .pointer = pointer,
                .alignment = alignment.valueOrOne(),
                .write = write,
                .operation = operation};
    if (const auto *constant = llvm::dyn_cast<llvm::ConstantInt>(length)) {
      if (constant->isZero())
        return;
      found.width = constant->getZExtValue();
    } else {
      found.length = length;
    }
    out.push_back(found);
  };
  if (auto *transfer = llvm::dyn_cast<llvm::MemTransferInst>(&instruction)) {
    // (A copy's operands must not overlap; the marker goes in first. An
    // aggregate assignment, which carries !tbaa.struct, copies whole
    // objects, which C lets overlap only exactly.)
    if (llvm::isa<llvm::MemCpyInst>(transfer) &&
        !transfer->hasMetadata(llvm::LLVMContext::MD_tbaa_struct) &&
        !transfer->hasMetadata(PassedMetadata))
      out.push_back(Found{.instruction = &instruction,
                          .pointer = transfer->getRawDest(),
                          .length = transfer->getLength(),
                          .operation = "disjoint",
                          .source = transfer->getRawSource()});
    range(transfer->getRawDest(), transfer->getLength(),
          transfer->getDestAlign(), true, "copy");
    range(transfer->getRawSource(), transfer->getLength(),
          transfer->getSourceAlign(), false, "copy");
    return;
  }
  if (const auto *set = llvm::dyn_cast<llvm::MemSetInst>(&instruction)) {
    range(set->getRawDest(), set->getLength(), set->getDestAlign(), true,
          "set");
    return;
  }
  const auto *intrinsic = llvm::dyn_cast<llvm::IntrinsicInst>(&instruction);
  if (intrinsic == nullptr)
    return;
  // A lane is a range of its element's bytes, of length 0 when its mask bit
  // is clear.
  auto lanes = [&](llvm::Value *pointer, llvm::Value *pointers,
                   llvm::Value *mask, llvm::Type *vectorType, bool write) {
    const auto *vector = llvm::dyn_cast<llvm::FixedVectorType>(vectorType);
    if (vector == nullptr)
      return;
    const llvm::TypeSize size =
        layout.getTypeStoreSize(vector->getElementType());
    if (size.isScalable())
      return;
    llvm::IRBuilder<> builder(&instruction);
    llvm::Type *i64 = builder.getInt64Ty();
    for (unsigned lane = 0; lane < vector->getNumElements(); ++lane) {
      llvm::Value *at =
          pointers != nullptr
              ? builder.CreateExtractElement(pointers, lane)
              : builder.CreateConstGEP1_64(builder.getInt8Ty(), pointer,
                                           lane * size.getFixedValue());
      llvm::Value *enabled = builder.CreateExtractElement(mask, lane);
      Found found{.instruction = &instruction,
                  .pointer = at,
                  .length = builder.CreateSelect(
                      enabled,
                      llvm::ConstantInt::get(i64, size.getFixedValue()),
                      llvm::ConstantInt::get(i64, 0)),
                  .write = write,
                  .operation = "lane",
                  .enabled = enabled};
      out.push_back(found);
    }
  };
  switch (intrinsic->getIntrinsicID()) {
  case llvm::Intrinsic::masked_load:
    lanes(intrinsic->getArgOperand(0), nullptr, intrinsic->getArgOperand(1),
          intrinsic->getType(), false);
    break;
  case llvm::Intrinsic::masked_store:
    lanes(intrinsic->getArgOperand(1), nullptr, intrinsic->getArgOperand(2),
          intrinsic->getArgOperand(0)->getType(), true);
    break;
  case llvm::Intrinsic::masked_gather:
    lanes(nullptr, intrinsic->getArgOperand(0), intrinsic->getArgOperand(1),
          intrinsic->getType(), false);
    break;
  case llvm::Intrinsic::masked_scatter:
    lanes(nullptr, intrinsic->getArgOperand(1), intrinsic->getArgOperand(2),
          intrinsic->getArgOperand(0)->getType(), true);
    break;
  default:
    break;
  }
  std::vector<VectorAccess> vectors;
  vectorAccesses(*llvm::cast<llvm::IntrinsicInst>(&instruction), layout,
                 vectors);
  for (const VectorAccess &access : vectors) {
    const auto *constant = llvm::dyn_cast<llvm::ConstantInt>(access.length);
    if (constant != nullptr && constant->isZero())
      continue;
    out.push_back(Found{.instruction = &instruction,
                        .pointer = access.pointer,
                        .width = constant ? constant->getZExtValue() : 0,
                        .length = constant ? nullptr : access.length,
                        .write = access.write,
                        .operation = access.enabled ? "lane" : "vector",
                        .enabled = access.enabled});
  }
}

const llvm::Value *namedObject(const llvm::Value *pointer, std::uint64_t width,
                               const llvm::DataLayout &layout) {
  llvm::APInt offset(layout.getIndexTypeSizeInBits(pointer->getType()), 0);
  const llvm::Value *base = strippedBase(pointer, width, offset, layout);
  if (base != nullptr && offset.getSignificantBits() <= 63 &&
      insideAt(base, offset.getSExtValue(), width, layout))
    return base;
  return nullptr;
}

/// The base a guard tests for null (section 2.4): the pointer an index or a
/// large offset was added to; null when there is none or it names an
/// object.
static llvm::Value *nullBaseOf(llvm::Value *pointer,
                               const llvm::DataLayout &layout) {
  auto *gep = llvm::dyn_cast<llvm::GEPOperator>(pointer);
  if (gep == nullptr)
    return nullptr;
  llvm::APInt constant(layout.getIndexTypeSizeInBits(gep->getType()), 0);
  const bool variable = !gep->accumulateConstantOffset(layout, constant);
  if (!variable && constant.abs().ult(4096))
    return nullptr;
  llvm::Value *base = gep->getPointerOperand();
  if (llvm::isa<llvm::AllocaInst, llvm::GlobalValue>(base->stripPointerCasts()))
    return nullptr;
  return base;
}

void copyPassed(ModuleContext &module, llvm::Function &function) {
  std::vector<llvm::CallBase *> calls;
  for (llvm::Instruction &instruction : llvm::instructions(function))
    if (auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction);
        call != nullptr && call->hasByValArgument())
      calls.push_back(call);
  // (A local of a call is not read once the call is made, so that the next
  // call has it too.)
  llvm::DenseMap<std::pair<unsigned, llvm::Type *>, llvm::AllocaInst *> locals;
  for (llvm::CallBase *call : calls) {
    unsigned copied = 0;
    for (unsigned index = 0; index < call->arg_size(); ++index) {
      if (!call->isByValArgument(index))
        continue;
      llvm::Type *type = call->getParamByValType(index);
      llvm::Value *from = call->getArgOperand(index);
      const llvm::TypeSize size = module.layout.getTypeAllocSize(type);
      if (size.isScalable() || size.isZero() ||
          from->getType()->getPointerAddressSpace() != 0 ||
          namedObject(from, size.getFixedValue(), module.layout) != nullptr)
        continue;
      const llvm::Align align =
          std::max(call->getParamAlign(index).valueOrOne(),
                   module.layout.getPrefTypeAlign(type));
      llvm::AllocaInst *&local = locals[{copied++, type}];
      if (local == nullptr) {
        llvm::IRBuilder<> entry(
            &*function.getEntryBlock().getFirstInsertionPt());
        local = entry.CreateAlloca(type, nullptr, "weavec.passed");
        local->setAlignment(align);
      }
      local->setAlignment(std::max(local->getAlign(), align));
      llvm::IRBuilder<> builder(call);
      llvm::CallInst *copy = builder.CreateMemCpy(
          local, local->getAlign(), from, call->getParamAlign(index),
          size.getFixedValue());
      copy->setMetadata(PassedMetadata, llvm::MDNode::get(module.context, {}));
      // (Nothing may stand between a call that must be the last and what it is
      // given.)
      if (!call->isMustTailCall())
        call->setArgOperand(index, local);
    }
  }
}

void insertGuards(ModuleContext &module, llvm::Function &function) {
  // RFC 0036 §1: the unit was parsed with AddressSanitizer's language
  // options for its macros; nothing else of ASan's applies, and the
  // attribute would keep the optimizer from its usual work.
  function.removeFnAttr(llvm::Attribute::SanitizeAddress);
  const FastCode code = fastCodeOf(module, function);
  askNodes(module, function);
  askElements(module, function);
  guardPassedOn(module, function);
  std::vector<Found> found;
  for (llvm::BasicBlock &block : function)
    for (llvm::Instruction &instruction : block)
      collect(instruction, module.layout, found);
  for (const Found &access : found) {
    if (access.source != nullptr) {
      // (A trusted function of the library copies between what is apart.)
      if (!module.isUnsafe(access.instruction->getDebugLoc()) &&
          (code != FastCode::Trusted || module.verify()))
        module.insertDisjoint(access.instruction, access.pointer, access.source,
                              access.length);
      continue;
    }
    if (access.length == nullptr &&
        namedObject(access.pointer, access.width, module.layout) != nullptr)
      continue;
    const llvm::DebugLoc &location = access.instruction->getDebugLoc();
    if (module.isUnsafe(location)) {
      (void)module.row(function, location, access.operation, access.width,
                       LedgerRow::Outcome::Unguarded, "unsafe");
      continue;
    }
    // RFC 0045 §4, §5: a believed pointer's bytes, and a trusted clone's
    // accesses (verify mode keeps them as monitors).
    // RFC 0050 §2.4: the element of a range-based `for` whose iterator is a
    // pointer, read where the loop compared it with the end.
    const bool trusted = code == FastCode::Trusted ||
                         (!access.write && access.length == nullptr &&
                          rangeElement(module, function, *access.instruction));
    if (trusted ||
        (access.length == nullptr &&
         believedAccess(module, function, access.pointer, access.width))) {
      const unsigned row = module.row(function, location, access.operation,
                                      access.width, LedgerRow::Outcome::Proven,
                                      trusted ? "trusted" : "believed");
      if (!module.verify())
        continue;
      const unsigned flags =
          (access.write ? MarkerWrite : 0) | MarkerProven | MarkerBelieved;
      if (access.length != nullptr || access.width > 113)
        module.insertRange(
            access.instruction, access.pointer,
            access.length != nullptr
                ? access.length
                : llvm::ConstantInt::get(module.i64, access.width),
            flags, row);
      else
        module.insertGuard(access.instruction, access.pointer, access.width,
                           access.alignment, flags, nullptr, row);
      continue;
    }
    const bool ranged = access.length != nullptr || access.width > 113;
    const unsigned row =
        module.row(function, location, access.operation, access.width,
                   LedgerRow::Outcome::Guarded, ranged ? "range" : "access");
    const unsigned flags = (access.write ? MarkerWrite : 0) |
                           (access.enabled != nullptr ? MarkerLane : 0);
    if (access.length != nullptr)
      module.insertRange(access.instruction, access.pointer, access.length,
                         flags, row);
    else
      module.insertGuard(access.instruction, access.pointer, access.width,
                         access.alignment, flags,
                         nullBaseOf(access.pointer, module.layout), row);
  }
  guardLibraryCalls(module, function, /*late=*/false);
  guardMadeViews(module, function);
  guardTexts(module, function);
  dropUnsafeBoundsChecks(module, function);
  addScopes(module, function);
}

void addScopes(ModuleContext &module, llvm::Function &function) {
  // A scope barrier after each lifetime.start and before each lifetime.end
  // that has none yet (the inliner adds lifetime markers).
  std::vector<llvm::IntrinsicInst *> lifetimes;
  for (llvm::BasicBlock &block : function)
    for (llvm::Instruction &instruction : block)
      if (auto *intrinsic = llvm::dyn_cast<llvm::IntrinsicInst>(&instruction);
          intrinsic && intrinsic->isLifetimeStartOrEnd())
        lifetimes.push_back(intrinsic);
  auto isScope = [](const llvm::Instruction *instruction) {
    const auto *call = llvm::dyn_cast_or_null<llvm::CallInst>(instruction);
    return call != nullptr && ModuleContext::isScope(*call);
  };
  for (llvm::IntrinsicInst *lifetime : lifetimes) {
    const bool start =
        lifetime->getIntrinsicID() == llvm::Intrinsic::lifetime_start;
    if (isScope(start ? lifetime->getNextNode() : lifetime->getPrevNode()))
      continue;
    llvm::Instruction *before = start ? lifetime->getNextNode() : lifetime;
    llvm::CallInst::Create(module.markerScope(), {}, "", before->getIterator());
  }
}

void dropScopes(llvm::Function &function, bool orphansOnly) {
  std::vector<llvm::CallInst *> scopes;
  for (llvm::BasicBlock &block : function) {
    // A barrier stays while its block keeps a lifetime marker: passes may
    // move other instructions between the two.
    const bool lifetimes =
        orphansOnly &&
        llvm::any_of(block, [](const llvm::Instruction &instruction) {
          const auto *intrinsic =
              llvm::dyn_cast<llvm::IntrinsicInst>(&instruction);
          return intrinsic != nullptr && intrinsic->isLifetimeStartOrEnd();
        });
    if (lifetimes)
      continue;
    for (llvm::Instruction &instruction : block)
      if (auto *call = llvm::dyn_cast<llvm::CallInst>(&instruction);
          call && ModuleContext::isScope(*call))
        scopes.push_back(call);
  }
  for (llvm::CallInst *call : scopes)
    call->eraseFromParent();
}

/// Amendment 18: the length of the string literal (or another constant array
/// with a zero in it) that `marker` measures, if no bound ends it before.
static std::optional<std::uint64_t>
literalLength(const llvm::CallInst &marker) {
  const auto *bound =
      llvm::dyn_cast<llvm::ConstantInt>(marker.getArgOperand(1));
  llvm::StringRef text;
  if (bound == nullptr || !marker.getType()->isIntegerTy(64) ||
      !llvm::getConstantStringInfo(marker.getArgOperand(0), text,
                                   /*TrimAtNul=*/false))
    return std::nullopt;
  const std::size_t length = text.find('\0');
  if (length == llvm::StringRef::npos || bound->getValue().ule(length))
    return std::nullopt;
  return length;
}

void pruneGuards(ModuleContext &module, llvm::Function &function) {
  // The barriers of the allocas SROA promoted; those of the lifetime
  // markers inlining brought.
  dropScopes(function, /*orphansOnly=*/true);
  addScopes(module, function);
  std::vector<llvm::CallInst *> markers;
  std::vector<llvm::CallInst *> strings;
  for (llvm::BasicBlock &block : function)
    for (llvm::Instruction &instruction : block)
      if (auto *call = llvm::dyn_cast<llvm::CallInst>(&instruction);
          call != nullptr) {
        const std::optional<llvm::StringRef> marker =
            ModuleContext::markerOf(*call);
        if (marker == MarkerGuard || marker == MarkerRange)
          markers.push_back(call);
        else if (marker == MarkerString)
          strings.push_back(call);
      }
  // (First, since a length is what a copy's range is made of.)
  for (llvm::CallInst *call : strings) {
    const auto *row = llvm::dyn_cast<llvm::ConstantInt>(call->getArgOperand(3));
    const std::optional<std::uint64_t> length = literalLength(*call);
    if (row == nullptr || !length.has_value() || module.verify())
      continue;
    module.copy(static_cast<unsigned>(row->getZExtValue()), false, "in-bounds");
    call->replaceAllUsesWith(llvm::ConstantInt::get(module.i64, *length));
    call->eraseFromParent();
  }
  Scopes scopes;
  for (llvm::CallInst *call : markers) {
    const auto *width =
        llvm::dyn_cast<llvm::ConstantInt>(call->getArgOperand(1));
    const auto *flags =
        llvm::dyn_cast<llvm::ConstantInt>(call->getArgOperand(2));
    const auto *row = llvm::dyn_cast<llvm::ConstantInt>(
        call->getArgOperand(call->arg_size() - 1));
    if (width == nullptr || flags == nullptr || row == nullptr)
      continue;
    const llvm::Value *object = namedObject(
        call->getArgOperand(0), width->getZExtValue(), module.layout);
    if (object == nullptr)
      continue;
    if (const auto *alloca = llvm::dyn_cast<llvm::AllocaInst>(object);
        alloca != nullptr && scopes.mayBeOutOfScope(*alloca, *call))
      continue;
    // Verify mode keeps the guard as a monitor of the proof.
    if (module.verify()) {
      call->setArgOperand(
          2, llvm::ConstantInt::get(module.i32,
                                    flags->getZExtValue() | MarkerProven));
      continue;
    }
    module.copy(static_cast<unsigned>(row->getZExtValue()), false, "in-bounds");
    call->eraseFromParent();
  }
}

} // namespace weavec::frontend::guard

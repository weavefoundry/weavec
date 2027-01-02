//===- GuardPass.cpp - Every memory access guarded ------------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0035, RFC 0036: the guard passes' entry points and registration, and
// what they share: the module's context (types, markers, runtime entry points,
// site records, the ledger) and the inline checks of the shadow.
//
//===----------------------------------------------------------------------===//

#include "GuardPassImpl.h"
#include "weavec/Frontend/UnsafeRegions.h"

#include "clang/Basic/CodeGenOptions.h"

#include "llvm/ADT/SmallString.h"
#include "llvm/Analysis/AliasAnalysis.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/DebugInfoMetadata.h"
#include "llvm/IR/GetElementPtrTypeIterator.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/MDBuilder.h"
#include "llvm/IR/Operator.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Support/Path.h"
#include "llvm/TargetParser/Triple.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace weavec::frontend {

namespace guard {

std::uint64_t paddedSize(std::uint64_t size) {
  const std::uint64_t zone = std::clamp<std::uint64_t>(size / 8, 32, 4096);
  return (size + zone + 31) & ~std::uint64_t{31};
}

std::optional<std::uint64_t> exactSize(const llvm::Value *object,
                                       const llvm::DataLayout &layout) {
  if (const auto *alloca = llvm::dyn_cast<llvm::AllocaInst>(object)) {
    if (!alloca->isStaticAlloca())
      return std::nullopt;
    const std::optional<llvm::TypeSize> size =
        alloca->getAllocationSize(layout);
    if (!size || size->isScalable())
      return std::nullopt;
    return size->getFixedValue();
  }
  // (A structure passed by value is the function's own copy.)
  if (const auto *parameter = llvm::dyn_cast<llvm::Argument>(object);
      parameter != nullptr && parameter->hasByValAttr()) {
    const llvm::TypeSize size =
        layout.getTypeAllocSize(parameter->getParamByValType());
    if (size.isScalable())
      return std::nullopt;
    return size.getFixedValue();
  }
  if (const auto *global = llvm::dyn_cast<llvm::GlobalVariable>(object)) {
    if (global->isDeclaration() || !global->hasExactDefinition() ||
        global->isInterposable() || global->hasCommonLinkage())
      return std::nullopt;
    const llvm::TypeSize size = layout.getTypeAllocSize(global->getValueType());
    if (size.isScalable())
      return std::nullopt;
    return size.getFixedValue();
  }
  return std::nullopt;
}

bool insideAt(const llvm::Value *object, std::int64_t offset,
              std::uint64_t width, const llvm::DataLayout &layout) {
  const std::optional<std::uint64_t> size = exactSize(object, layout);
  return size && offset >= 0 && std::cmp_less_equal(offset, *size) &&
         width <= *size - static_cast<std::uint64_t>(offset);
}

const llvm::Value *strippedBase(const llvm::Value *pointer, std::uint64_t width,
                                llvm::APInt &offset,
                                const llvm::DataLayout &layout) {
  const unsigned bits = offset.getBitWidth();
  while (true) {
    // One step at a time: LLVM's own walk goes through the marker, whose
    // argument is `returned`, and forgets its size.
    llvm::APInt from(bits, 0);
    if (const auto *gep = llvm::dyn_cast<llvm::GEPOperator>(pointer)) {
      if (gep->getType()->isVectorTy() ||
          !gep->accumulateConstantOffset(layout, from))
        return pointer;
      offset += from;
      pointer = gep->getPointerOperand();
      continue;
    }
    if (const auto size = checkedObject(*pointer)) {
      if (offset.isNegative() || offset.getActiveBits() > 63 ||
          offset.getZExtValue() > *size ||
          width > *size - offset.getZExtValue())
        return nullptr;
      pointer = llvm::cast<llvm::CallInst>(pointer)->getArgOperand(0);
      continue;
    }
    const llvm::Value *next = nullptr;
    if (const auto *call = llvm::dyn_cast<llvm::CallBase>(pointer))
      next = call->getReturnedArgOperand();
    else if (const auto *cast = llvm::dyn_cast<llvm::BitCastOperator>(pointer))
      next = cast->getOperand(0);
    else if (const auto *alias = llvm::dyn_cast<llvm::GlobalAlias>(pointer);
             alias != nullptr && !alias->isInterposable())
      next = alias->getAliasee();
    if (next == nullptr)
      return pointer;
    pointer = next;
  }
}

/// The lifetime marker `instruction` is of `alloca`: +1 a start, -1 an end,
/// 0 none.
static int markerFor(const llvm::Instruction &instruction,
                     const llvm::AllocaInst &alloca) {
  const auto *intrinsic = llvm::dyn_cast<llvm::IntrinsicInst>(&instruction);
  if (intrinsic == nullptr || !intrinsic->isLifetimeStartOrEnd() ||
      intrinsic->getArgOperand(intrinsic->arg_size() - 1) != &alloca)
    return 0;
  return intrinsic->getIntrinsicID() == llvm::Intrinsic::lifetime_start ? 1
                                                                        : -1;
}

bool Scopes::mayBeOutOfScope(const llvm::AllocaInst &alloca,
                             const llvm::Instruction &at) {
  auto found = deadAtEntry.find(&alloca);
  if (found == deadAtEntry.end()) {
    // Forward: a block is entered out of scope when a predecessor is left
    // so, that is after an end with no start after it.
    llvm::DenseSet<const llvm::BasicBlock *> dead;
    llvm::SmallVector<const llvm::BasicBlock *, 8> work;
    auto leavesDead = [&](const llvm::BasicBlock &block, bool enteredDead) {
      bool state = enteredDead;
      for (const llvm::Instruction &instruction : block)
        if (const int marker = markerFor(instruction, alloca))
          state = marker < 0;
      return state;
    };
    for (const llvm::User *user : alloca.users())
      if (const auto *instruction = llvm::dyn_cast<llvm::Instruction>(user);
          instruction && (markerFor(*instruction, alloca) < 0))
        work.push_back(instruction->getParent());
    llvm::DenseSet<const llvm::BasicBlock *> leftDead;
    while (!work.empty()) {
      const llvm::BasicBlock *block = work.pop_back_val();
      if (!leavesDead(*block, dead.contains(block)) ||
          !leftDead.insert(block).second)
        continue;
      for (const llvm::BasicBlock *successor : llvm::successors(block))
        if (dead.insert(successor).second)
          work.push_back(successor);
    }
    found = deadAtEntry.try_emplace(&alloca, std::move(dead)).first;
  }
  bool state = found->second.contains(at.getParent());
  for (const llvm::Instruction &instruction : *at.getParent()) {
    if (&instruction == &at)
      return state;
    if (const int marker = markerFor(instruction, alloca))
      state = marker < 0;
  }
  return state;
}

bool flexible(const llvm::Type *type) {
  const auto *array = llvm::dyn_cast<llvm::ArrayType>(type);
  return array != nullptr && array->getNumElements() <= 1;
}

bool trailing(const llvm::GEPOperator &gep, bool last) {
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

std::optional<std::uint64_t> fieldLimit(const llvm::Value *pointer,
                                        const llvm::DataLayout &layout) {
  // (Not stripPointerCasts: that strips a first field's all-zero indices.)
  const auto *gep = llvm::dyn_cast<llvm::GEPOperator>(pointer);
  // An array's decay to its first element.
  if (gep != nullptr && gep->getSourceElementType()->isArrayTy() &&
      gep->hasAllZeroIndices())
    gep = llvm::dyn_cast<llvm::GEPOperator>(gep->getPointerOperand());
  if (gep == nullptr || gep->getNumIndices() < 2 ||
      !gep->getSourceElementType()->isStructTy())
    return std::nullopt;
  const auto *first = llvm::dyn_cast<llvm::ConstantInt>(gep->getOperand(1));
  if (first == nullptr || !first->isZero())
    return std::nullopt;
  llvm::Type *type = gep->getSourceElementType();
  const llvm::StructType *parent = nullptr;
  std::uint64_t field = 0;
  for (unsigned i = 2; i < gep->getNumOperands(); ++i) {
    const auto *index = llvm::dyn_cast<llvm::ConstantInt>(gep->getOperand(i));
    if (index == nullptr)
      return std::nullopt;
    if (const auto *structure = llvm::dyn_cast<llvm::StructType>(type)) {
      parent = structure;
      field = index->getZExtValue();
      type = structure->getElementType(static_cast<unsigned>(field));
    } else if (const auto *array = llvm::dyn_cast<llvm::ArrayType>(type)) {
      parent = nullptr;
      type = array->getElementType();
    } else {
      return std::nullopt;
    }
  }
  if (parent == nullptr || !type->isArrayTy() ||
      field + 1 >= parent->getNumElements())
    return std::nullopt;
  return layout.getTypeAllocSize(type).getFixedValue();
}

bool skips(const llvm::Function &function) {
  // An available_externally body (a C99 inline definition) is guarded too:
  // the inliner copies it into this unit.
  // A library thunk (RFC 0037 §5) is guarded: its call is the one checked.
  return function.isDeclaration() ||
         function.hasFnAttribute(llvm::Attribute::Naked) ||
         (ModuleContext::isRuntimeName(function.getName()) &&
          !function.getName().starts_with(ThunkPrefix));
}

//===----------------------------------------------------------------------===//
// ModuleContext
//===----------------------------------------------------------------------===//

ModuleContext::ModuleContext(llvm::Module &module, const GuardOptions &options)
    : module(module), layout(module.getDataLayout()),
      context(module.getContext()), options(options),
      i8(llvm::Type::getInt8Ty(context)), i32(llvm::Type::getInt32Ty(context)),
      i64(llvm::Type::getInt64Ty(context)),
      ptr(llvm::PointerType::getUnqual(context)) {}

/// Whether the inliner prices the guards of the unit as instructions.
static bool cheap(const GuardOptions &options) {
  return options.cheapMarkers ||
         (options.safe != nullptr && options.safe->fast);
}

/// The attributes that keep a marker: no unwinding, no memory but what the
/// runtime owns (and the string a string marker scans), not `willreturn`.
static void keep(llvm::FunctionCallee callee, llvm::MemoryEffects effects,
                 const GuardOptions &options) {
  auto *function = llvm::dyn_cast<llvm::Function>(callee.getCallee());
  if (function == nullptr)
    return;
  function->setDoesNotThrow();
  function->setMemoryEffects(effects);
  // Two guards of different accesses stay two, each with its location.
  function->addFnAttr(llvm::Attribute::NoMerge);
  function->setDoesNotFreeMemory();
  // In C++ the inliner prices a marker as one instruction, not as a call
  // (RFC 0039, amendment 13): priced as a call, markers keep small members
  // (an iterator's operator*, vector::push_back) out of line. So it does in
  // a fast C unit (RFC 0056, amendment 51), where a stack's push is one.
  // Guarded C keeps the call's price, and so v0.19.0's inlining and build
  // time.
  if (cheap(options))
    function->addFnAttr("call-inline-cost", "5");
  for (llvm::Argument &argument : function->args())
    if (argument.getType()->isPointerTy())
      argument.addAttr(llvm::Attribute::getWithCaptureInfo(
          function->getContext(), llvm::CaptureInfo::none()));
}

llvm::FunctionCallee ModuleContext::markerGuard() {
  llvm::FunctionCallee callee = module.getOrInsertFunction(
      MarkerGuard, llvm::FunctionType::get(llvm::Type::getVoidTy(context),
                                           {ptr, i64, i32, ptr, i32}, false));
  keep(callee, llvm::MemoryEffects::inaccessibleMemOnly(llvm::ModRefInfo::Ref),
       options);
  return callee;
}

llvm::FunctionCallee ModuleContext::markerRange() {
  llvm::FunctionCallee callee = module.getOrInsertFunction(
      MarkerRange, llvm::FunctionType::get(llvm::Type::getVoidTy(context),
                                           {ptr, i64, i32, i32}, false));
  keep(callee, llvm::MemoryEffects::inaccessibleMemOnly(llvm::ModRefInfo::Ref),
       options);
  return callee;
}

llvm::FunctionCallee ModuleContext::markerString() {
  llvm::FunctionCallee callee = module.getOrInsertFunction(
      MarkerString, llvm::FunctionType::get(i64, {ptr, i64, i32, i32}, false));
  keep(callee,
       llvm::MemoryEffects::inaccessibleOrArgMemOnly(llvm::ModRefInfo::Ref),
       options);
  return callee;
}

llvm::FunctionCallee ModuleContext::markerDisjoint() {
  llvm::FunctionCallee callee = module.getOrInsertFunction(
      MarkerDisjoint, llvm::FunctionType::get(llvm::Type::getVoidTy(context),
                                              {ptr, ptr, i64}, false));
  keep(callee, llvm::MemoryEffects::inaccessibleMemOnly(llvm::ModRefInfo::Ref),
       options);
  return callee;
}

llvm::FunctionCallee ModuleContext::markerScope() {
  llvm::FunctionCallee callee = module.getOrInsertFunction(
      MarkerScope,
      llvm::FunctionType::get(llvm::Type::getVoidTy(context), false));
  keep(callee, llvm::MemoryEffects::inaccessibleMemOnly(llvm::ModRefInfo::Mod),
       options);
  return callee;
}

bool ModuleContext::isScope(const llvm::CallBase &call) {
  const llvm::Function *callee = call.getCalledFunction();
  return callee != nullptr && callee->getName() == MarkerScope;
}

std::optional<llvm::StringRef>
ModuleContext::markerOf(const llvm::CallBase &call) {
  const llvm::Function *callee = call.getCalledFunction();
  if (callee == nullptr)
    return std::nullopt;
  const llvm::StringRef name = callee->getName();
  if (name == MarkerGuard || name == MarkerRange || name == MarkerString ||
      name == MarkerDisjoint)
    return name;
  return std::nullopt;
}

void ModuleContext::insertDisjoint(llvm::Instruction *before,
                                   llvm::Value *destination,
                                   llvm::Value *source, llvm::Value *length) {
  llvm::IRBuilder<> builder(before);
  llvm::CallInst *call = builder.CreateCall(
      markerDisjoint(),
      {destination, source, builder.CreateZExtOrTrunc(length, i64)});
  call->setDebugLoc(before->getDebugLoc());
}

llvm::CallInst *
ModuleContext::insertGuard(llvm::Instruction *before, llvm::Value *pointer,
                           std::uint64_t width, llvm::Align alignment,
                           unsigned flags, llvm::Value *nullBase,
                           unsigned row) {
  llvm::IRBuilder<> builder(before);
  flags |= llvm::Log2(alignment) << MarkerAlignShift;
  llvm::CallInst *call = builder.CreateCall(
      markerGuard(),
      {pointer, llvm::ConstantInt::get(i64, width),
       llvm::ConstantInt::get(i32, flags),
       nullBase != nullptr ? nullBase : llvm::ConstantPointerNull::get(ptr),
       llvm::ConstantInt::get(i32, row)});
  call->setDebugLoc(before->getDebugLoc());
  return call;
}

llvm::CallInst *ModuleContext::insertRange(llvm::Instruction *before,
                                           llvm::Value *pointer,
                                           llvm::Value *length, unsigned flags,
                                           unsigned row) {
  llvm::IRBuilder<> builder(before);
  llvm::CallInst *call = builder.CreateCall(
      markerRange(),
      {pointer, builder.CreateZExtOrTrunc(length, i64),
       llvm::ConstantInt::get(i32, flags), llvm::ConstantInt::get(i32, row)});
  call->setDebugLoc(before->getDebugLoc());
  return call;
}

llvm::Value *ModuleContext::insertString(llvm::IRBuilder<> &builder,
                                         llvm::Value *pointer, llvm::Value *max,
                                         unsigned row, unsigned flags) {
  return builder.CreateCall(markerString(),
                            {pointer, max, llvm::ConstantInt::get(i32, flags),
                             llvm::ConstantInt::get(i32, row)});
}

llvm::FunctionCallee ModuleContext::runtime(llvm::StringRef name,
                                            llvm::FunctionType *type) {
  const std::string full = ("__weavec_rt_" + name).str();
  llvm::FunctionCallee callee = module.getOrInsertFunction(full, type);
  if (auto *function = llvm::dyn_cast<llvm::Function>(callee.getCallee())) {
    function->setDoesNotThrow();
    // RFC 0038 amendment 12: the runtime is a shared library, and a lazily
    // bound call's first trip through the dynamic linker's resolver keeps
    // only the argument registers, where a preserve_all slow path promises
    // its caller every register: every call goes through the GOT, bound at
    // load time.
    function->addFnAttr(llvm::Attribute::NonLazyBind);
    // (What a function was told of its blocks' bounds outlives the call.)
    if (name != "give")
      function->setDoesNotFreeMemory();
  }
  return callee;
}

/// A slow path: cold, and on AArch64 and x86-64 called with preserve_all
/// (the runtime declares it so), so that the inline guard costs the code
/// around it no spills and the register allocator no splits.
static void slowPath(llvm::FunctionCallee callee, const llvm::Module &module,
                     const GuardOptions &options) {
  auto *function = llvm::dyn_cast<llvm::Function>(callee.getCallee());
  if (function == nullptr)
    return;
  function->addFnAttr(llvm::Attribute::Cold);
  if (cheap(options))
    function->addFnAttr("call-inline-cost", "5");
  const llvm::Triple &triple(module.getTargetTriple());
  if (triple.isAArch64() || triple.getArch() == llvm::Triple::x86_64)
    function->setCallingConv(llvm::CallingConv::PreserveAll);
}

llvm::CallInst *ModuleContext::callSlow(llvm::IRBuilder<> &builder,
                                        llvm::FunctionCallee callee,
                                        llvm::ArrayRef<llvm::Value *> args) {
  llvm::CallInst *call = builder.CreateCall(callee, args);
  if (const auto *function = llvm::dyn_cast<llvm::Function>(callee.getCallee()))
    call->setCallingConv(function->getCallingConv());
  return call;
}

llvm::FunctionCallee ModuleContext::guardFunction() {
  llvm::FunctionCallee callee =
      runtime("guard", llvm::FunctionType::get(llvm::Type::getVoidTy(context),
                                               {i64, i64, ptr}, false));
  slowPath(callee, module, options);
  return callee;
}

llvm::FunctionCallee ModuleContext::nullFunction() {
  llvm::FunctionCallee callee =
      runtime("null", llvm::FunctionType::get(llvm::Type::getVoidTy(context),
                                              {i64, ptr}, false));
  slowPath(callee, module, options);
  return callee;
}

llvm::FunctionCallee ModuleContext::jumpFunction() {
  llvm::FunctionCallee callee = runtime(
      "jump", llvm::FunctionType::get(llvm::Type::getVoidTy(context),
                                      {i64, i64, i64, i64, ptr}, false));
  slowPath(callee, module, options);
  return callee;
}

llvm::FunctionCallee ModuleContext::guardJumpFunction() {
  llvm::FunctionCallee callee = runtime(
      "guard_jump", llvm::FunctionType::get(llvm::Type::getVoidTy(context),
                                            {i64, i64, i64, i64, ptr}, false));
  slowPath(callee, module, options);
  return callee;
}

llvm::FunctionCallee ModuleContext::rangeFunction() {
  return runtime("range",
                 llvm::FunctionType::get(llvm::Type::getVoidTy(context),
                                         {i64, i64, ptr}, false));
}

llvm::FunctionCallee ModuleContext::rangeOkFunction() {
  return runtime("range_ok", llvm::FunctionType::get(i32, {i64, i64}, false));
}

llvm::FunctionCallee ModuleContext::strlenFunction() {
  return runtime("strlen",
                 llvm::FunctionType::get(i64, {ptr, i64, ptr}, false));
}

llvm::FunctionCallee ModuleContext::limitFailFunction() {
  llvm::FunctionCallee callee = runtime(
      "limit_fail", llvm::FunctionType::get(llvm::Type::getVoidTy(context),
                                            {i64, i64, i64, ptr}, false));
  slowPath(callee, module, options);
  return callee;
}

llvm::FunctionCallee ModuleContext::boundsFailFunction() {
  llvm::FunctionCallee callee = runtime(
      "bounds_fail", llvm::FunctionType::get(llvm::Type::getVoidTy(context),
                                             {i64, i64, i64, i64, ptr}, false));
  slowPath(callee, module, options);
  return callee;
}

llvm::FunctionCallee ModuleContext::convertFailFunction() {
  llvm::FunctionCallee callee =
      runtime("convert_fail",
              llvm::FunctionType::get(llvm::Type::getVoidTy(context),
                                      {i64, i64, i64, i64, ptr}, false));
  slowPath(callee, module, options);
  return callee;
}

llvm::FunctionCallee ModuleContext::convertStringFunction() {
  return runtime("convert_string",
                 llvm::FunctionType::get(llvm::Type::getVoidTy(context),
                                         {i64, i64, ptr}, false));
}

llvm::FunctionCallee ModuleContext::markerBound() {
  llvm::StructType *answer = llvm::StructType::get(context, {i64, i64});
  llvm::FunctionCallee callee = module.getOrInsertFunction(
      BoundMarker,
      llvm::FunctionType::get(answer, {ptr, ptr, ptr, i64, i64}, false));
  // (Not `keep`: two questions about one pointer are one.)
  if (auto *function = llvm::dyn_cast<llvm::Function>(callee.getCallee())) {
    function->setDoesNotThrow();
    function->setMemoryEffects(
        llvm::MemoryEffects::inaccessibleMemOnly(llvm::ModRefInfo::Ref));
    function->addFnAttr(llvm::Attribute::WillReturn);
    if (cheap(options))
      function->addFnAttr("call-inline-cost", "5");
    for (llvm::Argument &argument : function->args())
      if (argument.getType()->isPointerTy())
        argument.addAttr(llvm::Attribute::getWithCaptureInfo(
            context, llvm::CaptureInfo::none()));
  }
  return callee;
}

llvm::FunctionCallee ModuleContext::boundFunction() {
  return runtime("bound", llvm::FunctionType::get(
                              llvm::StructType::get(context, {i64, i64}),
                              {ptr, ptr, ptr}, false));
}

llvm::FunctionCallee ModuleContext::foundFailFunction() {
  llvm::FunctionCallee callee =
      runtime("found_fail",
              llvm::FunctionType::get(llvm::Type::getVoidTy(context),
                                      {i64, i64, i64, i64, ptr, ptr}, false));
  slowPath(callee, module, options);
  return callee;
}

llvm::GlobalVariable *ModuleContext::shadowDescriptor() {
  if (descriptor != nullptr)
    return descriptor;
  auto *type = llvm::StructType::get(context, {i64, i64, i32});
  descriptor = module.getOrInsertGlobal("__weavec_rt_shadow", type);
  return descriptor;
}

/// Where a report names `location`: past the frames inlined from artificial
/// functions (`__attribute__((artificial))`, as the C library's fortified
/// wrappers are) and, RFC 0039, from the unit's system headers (the C++
/// library's), at their call site.
const llvm::DILocation *
ModuleContext::reportedAt(const llvm::DILocation *at) const {
  const UnsafeRegions *unit = options.unsafe.get();
  while (at->getInlinedAt() != nullptr) {
    const llvm::DISubprogram *function = at->getScope()->getSubprogram();
    const auto [known, added] =
        systemFiles.try_emplace(at->getScope()->getFile(), false);
    if (added && unit != nullptr)
      known->second = unit->isSystemFile(
          UnsafeRegions::normalize(at->getFilename(), at->getDirectory()));
    if (function == nullptr || (!function->isArtificial() && !known->second))
      break;
    at = at->getInlinedAt();
  }
  return at;
}

std::string fileName(const llvm::DIFile *file,
                     const llvm::DICompileUnit *unit) {
  if (file == nullptr)
    return {};
  const llvm::StringRef name = file->getFilename();
  const llvm::StringRef directory = file->getDirectory();
  if (directory.empty() || llvm::sys::path::is_absolute(name) ||
      (unit != nullptr && directory == unit->getDirectory()))
    return name.str();
  llvm::SmallString<256> path(directory);
  llvm::sys::path::append(path, name);
  return std::string(path);
}

ModuleContext::Position
ModuleContext::namedPosition(const llvm::DebugLoc &location) const {
  if (!location)
    return {};
  const llvm::DILocation *at = reportedAt(location.get());
  const llvm::DISubprogram *function = at->getScope()->getSubprogram();
  return {.file = fileName(at->getFile(),
                           function != nullptr ? function->getUnit() : nullptr),
          .line = at->getLine(),
          .column = at->getColumn()};
}

ModuleContext::Position
ModuleContext::positionOf(const llvm::DebugLoc &location) const {
  Position position;
  if (!location)
    return position;
  const llvm::DILocation *at = reportedAt(location.get());
  position.file =
      UnsafeRegions::normalize(at->getFilename(), at->getDirectory());
  position.line = at->getLine();
  position.column = at->getColumn();
  return position;
}

bool ModuleContext::isUnsafe(const llvm::DebugLoc &location) const {
  if (!options.unsafe || options.unsafe->empty() || !location)
    return false;
  const Position position = positionOf(location);
  return options.unsafe->contains(position.file, position.line,
                                  position.column);
}

llvm::Constant *ModuleContext::site(const llvm::DebugLoc &location,
                                    unsigned flags) {
  if (options.mode == GuardOptions::Mode::Report)
    flags |= SiteReport;
  llvm::Constant *file = llvm::ConstantPointerNull::get(ptr);
  unsigned line = 0;
  unsigned column = 0;
  if (location) {
    const Position at = namedPosition(location);
    line = at.line;
    column = at.column;
    file = text(at.file);
  }
  // RFC 0057 §5.1: a site at a call of a function with a declared contract
  // is followed by the place of the contract.
  const SafeUnit::Contract *contract = nullptr;
  if (const auto found = contractSites.find({file, line, column});
      found != contractSites.end()) {
    contract = found->second;
    flags |= SiteContract;
  }
  llvm::Constant *&record = sites[{file, line, column, flags}];
  if (record != nullptr)
    return record;
  // RFC 0037 §11: the file as an offset from the record, so that the record
  // is read-only data the loader does not relocate.
  llvm::Type *i16 = llvm::Type::getInt16Ty(context);
  if (siteType == nullptr)
    siteType = llvm::StructType::get(context, {i64, i32, i16, i16});
  llvm::Type *type = siteType;
  if (contract != nullptr)
    type = llvm::ArrayType::get(siteType, 2);
  auto *global = new llvm::GlobalVariable(module, type, /*isConstant=*/true,
                                          llvm::GlobalValue::PrivateLinkage,
                                          nullptr, "__weavec.site");
  const auto recordOf = [&](llvm::Constant *name, unsigned atLine,
                            unsigned atColumn, unsigned atFlags,
                            unsigned index) {
    // (The second record's file is an offset from that record.)
    llvm::Constant *self =
        llvm::ConstantExpr::getAdd(llvm::ConstantExpr::getPtrToInt(global, i64),
                                   llvm::ConstantInt::get(i64, index * 16ULL));
    llvm::Constant *offset =
        name->isNullValue()
            ? llvm::ConstantInt::get(i64, 0)
            : llvm::ConstantExpr::getSub(
                  llvm::ConstantExpr::getPtrToInt(name, i64), self);
    return llvm::ConstantStruct::get(
        siteType, {offset, llvm::ConstantInt::get(i32, atLine),
                   llvm::ConstantInt::get(i16, std::min(atColumn, 0xFFFFU)),
                   llvm::ConstantInt::get(i16, atFlags)});
  };
  llvm::Constant *own = recordOf(file, line, column, flags, 0);
  if (contract != nullptr)
    global->setInitializer(llvm::ConstantArray::get(
        llvm::ArrayType::get(siteType, 2),
        {own, recordOf(text(contract->file), contract->line, contract->column,
                       0, 1)}));
  else
    global->setInitializer(own);
  global->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
  record = global;
  return record;
}

void ModuleContext::contractAt(const llvm::DebugLoc &location,
                               const SafeUnit::Contract &contract) {
  if (!location)
    return;
  const Position at = namedPosition(location);
  contractSites[{text(at.file), at.line, at.column}] = &contract;
}

llvm::FunctionCallee ModuleContext::foreignBeforeFunction() {
  return runtime("foreign_before", llvm::FunctionType::get(
                                       i32, {ptr, i64, ptr, ptr, i32}, false));
}

llvm::FunctionCallee ModuleContext::foreignAfterFunction() {
  return runtime("foreign_after",
                 llvm::FunctionType::get(llvm::Type::getVoidTy(context),
                                         {ptr, i32, i32}, false));
}

unsigned ModuleContext::row(const llvm::Function &function,
                            const llvm::DebugLoc &location,
                            llvm::StringRef operation, std::uint64_t bytes,
                            LedgerRow::Outcome outcome,
                            llvm::StringRef reason) {
  EnforcementLedger *ledger = options.ledger.get();
  if (ledger == nullptr)
    return 0;
  const Position position = positionOf(location);
  LedgerRow row;
  row.function = function.getName().str();
  row.file = position.file;
  row.line = position.line;
  row.column = position.column;
  row.operation = operation.str();
  row.bytes = bytes;
  row.outcome = outcome;
  row.reason = reason.str();
  return ledger->add(std::move(row));
}

void ModuleContext::copy(unsigned row, bool stays, llvm::StringRef reason) {
  if (EnforcementLedger *ledger = options.ledger.get())
    ledger->copy(row, stays, reason);
}

void ModuleContext::reason(unsigned row, llvm::StringRef reason) {
  if (EnforcementLedger *ledger = options.ledger.get())
    ledger->setReason(row, reason);
}

llvm::Constant *ModuleContext::text(llvm::StringRef value) {
  llvm::Constant *&global = files[value];
  if (global == nullptr) {
    auto *array = llvm::ConstantDataArray::getString(context, value);
    auto *string = new llvm::GlobalVariable(
        module, array->getType(), /*isConstant=*/true,
        llvm::GlobalValue::PrivateLinkage, array, "__weavec.file");
    string->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
    string->setAlignment(llvm::Align(1));
    global = string;
  }
  return global;
}

llvm::Constant *
ModuleContext::relative(llvm::Constant *target, llvm::GlobalVariable *record,
                        llvm::ArrayRef<unsigned> indices) const {
  llvm::SmallVector<llvm::Constant *, 4> path;
  for (const unsigned index : indices)
    path.push_back(llvm::ConstantInt::get(i32, index));
  llvm::Constant *field = llvm::ConstantExpr::getInBoundsGetElementPtr(
      record->getValueType(), record, path);
  return llvm::ConstantExpr::getSub(
      llvm::ConstantExpr::getPtrToInt(target, i64),
      llvm::ConstantExpr::getPtrToInt(field, i64));
}

bool ModuleContext::isRuntimeName(llvm::StringRef name) {
  return name.starts_with("__weavec_") || name.starts_with("__weavec.") ||
         name.starts_with("__ubsan_handle_");
}

//===----------------------------------------------------------------------===//
// FunctionContext
//===----------------------------------------------------------------------===//

FunctionContext::FunctionContext(ModuleContext &module,
                                 llvm::Function &function)
    : module(module), function(function) {
  // The descriptor's loads come first, after the allocas; code that must run
  // first at entry goes right after them, which no pass removes.
  llvm::BasicBlock &entry = function.getEntryBlock();
  auto at = entry.getFirstInsertionPt();
  while (at != entry.end() && llvm::isa<llvm::AllocaInst>(*at))
    ++at;
  llvm::IRBuilder<> builder(&entry, at);
  llvm::GlobalVariable *descriptor = module.shadowDescriptor();
  llvm::Type *type = descriptor->getValueType();
  auto *base = builder.CreateLoad(module.ptr,
                                  builder.CreateStructGEP(type, descriptor, 0),
                                  "weavec.shadow.base");
  auto *mask = builder.CreateLoad(module.i64,
                                  builder.CreateStructGEP(type, descriptor, 1),
                                  "weavec.shadow.mask");
  loaded = {.base = base, .mask = mask};
  anchor = mask;
}

FunctionContext::~FunctionContext() {
  // Unused when the function guards nothing.
  for (llvm::Value *value : {loaded.mask, loaded.base})
    if (auto *load = llvm::dyn_cast<llvm::LoadInst>(value);
        load != nullptr && load->use_empty())
      load->eraseFromParent();
}

llvm::Instruction *FunctionContext::entry() const {
  return anchor->getNextNode();
}

ShadowValues FunctionContext::shadow() {
  return loaded;
}

llvm::Value *FunctionContext::shadowAddress(llvm::IRBuilder<> &builder,
                                            llvm::Value *address) {
  const ShadowValues values = shadow();
  llvm::Value *index =
      builder.CreateAnd(builder.CreateLShr(address, 4), values.mask);
  return builder.CreateGEP(module.i8, values.base, index);
}

/// Weights that make a branch's true edge the cold one.
static llvm::MDNode *unlikely(llvm::LLVMContext &context) {
  return llvm::MDBuilder(context).createUnlikelyBranchWeights();
}

void FunctionContext::slowGuard(llvm::IRBuilder<> &builder,
                                llvm::Value *address, llvm::Value *width,
                                llvm::Constant *site,
                                llvm::ArrayRef<Member> members) {
  if (members.empty()) {
    ModuleContext::callSlow(builder, module.guardFunction(),
                            {address, width, site});
    return;
  }
  for (const Member &member : members)
    ModuleContext::callSlow(builder, module.guardFunction(),
                            {builder.CreatePtrToInt(member.pointer, module.i64),
                             llvm::ConstantInt::get(module.i64, member.width),
                             member.site});
}

void FunctionContext::emitGuard(llvm::Instruction *before, llvm::Value *pointer,
                                std::uint64_t width, llvm::Align alignment,
                                llvm::Constant *site, llvm::Value *nullBase,
                                llvm::ArrayRef<Member> members,
                                RootCheck root) {
  llvm::LLVMContext &context = module.context;
  llvm::IRBuilder<> builder(before);
  llvm::Value *address = builder.CreatePtrToInt(pointer, module.i64);
  const bool little = module.layout.isLittleEndian();
  if (width == 0)
    return;
  // RFC 0037 §8.2: all but the one-granule form test the color apart.
  const bool oneGranule =
      width <= 16 && llvm::isPowerOf2_64(width) && alignment.value() >= width;
  if (root && !oneGranule) {
    colorCheck(before, address, llvm::ConstantInt::get(module.i64, width), site,
               root);
    builder.SetInsertPoint(before);
  }
  if (width > 113 || (!little && width > 16)) {
    if (members.empty()) {
      builder.CreateCall(
          module.rangeFunction(),
          {address, llvm::ConstantInt::get(module.i64, width), site});
      return;
    }
    slowGuard(builder, address, nullptr, site, members);
    return;
  }
  // One granule: a power of two at most 16 whose alignment keeps it in one.
  const bool single =
      width <= 16 && llvm::isPowerOf2_64(width) && alignment.value() >= width;
  llvm::Value *nullTest = nullptr;
  // A null root's shadow is poison, so the color test sends it to the
  // check block, where the null test can wait.
  const bool nullInCheck =
      single && root && nullBase != nullptr && root.root == nullBase;
  auto makeNullTest = [&](llvm::IRBuilder<> &at) {
    return at.CreateICmpEQ(
        nullBase, llvm::ConstantPointerNull::get(
                      llvm::cast<llvm::PointerType>(nullBase->getType())));
  };
  if (nullBase != nullptr && !nullInCheck)
    nullTest = makeNullTest(builder);
  llvm::Value *shadowAt = shadowAddress(builder, address);
  llvm::Value *offset = builder.CreateAnd(address, 15);
  if (single) {
    llvm::LoadInst *value = builder.CreateLoad(module.i8, shadowAt);
    llvm::Value *nonzero =
        root ? builder.CreateICmpNE(builder.CreateZExt(value, module.i32),
                                    root.shadow)
             : builder.CreateICmpSLT(value,
                                     llvm::ConstantInt::get(module.i8, 0));
    llvm::Value *slowish =
        nullTest != nullptr ? builder.CreateOr(nonzero, nullTest) : nonzero;
    llvm::Instruction *check = llvm::SplitBlockAndInsertIfThen(
        slowish, before, /*Unreachable=*/false, unlikely(context));
    builder.SetInsertPoint(check);
    if (nullInCheck)
      nullTest = makeNullTest(builder);
    if (nullTest != nullptr) {
      llvm::Instruction *null = llvm::SplitBlockAndInsertIfThen(
          nullTest, check, false, unlikely(context));
      llvm::IRBuilder<> atNull(null);
      ModuleContext::callSlow(atNull, module.nullFunction(), {address, site});
      builder.SetInsertPoint(check);
    }
    llvm::Value *last = builder.CreateTrunc(
        builder.CreateAdd(offset,
                          llvm::ConstantInt::get(module.i64, width - 1)),
        module.i8);
    // Poison, or a partial granule the access ends past. (Without a root
    // only a byte with its sign bit set comes here.)
    llvm::Value *bad = builder.CreateOr(
        builder.CreateICmpUGE(value, llvm::ConstantInt::get(module.i8, 0xF0)),
        builder.CreateICmpUGE(
            last,
            builder.CreateAnd(value, llvm::ConstantInt::get(module.i8, 15))));
    if (root)
      bad = builder.CreateAnd(
          builder.CreateICmpSLT(value, llvm::ConstantInt::get(module.i8, 0)),
          bad);
    // RFC 0037 §8.2: with a root, a byte of another color joins the cold
    // call, which decides the guard and the color at once; a partial
    // granule of the root's color class needs no call.
    if (root && root.monitorSite == nullptr && members.empty()) {
      llvm::Value *rootByte = builder.CreateTrunc(root.shadow, module.i8);
      auto classOf = [&](llvm::Value *byte) {
        return builder.CreateSelect(
            builder.CreateICmpSLT(byte, llvm::ConstantInt::get(module.i8, 0)),
            builder.CreateAnd(builder.CreateLShr(byte, 4), 7),
            builder.CreateAnd(byte, 7));
      };
      auto whole = [&](llvm::Value *byte) {
        return builder.CreateICmpSGE(byte,
                                     llvm::ConstantInt::get(module.i8, 0));
      };
      llvm::Value *differs = builder.CreateOr(
          builder.CreateAnd(builder.CreateAnd(whole(value), whole(rootByte)),
                            builder.CreateICmpNE(value, rootByte)),
          builder.CreateICmpNE(classOf(value), classOf(rootByte)));
      llvm::Instruction *slow = llvm::SplitBlockAndInsertIfThen(
          builder.CreateOr(bad, differs), check, false, unlikely(context));
      llvm::IRBuilder<> at(slow);
      ModuleContext::callSlow(at, module.guardJumpFunction(),
                              {address,
                               llvm::ConstantInt::get(module.i64, width),
                               at.CreatePtrToInt(root.root, module.i64),
                               at.CreateZExt(rootByte, module.i64), site});
      return;
    }
    llvm::Instruction *slow =
        llvm::SplitBlockAndInsertIfThen(bad, check, false, unlikely(context));
    llvm::IRBuilder<> at(slow);
    slowGuard(at, address, llvm::ConstantInt::get(module.i64, width), site,
              members);
    if (root) {
      builder.SetInsertPoint(check);
      llvm::Value *rootByte = builder.CreateTrunc(root.shadow, module.i8);
      llvm::Value *differs = builder.CreateICmpNE(value, rootByte);
      llvm::Instruction *jump = llvm::SplitBlockAndInsertIfThen(
          differs, check, false, unlikely(context));
      llvm::IRBuilder<> atJump(jump);
      ModuleContext::callSlow(
          atJump, module.jumpFunction(),
          {address, llvm::ConstantInt::get(module.i64, width),
           atJump.CreatePtrToInt(root.root, module.i64),
           atJump.CreateZExt(rootByte, module.i64),
           root.monitorSite != nullptr ? root.monitorSite : site});
    }
    return;
  }
  if (width <= 16) {
    // At most two granules: the first byte's and the last byte's. Both 0,
    // the access passes; otherwise the first must be 0 when the access
    // leaves its granule, and the last must hold the last byte.
    // The fast path loads the two shadow bytes from the first one: both 0,
    // the access passes (the second may be a granule the access does not
    // reach, which can only send it to the exact check).
    llvm::Value *lastAddress = builder.CreateAdd(
        address, llvm::ConstantInt::get(module.i64, width - 1));
    llvm::Value *nonzero = nullptr;
    llvm::Value *first = nullptr;
    llvm::Value *last = nullptr;
    if (little) {
      llvm::Value *pair = builder.CreateAlignedLoad(
          llvm::Type::getInt16Ty(context), shadowAt, llvm::Align(1));
      nonzero = builder.CreateICmpNE(
          builder.CreateAnd(pair, llvm::ConstantInt::get(
                                      llvm::Type::getInt16Ty(context), 0x8080)),
          llvm::ConstantInt::get(llvm::Type::getInt16Ty(context), 0));
    } else {
      first = builder.CreateLoad(module.i8, shadowAt);
      last = builder.CreateLoad(module.i8, shadowAddress(builder, lastAddress));
      nonzero = builder.CreateICmpSLT(builder.CreateOr(first, last),
                                      llvm::ConstantInt::get(module.i8, 0));
    }
    llvm::Value *slowish =
        nullTest != nullptr ? builder.CreateOr(nonzero, nullTest) : nonzero;
    llvm::Instruction *check = llvm::SplitBlockAndInsertIfThen(
        slowish, before, false, unlikely(context));
    builder.SetInsertPoint(check);
    if (little) {
      first = builder.CreateLoad(module.i8, shadowAt);
      last = builder.CreateLoad(module.i8, shadowAddress(builder, lastAddress));
    }
    if (nullTest != nullptr) {
      llvm::Instruction *null = llvm::SplitBlockAndInsertIfThen(
          nullTest, check, false, unlikely(context));
      llvm::IRBuilder<> atNull(null);
      ModuleContext::callSlow(atNull, module.nullFunction(), {address, site});
      builder.SetInsertPoint(check);
    }
    llvm::Value *crosses = builder.CreateICmpNE(
        builder.CreateLShr(builder.CreateXor(address, lastAddress), 4),
        llvm::ConstantInt::get(module.i64, 0));
    llvm::Value *lastByte =
        builder.CreateTrunc(builder.CreateAnd(lastAddress, 15), module.i8);
    llvm::Value *bad = builder.CreateOr(
        builder.CreateAnd(
            crosses,
            builder.CreateICmpSLT(first, llvm::ConstantInt::get(module.i8, 0))),
        builder.CreateAnd(
            builder.CreateICmpSLT(last, llvm::ConstantInt::get(module.i8, 0)),
            builder.CreateOr(
                builder.CreateICmpUGE(last,
                                      llvm::ConstantInt::get(module.i8, 0xF0)),
                builder.CreateICmpUGE(
                    lastByte, builder.CreateAnd(last, llvm::ConstantInt::get(
                                                          module.i8, 15))))));
    llvm::Instruction *slow =
        llvm::SplitBlockAndInsertIfThen(bad, check, false, unlikely(context));
    llvm::IRBuilder<> at(slow);
    slowGuard(at, address, llvm::ConstantInt::get(module.i64, width), site,
              members);
    return;
  }
  chunkCheck(before, address, llvm::ConstantInt::get(module.i64, width), site,
             nullTest, shadowAt, {}, members);
}

void FunctionContext::colorCheck(llvm::Instruction *before,
                                 llvm::Value *address, llvm::Value *width,
                                 llvm::Constant *site, RootCheck root) {
  llvm::IRBuilder<> builder(before);
  llvm::LoadInst *value =
      builder.CreateLoad(module.i8, shadowAddress(builder, address));
  llvm::Value *rootByte = builder.CreateTrunc(root.shadow, module.i8);
  llvm::Value *differs = builder.CreateAnd(
      builder.CreateICmpNE(builder.CreateZExt(value, module.i32), root.shadow),
      builder.CreateICmpNE(value, rootByte));
  llvm::Instruction *jump = llvm::SplitBlockAndInsertIfThen(
      differs, before, false, unlikely(module.context));
  llvm::IRBuilder<> at(jump);
  ModuleContext::callSlow(
      at, module.jumpFunction(),
      {address, at.CreateZExtOrTrunc(width, module.i64),
       at.CreatePtrToInt(root.root, module.i64),
       at.CreateZExt(rootByte, module.i64),
       root.monitorSite != nullptr ? root.monitorSite : site});
}

void FunctionContext::chunkCheckString(llvm::Instruction *before,
                                       llvm::Value *pointer,
                                       std::uint64_t bound,
                                       llvm::Constant *site) {
  llvm::IRBuilder<> builder(before);
  llvm::Value *address = builder.CreatePtrToInt(pointer, module.i64);
  // The slow path takes the pointer, the bound and the site, as the
  // runtime's string guard does.
  chunkCheck(before, address, llvm::ConstantInt::get(module.i64, bound), site,
             nullptr, nullptr, module.strlenFunction());
}

void FunctionContext::chunkCheck(llvm::Instruction *before,
                                 llvm::Value *address, llvm::Value *width,
                                 llvm::Constant *site, llvm::Value *nullTest,
                                 llvm::Value *shadowAt,
                                 llvm::FunctionCallee slow,
                                 llvm::ArrayRef<Member> members) {
  // Up to eight granules: the shadow bytes of every granule the access
  // touches but the last must be 0, and the last must be 0 or hold more
  // bytes than the access uses of it.
  llvm::LLVMContext &context = module.context;
  llvm::IRBuilder<> builder(before);
  if (shadowAt == nullptr)
    shadowAt = shadowAddress(builder, address);
  // A constant width: the fast path tests every granule the access could
  // touch, whatever its offset in the first, with one load and a constant
  // mask; a granule it does not reach can only send it to the exact check
  // below.
  llvm::Instruction *exactBefore = before;
  if (const auto *constant = llvm::dyn_cast<llvm::ConstantInt>(width);
      constant != nullptr && !constant->isZero() &&
      constant->getZExtValue() <= 113) {
    const std::uint64_t reach = (15 + constant->getZExtValue() + 15) / 16;
    llvm::Value *fast = nullptr;
    if (reach <= 2) {
      llvm::Type *type =
          llvm::Type::getIntNTy(context, 8 * static_cast<unsigned>(reach));
      fast = builder.CreateICmpNE(
          builder.CreateAnd(
              builder.CreateAlignedLoad(type, shadowAt, llvm::Align(1)),
              llvm::ConstantInt::get(type, 0x8080808080808080ULL)),
          llvm::ConstantInt::get(type, 0));
    } else {
      const std::uint64_t mask = reach >= 8
                                     ? ~std::uint64_t{0}
                                     : (std::uint64_t{1} << (8 * reach)) - 1;
      fast = builder.CreateICmpNE(
          builder.CreateAnd(
              builder.CreateAlignedLoad(module.i64, shadowAt, llvm::Align(1)),
              mask & 0x8080808080808080ULL),
          llvm::ConstantInt::get(module.i64, 0));
    }
    if (nullTest != nullptr)
      fast = builder.CreateOr(fast, nullTest);
    llvm::Instruction *exact =
        llvm::SplitBlockAndInsertIfThen(fast, before, false, unlikely(context));
    builder.SetInsertPoint(exact);
    exactBefore = exact;
  }
  llvm::Value *offset = builder.CreateAnd(address, 15);
  llvm::Value *lastOffset = builder.CreateAdd(
      offset, builder.CreateSub(width, llvm::ConstantInt::get(module.i64, 1)));
  llvm::Value *granules = builder.CreateLShr(lastOffset, 4);
  llvm::LoadInst *chunk =
      builder.CreateAlignedLoad(module.i64, shadowAt, llvm::Align(1));
  llvm::Value *bits = builder.CreateShl(granules, 3);
  llvm::Value *restMask = builder.CreateSub(
      builder.CreateShl(llvm::ConstantInt::get(module.i64, 1), bits),
      llvm::ConstantInt::get(module.i64, 1));
  llvm::Value *rest = builder.CreateAnd(
      builder.CreateAnd(chunk, restMask),
      llvm::ConstantInt::get(module.i64, 0x8080808080808080ULL));
  llvm::Value *lastValue =
      builder.CreateTrunc(builder.CreateLShr(chunk, bits), module.i8);
  llvm::Value *nonzero = builder.CreateOr(
      builder.CreateICmpNE(rest, llvm::ConstantInt::get(module.i64, 0)),
      builder.CreateICmpSLT(lastValue, llvm::ConstantInt::get(module.i8, 0)));
  llvm::Value *slowish =
      nullTest != nullptr ? builder.CreateOr(nonzero, nullTest) : nonzero;
  llvm::Instruction *check = llvm::SplitBlockAndInsertIfThen(
      slowish, exactBefore, false, unlikely(context));
  builder.SetInsertPoint(check);
  if (nullTest != nullptr) {
    llvm::Instruction *null = llvm::SplitBlockAndInsertIfThen(
        nullTest, check, false, unlikely(context));
    llvm::IRBuilder<> atNull(null);
    ModuleContext::callSlow(atNull, module.nullFunction(), {address, site});
    builder.SetInsertPoint(check);
  }
  llvm::Value *lastByte =
      builder.CreateTrunc(builder.CreateAnd(lastOffset, 15), module.i8);
  llvm::Value *bad = builder.CreateOr(
      builder.CreateICmpNE(rest, llvm::ConstantInt::get(module.i64, 0)),
      builder.CreateAnd(
          builder.CreateICmpSLT(lastValue,
                                llvm::ConstantInt::get(module.i8, 0)),
          builder.CreateOr(
              builder.CreateICmpUGE(lastValue,
                                    llvm::ConstantInt::get(module.i8, 0xF0)),
              builder.CreateICmpUGE(
                  lastByte,
                  builder.CreateAnd(lastValue,
                                    llvm::ConstantInt::get(module.i8, 15))))));
  llvm::Instruction *slowPath =
      llvm::SplitBlockAndInsertIfThen(bad, check, false, unlikely(context));
  llvm::IRBuilder<> at(slowPath);
  if (slow.getCallee() == nullptr)
    slowGuard(at, address, width, site, members);
  else
    at.CreateCall(slow, {at.CreateIntToPtr(address, module.ptr), width, site});
}

void FunctionContext::emitRange(llvm::Instruction *before, llvm::Value *pointer,
                                llvm::Value *length, llvm::Constant *site) {
  llvm::IRBuilder<> builder(before);
  llvm::Value *address = builder.CreatePtrToInt(pointer, module.i64);
  llvm::Value *bytes = builder.CreateZExtOrTrunc(length, module.i64);
  if (!module.layout.isLittleEndian()) {
    builder.CreateCall(module.rangeFunction(), {address, bytes, site});
    return;
  }
  // From 1 to 113 bytes, inline; the rest, and 0, through the runtime.
  llvm::Value *small = builder.CreateICmpULT(
      builder.CreateSub(bytes, llvm::ConstantInt::get(module.i64, 1)),
      llvm::ConstantInt::get(module.i64, 113));
  llvm::Instruction *inlineTerm = nullptr;
  llvm::Instruction *callTerm = nullptr;
  llvm::SplitBlockAndInsertIfThenElse(small, before, &inlineTerm, &callTerm);
  llvm::IRBuilder<>(callTerm).CreateCall(module.rangeFunction(),
                                         {address, bytes, site});
  chunkCheck(inlineTerm, address, bytes, site, nullptr, nullptr);
}

void FunctionContext::writeShadow(llvm::Instruction *before,
                                  llvm::Value *pointer,
                                  llvm::ArrayRef<ShadowRun> runs) {
  if (runs.empty())
    return;
  llvm::IRBuilder<> builder(before);
  const ShadowValues values = shadow();
  // Before the shadow exists `mask` is 0 and every index is 0: nothing is
  // written.
  llvm::Value *ready =
      builder.CreateICmpNE(values.mask, llvm::ConstantInt::get(module.i64, 0));
  llvm::Instruction *write =
      llvm::SplitBlockAndInsertIfThen(ready, before, false);
  builder.SetInsertPoint(write);
  llvm::Value *address = builder.CreatePtrToInt(pointer, module.i64);
  llvm::Value *start = shadowAddress(builder, address);
  // Short runs are stored a word at a time; a run of 64 granules or more
  // is a memset, and one of RuntimeRun granules or more goes to the
  // runtime, which writes only what lies on the thread's stack.
  constexpr std::uint64_t MemsetRun = 64;
  constexpr std::uint64_t RuntimeRun = 4096;
  llvm::SmallVector<std::uint8_t, 64> pending;
  std::uint64_t pendingAt = 0;
  auto flush = [&] {
    std::size_t at = 0;
    while (at < pending.size()) {
      // The widest store that fits, little-endian.
      unsigned width = 1;
      if (module.layout.isLittleEndian())
        for (const unsigned candidate : {8U, 4U, 2U})
          if (at + candidate <= pending.size()) {
            width = candidate;
            break;
          }
      std::uint64_t word = 0;
      for (unsigned i = 0; i < width; ++i)
        word |= static_cast<std::uint64_t>(pending[at + i]) << (8 * i);
      builder.CreateAlignedStore(
          llvm::ConstantInt::get(
              llvm::IntegerType::get(module.context, 8 * width), word),
          builder.CreateConstInBoundsGEP1_64(module.i8, start, pendingAt + at),
          llvm::Align(1));
      at += width;
    }
    pending.clear();
  };
  std::uint64_t at = 0;
  for (const ShadowRun &run : runs) {
    if (run.count < MemsetRun) {
      if (pending.empty())
        pendingAt = at;
      pending.append(run.count, run.value);
      at += run.count;
      continue;
    }
    flush();
    if (run.count >= RuntimeRun) {
      builder.CreateCall(
          module.runtime("frame_shadow",
                         llvm::FunctionType::get(
                             llvm::Type::getVoidTy(module.context),
                             {module.i64, module.i64, module.i64}, false)),
          {builder.CreateAdd(address,
                             llvm::ConstantInt::get(module.i64, at * 16)),
           llvm::ConstantInt::get(module.i64, run.count * 16),
           llvm::ConstantInt::get(module.i64, run.value)});
    } else {
      builder.CreateMemSet(
          builder.CreateConstInBoundsGEP1_64(module.i8, start, at),
          llvm::ConstantInt::get(module.i8, run.value), run.count,
          llvm::MaybeAlign(1));
    }
    at += run.count;
  }
  flush();
}

/// In a build with assertions, the function each pass leaves is valid IR:
/// a broken one fails at the pass that broke it, not in the back end.
static void verified([[maybe_unused]] const llvm::Function &function) {
#ifndef NDEBUG
  if (llvm::verifyFunction(function, &llvm::errs()))
    llvm::report_fatal_error(llvm::Twine("weavec: a guard pass broke ") +
                             function.getName());
#endif
}

} // namespace guard

/// The checker's markers are declared with an `asm` label, which Clang writes
/// with `\01` first where the platform prefixes C's names (Darwin). They are
/// known by the label alone from here on.
static void nameMarkers(llvm::Module &module) {
  for (llvm::Function &function : module)
    if (function.getName().starts_with("\1__weavec."))
      function.setName(function.getName().drop_front().str());
}

llvm::PreservedAnalyses GuardInsertPass::run(llvm::Module &module,
                                             llvm::ModuleAnalysisManager &) {
  if (module.getDataLayout().getPointerSizeInBits() != 64)
    return llvm::PreservedAnalyses::all();
  nameMarkers(module);
  // Code that no path reaches (what follows a label that no `goto` names) is
  // still there without optimization. It needs no guard, and it has no place
  // in the dominator trees that the passes ask.
  for (llvm::Function &function : module)
    if (!function.isDeclaration())
      llvm::EliminateUnreachableBlocks(function);
  guard::ModuleContext context(module, options);
  guard::dropEmptied(context, module);
  // RFC 0056 §2: the checker's arrival marks, before anything replaces the
  // values they name.
  guard::readArrivals(context, module);
  // RFC 0062: before anything looks for the functions that calls name.
  guard::expandChanges(context, module);
  // RFC 0051: nothing undefined in a safe function, before anything else
  // reads its code.
  for (llvm::Function &function : module)
    if (!guard::skips(function) && guard::definesSafe(context, function)) {
      guard::inlineVectorWrappers(context, function);
      guard::defineSafe(context, function);
    }
  for (llvm::Function &function : module) {
    guard::keepLibraryTraps(function);
    if (!guard::skips(function))
      guard::copyPassed(context, function);
  }
  guard::defineNull(context, module);
  guard::defineAllocations(context, module);
  guard::emitDefinitions(context);
  guard::thunkLibraryAddresses(context, module);
  // RFC 0045: before the safe functions are prepared, which clones see.
  guard::prepareFast(context, module);
  // RFC 0054: the checked conversions, tagged unions and recorded locals
  // of safe functions, and the types of allocations a unit that does not
  // pool records.
  for (llvm::Function &function : module)
    if (!guard::skips(function)) {
      guard::expandTypeMarkers(context, function);
      guard::recordLocals(context, function);
    }
  guard::dropTypeMarkerDeclarations(module);
  guard::noteAllocations(context, module);
  // RFC 0058 §4: the records that exempt a store from its mark, from the
  // annotations, before they are read and removed.
  guard::recordReferences(context, module);
  // RFC 0042 §5: the field annotations, read before anything moves them.
  guard::readTypedFields(context, module);
  // RFC 0041: safe functions first, which may split one into an entry and
  // its body (amendment 18), so that every caller sees the split.
  std::vector<llvm::Function *> safe;
  for (llvm::Function &function : module)
    if (!guard::skips(function) && guard::isSafe(context, function))
      safe.push_back(&function);
  // RFC 0048 §5.1: the locals whose address is kept, in every function.
  if (options.safe != nullptr && options.safe->cxx)
    for (llvm::Function &function : module)
      if (!guard::skips(function))
        guard::placeLocals(context, function);
  for (llvm::Function *function : safe)
    guard::prepareSafe(context, *function);
  for (llvm::Function &function : module)
    if (!guard::skips(function)) {
      guard::insertGuards(context, function);
      if (guard::isSafe(context, function))
        guard::boundSafe(context, function);
      else
        guard::boundTables(context, function);
      guard::verified(function);
    }
  guard::pruneHeld(context);
  guard::splitCopies(context, module);
  return llvm::PreservedAnalyses::none();
}

llvm::PreservedAnalyses GuardPrunePass::run(llvm::Function &function,
                                            llvm::FunctionAnalysisManager &) {
  if (guard::skips(function))
    return llvm::PreservedAnalyses::all();
  guard::ModuleContext context(*function.getParent(), options);
  // RFC 0058 amendment 2: before the function is inlined into the program.
  guard::widenScopes(function);
  guard::pruneGuards(context, function);
  guard::dropZeroLocals(function);
  guard::verified(function);
  return llvm::PreservedAnalyses::none();
}

llvm::PreservedAnalyses
GuardLoopPass::run(llvm::Function &function,
                   llvm::FunctionAnalysisManager &analyses) {
  // Verify mode keeps every guard as the monitor of its rule.
  if (guard::skips(function) || options.mode == GuardOptions::Mode::Verify ||
      function.getParent()->getDataLayout().getPointerSizeInBits() != 64)
    return llvm::PreservedAnalyses::all();
  guard::ModuleContext context(*function.getParent(), options);
  const bool dropped = guard::dropBounded(context, function, analyses);
  const bool changed =
      guard::versionLoops(context, function, analyses) || dropped;
  guard::verified(function);
  return changed ? llvm::PreservedAnalyses::none()
                 : llvm::PreservedAnalyses::all();
}

llvm::PreservedAnalyses
GuardRefsPass::run(llvm::Function &function,
                   llvm::FunctionAnalysisManager &analyses) {
  if (guard::skips(function) ||
      function.getParent()->getDataLayout().getPointerSizeInBits() != 64)
    return llvm::PreservedAnalyses::all();
  guard::ModuleContext context(*function.getParent(), options);
  guard::markReferences(context, function,
                        &analyses.getResult<llvm::AAManager>(function));
  guard::verified(function);
  return llvm::PreservedAnalyses::none();
}

llvm::PreservedAnalyses
GuardExpandPass::run(llvm::Module &module,
                     llvm::ModuleAnalysisManager &analyses) {
  if (module.getDataLayout().getPointerSizeInBits() != 64)
    return llvm::PreservedAnalyses::all();
  guard::ModuleContext context(module, options);
  // RFC 0054 §2.2: the checked objects are their pointers again.
  guard::dropObjects(module);
  // RFC 0056 §2: each question is the runtime's call.
  guard::expandBounds(context, module);
  auto &functions =
      analyses.getResult<llvm::FunctionAnalysisManagerModuleProxy>(module)
          .getManager();
  std::vector<llvm::Function *> work;
  for (llvm::Function &function : module)
    if (!guard::skips(function))
      work.push_back(&function);
  for (llvm::Function *function : work) {
    guard::expandGuards(context, *function, functions);
    guard::expandRecords(context, *function);
    guard::verified(*function);
    functions.invalidate(*function, llvm::PreservedAnalyses::none());
  }
  // RFC 0058 §3: the marks, after the guards they would have split.
  guard::expandMarks(module);
  guard::instrumentGlobals(context);
  if (options.ledger)
    options.ledger->finish();
  return llvm::PreservedAnalyses::none();
}

void registerGuardPasses(clang::CodeGenOptions &codegen,
                         const GuardOptions &options) {
  codegen.PassBuilderCallbacks.emplace_back(
      [options](llvm::PassBuilder &builder) {
        builder.registerPipelineStartEPCallback(
            [options](llvm::ModulePassManager &passes,
                      llvm::OptimizationLevel /*level*/) {
              passes.addPass(GuardInsertPass(options));
            });
        builder.registerPeepholeEPCallback(
            [options](llvm::FunctionPassManager &passes,
                      llvm::OptimizationLevel /*level*/) {
              passes.addPass(GuardPrunePass(options));
            });
        builder.registerVectorizerStartEPCallback(
            [options](llvm::FunctionPassManager &passes,
                      llvm::OptimizationLevel /*level*/) {
              passes.addPass(GuardLoopPass(options));
              // RFC 0058 §3: the marks, before the vectorizers merge the
              // stores whose records exempt them.
              passes.addPass(GuardRefsPass(options));
            });
        builder.registerOptimizerLastEPCallback(
            [options](llvm::ModulePassManager &passes,
                      llvm::OptimizationLevel /*level*/,
                      llvm::ThinOrFullLTOPhase /*phase*/) {
              passes.addPass(GuardExpandPass(options));
            });
      });
}

} // namespace weavec::frontend

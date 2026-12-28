//===- GuardVectors.cpp - Accesses of the processor's own instructions ----===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0035 amendment 16: the memory that a vector instruction of the processor
// accesses where the program names one: `vld3q_u8`, `_mm256_maskload_epi32`,
// `_mm256_i32gather_epi32`. LLVM has loads and stores for the plain ones
// (`_mm_loadu_si128`, `vld1q_u8`); the others are intrinsics of the target,
// whose arguments say what is accessed:
//
//   - a structure load or store of Arm (`ld2` to `ld4`, `ld1x2`, their lanes
//     and replications) accesses the bytes of its vectors, or of one element
//     of each;
//   - a masked load or store of x86, a gather or a scatter accesses the lanes
//     that its mask selects;
//   - the vectors of a scalable size are accessed from the first lane that the
//     predicate selects to the last.
//
// And in a safe function the headers' functions around them (`_mm_loadu_si128`)
// are inlined first, so that their accesses are compared with the bounds the
// function holds, as its own are.
//
//===----------------------------------------------------------------------===//

#include "GuardPassImpl.h"

#include "llvm/Analysis/InlineCost.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Intrinsics.h"
#include "llvm/Transforms/Utils/Cloning.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace weavec::frontend::guard {

/// The bytes of the vectors in `type`: one, or a structure of them.
static std::uint64_t bytesOf(llvm::Type *type, const llvm::DataLayout &layout) {
  if (const auto *vectors = llvm::dyn_cast<llvm::StructType>(type)) {
    std::uint64_t bytes = 0;
    for (llvm::Type *each : vectors->elements())
      bytes += bytesOf(each, layout);
    return bytes;
  }
  const llvm::TypeSize size = layout.getTypeStoreSize(type);
  return size.isScalable() ? 0 : size.getFixedValue();
}

/// Arm's structure loads and stores, `name` without its prefix: the pointer is
/// the last argument.
static bool structureAccess(llvm::IntrinsicInst &call, llvm::StringRef name,
                            const llvm::DataLayout &layout,
                            std::vector<VectorAccess> &out) {
  const bool write = name.starts_with("st");
  if (!write && !name.starts_with("ld"))
    return false;
  llvm::Value *pointer = call.getArgOperand(call.arg_size() - 1);
  // (`ld2.v16i8.p0`: the vectors are named after the first point.)
  const llvm::StringRef kind = name.substr(2).split('.').first;
  std::uint64_t vectors = 0;
  std::uint64_t bytes = 0;
  llvm::Type *vector = nullptr;
  if (write) {
    for (const llvm::Value *argument : call.args())
      if (argument->getType()->isVectorTy()) {
        vector = argument->getType();
        bytes += bytesOf(vector, layout);
        ++vectors;
      }
  } else if (const auto *made =
                 llvm::dyn_cast<llvm::StructType>(call.getType());
             made != nullptr && made->getNumElements() != 0) {
    vector = made->getElementType(0);
    bytes = bytesOf(call.getType(), layout);
    vectors = made->getNumElements();
  }
  if (vector == nullptr || !pointer->getType()->isPointerTy())
    return false;
  // One element of each vector: a lane, or one that is replicated.
  if (kind.ends_with("lane") || kind.ends_with("r"))
    bytes = vectors * bytesOf(vector->getScalarType(), layout);
  out.push_back({.pointer = pointer,
                 .length = llvm::ConstantInt::get(
                     llvm::Type::getInt64Ty(call.getContext()), bytes),
                 .write = write});
  return true;
}

/// Adds the lanes of `element` bytes that `mask` selects: by its `i1`s, or by
/// the sign of each. `at` gives a lane's address.
static void addLanes(llvm::IRBuilder<> &builder, llvm::Value *mask,
                     unsigned count, std::uint64_t element, bool write,
                     llvm::function_ref<llvm::Value *(unsigned)> at,
                     std::vector<VectorAccess> &out) {
  auto *type = llvm::cast<llvm::FixedVectorType>(mask->getType());
  if (type->getElementType()->isFloatingPointTy())
    mask = builder.CreateBitCast(mask, llvm::VectorType::getInteger(type));
  for (unsigned lane = 0; lane < count; ++lane) {
    llvm::Value *enabled = builder.CreateExtractElement(mask, lane);
    if (!enabled->getType()->isIntegerTy(1))
      enabled = builder.CreateICmpSLT(
          enabled, llvm::Constant::getNullValue(enabled->getType()));
    out.push_back({.pointer = at(lane),
                   .length = builder.CreateSelect(
                       enabled, builder.getInt64(element), builder.getInt64(0)),
                   .write = write,
                   .enabled = enabled});
  }
}

/// A gather's or a scatter's lanes: `base` and an index of each, scaled.
static void indexed(llvm::IntrinsicInst &call, llvm::Value *base,
                    llvm::Value *indexes, llvm::Value *mask, llvm::Value *scale,
                    llvm::Type *data, bool write,
                    const llvm::DataLayout &layout,
                    std::vector<VectorAccess> &out) {
  const auto *values = llvm::dyn_cast<llvm::FixedVectorType>(data);
  const auto *from = llvm::dyn_cast<llvm::FixedVectorType>(indexes->getType());
  if (values == nullptr || from == nullptr ||
      !llvm::isa<llvm::FixedVectorType>(mask->getType()))
    return;
  llvm::IRBuilder<> builder(&call);
  llvm::Type *i64 = builder.getInt64Ty();
  llvm::Value *factor = builder.CreateZExt(scale, i64);
  const auto at = [&](unsigned lane) {
    return builder.CreateGEP(
        builder.getInt8Ty(), base,
        builder.CreateMul(builder.CreateSExt(
                              builder.CreateExtractElement(indexes, lane), i64),
                          factor));
  };
  addLanes(builder, mask,
           std::min(values->getNumElements(), from->getNumElements()),
           bytesOf(values->getElementType(), layout), write, at, out);
}

/// The instructions of x86, `name` without its prefix.
static void x86Access(llvm::IntrinsicInst &call, llvm::StringRef name,
                      const llvm::DataLayout &layout,
                      std::vector<VectorAccess> &out) {
  llvm::IRBuilder<> builder(&call);
  const auto argument = [&](unsigned index) {
    return call.getArgOperand(index);
  };
  const auto whole = [&](unsigned pointer, std::uint64_t bytes, bool write) {
    out.push_back({.pointer = argument(pointer),
                   .length = builder.getInt64(bytes),
                   .write = write});
  };
  // Lanes that follow each other at `base`.
  const auto masked = [&](unsigned base, unsigned mask, llvm::Type *data,
                          bool write) {
    const auto *vector = llvm::cast<llvm::FixedVectorType>(data);
    const std::uint64_t element = bytesOf(vector->getElementType(), layout);
    addLanes(
        builder, argument(mask), vector->getNumElements(), element, write,
        [&](unsigned lane) {
          return builder.CreateConstGEP1_64(builder.getInt8Ty(), argument(base),
                                            lane * element);
        },
        out);
  };
  if (name.starts_with("sse3.ldu") || name.starts_with("avx.ldu"))
    whole(0, bytesOf(call.getType(), layout), false);
  else if (name == "sse.ldmxcsr" || name == "sse.stmxcsr")
    whole(0, 4, name == "sse.stmxcsr");
  else if (name.starts_with("fxsave") || name.starts_with("fxrstor"))
    whole(0, 512, name.starts_with("fxsave"));
  else if (name == "sse2.maskmov.dqu")
    masked(2, 1, argument(0)->getType(), true);
  else if (name.contains(".maskload."))
    masked(0, 1, call.getType(), false);
  else if (name.contains(".maskstore."))
    masked(0, 1, argument(2)->getType(), true);
  else if (name.starts_with("avx2.gather") ||
           name.starts_with("avx512.mask.gather"))
    indexed(call, argument(1), argument(2), argument(3), argument(4),
            call.getType(), false, layout, out);
  else if (name.starts_with("avx512.mask.scatter"))
    indexed(call, argument(0), argument(2), argument(1), argument(4),
            argument(3)->getType(), true, layout, out);
}

/// A masked access of a scalable vector, or of `each` of them whose elements
/// alternate in memory: from the first lane the mask selects to the last.
static void scalableAccess(llvm::IntrinsicInst &call, llvm::Value *pointer,
                           llvm::Value *mask, llvm::Type *data, bool write,
                           const llvm::DataLayout &layout,
                           std::vector<VectorAccess> &out,
                           std::uint64_t each = 1) {
  const auto *vector = llvm::dyn_cast<llvm::ScalableVectorType>(data);
  if (vector == nullptr)
    return;
  llvm::IRBuilder<> builder(&call);
  llvm::Type *i64 = builder.getInt64Ty();
  const auto before = [&](llvm::Value *lanes) {
    return builder.CreateIntrinsic(i64, llvm::Intrinsic::experimental_cttz_elts,
                                   {lanes, builder.getFalse()});
  };
  llvm::Value *count =
      builder.CreateElementCount(i64, vector->getElementCount());
  llvm::Value *first = before(mask);
  llvm::Value *last =
      builder.CreateSub(count, before(builder.CreateVectorReverse(mask)));
  llvm::Value *none = builder.CreateICmpEQ(first, count);
  llvm::Value *size =
      builder.getInt64(each * bytesOf(vector->getElementType(), layout));
  llvm::Value *zero = builder.getInt64(0);
  out.push_back(
      {.pointer = builder.CreateGEP(
           builder.getInt8Ty(), pointer,
           builder.CreateSelect(none, zero, builder.CreateMul(first, size))),
       .length = builder.CreateSelect(
           none, zero, builder.CreateMul(builder.CreateSub(last, first), size)),
       .write = write});
}

/// Arm's scalable structure loads and stores (`svld3_u8`), and those that keep
/// out of the cache: `name` without its prefix. The predicate and the pointer
/// come last.
static void scalableStructure(llvm::IntrinsicInst &call, llvm::StringRef name,
                              const llvm::DataLayout &layout,
                              std::vector<VectorAccess> &out) {
  const bool write = name.starts_with("st");
  const llvm::StringRef kind = name.split('.').first.drop_front(2);
  if ((!write && !name.starts_with("ld")) || call.arg_size() < 2)
    return;
  std::uint64_t each = 1;
  if (kind != "nt1" && kind != "1" &&
      (kind.getAsInteger(10, each) || each < 2 || each > 4))
    return;
  llvm::Type *data = write ? call.getArgOperand(0)->getType() : call.getType();
  if (const auto *made = llvm::dyn_cast<llvm::StructType>(data))
    data = made->getElementType(0);
  llvm::Value *mask = call.getArgOperand(call.arg_size() - 2);
  llvm::Value *pointer = call.getArgOperand(call.arg_size() - 1);
  if (pointer->getType()->isPointerTy() && mask->getType()->isVectorTy() &&
      mask->getType()->getScalarType()->isIntegerTy(1))
    scalableAccess(call, pointer, mask, data, write, layout, out, each);
}

void vectorAccesses(llvm::IntrinsicInst &call, const llvm::DataLayout &layout,
                    std::vector<VectorAccess> &out) {
  switch (call.getIntrinsicID()) {
  case llvm::Intrinsic::masked_load:
    scalableAccess(call, call.getArgOperand(0), call.getArgOperand(1),
                   call.getType(), false, layout, out);
    return;
  case llvm::Intrinsic::masked_store:
    scalableAccess(call, call.getArgOperand(1), call.getArgOperand(2),
                   call.getArgOperand(0)->getType(), true, layout, out);
    return;
  default:
    break;
  }
  const llvm::Function *callee = call.getCalledFunction();
  if (callee == nullptr || !callee->isTargetIntrinsic())
    return;
  llvm::StringRef name = callee->getName();
  if (name.consume_front("llvm.aarch64.neon."))
    structureAccess(call, name, layout, out);
  else if (name.consume_front("llvm.aarch64.sve."))
    scalableStructure(call, name, layout, out);
  else if (name.consume_front("llvm.x86."))
    x86Access(call, name, layout, out);
}

void inlineVectorWrappers(const ModuleContext &module,
                          llvm::Function &function) {
  // (Each may be made of others.)
  constexpr unsigned Most = 8;
  for (unsigned round = 0; round < Most; ++round) {
    std::vector<llvm::CallBase *> calls;
    for (llvm::Instruction &instruction : llvm::instructions(function))
      if (auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction)) {
        // The compiler's own headers declare them so: always inlined, and no
        // function to a debugger. Any other function has its name there.
        llvm::Function *callee = call->getCalledFunction();
        if (callee != nullptr && !callee->isDeclaration() &&
            callee->getSubprogram() == nullptr && callee != &function &&
            callee->hasFnAttribute(llvm::Attribute::AlwaysInline) &&
            !definesSafe(module, *callee) &&
            llvm::any_of(call->args(),
                         [](const llvm::Use &argument) {
                           return argument->getType()->isPointerTy();
                         }) &&
            llvm::isInlineViable(*callee).isSuccess())
          calls.push_back(call);
      }
    if (calls.empty())
      return;
    for (llvm::CallBase *call : calls) {
      llvm::InlineFunctionInfo info;
      (void)llvm::InlineFunction(*call, info);
    }
  }
}

} // namespace weavec::frontend::guard

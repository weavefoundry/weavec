//===- GuardGlobals.cpp - Global redzones ---------------------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0035 §4. Each global the unit defines exactly gets a redzone after it:
// it is replaced by a global of the same name, linkage and visibility that
// holds the original and the redzone, aligned to 32 bytes. A constructor
// registers the unit's globals with the runtime, which poisons each
// redzone; a destructor unregisters them, so `dlclose` leaves nothing in the
// shadow. RFC 0040 §5.3, §5.4: each record names its global and where it is
// defined, and the unit's frame descriptors are registered with them.
//
//===----------------------------------------------------------------------===//

#include "GuardPassImpl.h"

#include "llvm/IR/DebugInfoMetadata.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/Transforms/Utils/ModuleUtils.h"

#include <algorithm>

namespace weavec::frontend::guard {

/// Whether `global` gets a redzone.
static bool isTracked(const llvm::GlobalVariable &global,
                      const llvm::DataLayout &layout) {
  if (global.isDeclaration() || !global.hasInitializer() ||
      !global.hasExactDefinition() || global.isInterposable() ||
      global.hasCommonLinkage() || global.hasAppendingLinkage() ||
      global.isThreadLocal() || global.hasSection() || global.hasComdat() ||
      global.getAddressSpace() != 0 || global.isExternallyInitialized())
    return false;
  const llvm::StringRef name = global.getName();
  if (name.starts_with("llvm.") || name.starts_with("__weavec") ||
      name.starts_with("__llvm"))
    return false;
  // String literals and the compiler's own tables: mergeable constants.
  if (global.isConstant() && global.hasGlobalUnnamedAddr() &&
      global.hasLocalLinkage())
    return false;
  if (global.getAlign() && global.getAlign()->value() > 4096)
    return false;
  const llvm::TypeSize size = layout.getTypeAllocSize(global.getValueType());
  return !size.isScalable() && size.getFixedValue() != 0;
}

/// RFC 0040 §5.4: where `global` is defined, for reports: its debug
/// information's line, or the unit's file.
static std::string definitionOf(const llvm::GlobalVariable &global) {
  llvm::SmallVector<llvm::DIGlobalVariableExpression *, 1> expressions;
  global.getDebugInfo(expressions);
  for (const llvm::DIGlobalVariableExpression *expression : expressions)
    if (const llvm::DIGlobalVariable *variable = expression->getVariable();
        variable != nullptr && variable->getLine() != 0) {
      const llvm::Module &module = *global.getParent();
      const llvm::DICompileUnit *unit =
          module.debug_compile_units().empty()
              ? nullptr
              : *module.debug_compile_units_begin();
      return fileName(variable->getFile(), unit) + ":" +
             std::to_string(variable->getLine());
    }
  return global.getParent()->getSourceFileName();
}

/// RFC 0056 §3.1: whether the unit records the extent of `global`, which
/// gets no redzone: a mergeable constant (every string literal), a common
/// symbol, or a global with a section or in a group, of a size every
/// definition of it has. (A `thread_local`'s address is each thread's.)
static bool hasExtent(const llvm::GlobalVariable &global,
                      const llvm::DataLayout &layout) {
  if (global.isDeclaration() || !global.hasInitializer() ||
      global.hasAppendingLinkage() || global.isThreadLocal() ||
      global.getAddressSpace() != 0 || isTracked(global, layout))
    return false;
  if (!global.hasExactDefinition() && !global.hasCommonLinkage() &&
      !global.hasLinkOnceODRLinkage() && !global.hasWeakODRLinkage())
    return false;
  const llvm::StringRef name = global.getName();
  if (name.starts_with("llvm.") || name.starts_with("__weavec") ||
      name.starts_with("__llvm"))
    return false;
  // (No program has a pointer into a class's tables that it asks about.)
  if (name.starts_with("_ZTV") || name.starts_with("_ZTI") ||
      name.starts_with("_ZTT") || name.starts_with("_ZTC"))
    return false;
  // (The compiler's own metadata is not emitted, and a section the loader
  // reads, as Darwin's `__DATA,__objc_*`, is not the program's memory.)
  if (global.hasSection() && (global.getSection().contains("__objc") ||
                              global.getSection().starts_with("llvm.")))
    return false;
  const llvm::TypeSize size = layout.getTypeAllocSize(global.getValueType());
  return !size.isScalable() && size.getFixedValue() != 0;
}

/// RFC 0056 amendment 52: a byte after a constant that the linker lays out
/// next to others, or merges with them (`"abc"`), so that a pointer one past
/// it is in no other object.
static llvm::GlobalVariable *keepApart(ModuleContext &module,
                                       llvm::GlobalVariable &global) {
  if (!global.isConstant() || !global.hasGlobalUnnamedAddr() ||
      !global.hasLocalLinkage() || global.hasSection() || global.hasComdat())
    return &global;
  auto *initializer = llvm::ConstantStruct::getAnon(
      {global.getInitializer(), llvm::ConstantInt::get(module.i8, 0)});
  auto *apart = new llvm::GlobalVariable(
      module.module, initializer->getType(), /*isConstant=*/true,
      global.getLinkage(), initializer, "", &global,
      global.getThreadLocalMode(), global.getAddressSpace());
  apart->copyAttributesFrom(&global);
  // (What the optimizer took it to have where it says none.)
  apart->setAlignment(module.layout.getPreferredAlign(&global));
  apart->copyMetadata(&global, 0);
  apart->takeName(&global);
  global.replaceAllUsesWith(apart);
  global.eraseFromParent();
  return apart;
}

/// RFC 0056 amendment 71: whether another image's definition may be the one
/// that the process uses, so that the linker leaves the address of `global` to
/// the loader, which has none that is relative to a place.
static bool isPreemptible(const llvm::GlobalVariable &global,
                          const llvm::Module &module) {
  return !global.isDSOLocal() && !global.hasLocalLinkage() &&
         module.getTargetTriple().isOSBinFormatELF();
}

/// §3.1: the unit's list of `{address, size}`, the address as an offset
/// from its field, registered when the image is loaded. That of a global which
/// another image may define is the offset of a pointer to it, and its size has
/// the top bit.
static void recordExtents(ModuleContext &module) {
  std::vector<llvm::GlobalVariable *> globals;
  for (llvm::GlobalVariable &global : module.module.globals())
    if (hasExtent(global, module.layout))
      globals.push_back(&global);
  if (globals.empty())
    return;
  llvm::LLVMContext &context = module.context;
  auto *recordType = llvm::StructType::get(context, {module.i64, module.i64});
  auto *arrayType = llvm::ArrayType::get(recordType, globals.size());
  auto *array = new llvm::GlobalVariable(
      module.module, arrayType, /*isConstant=*/true,
      llvm::GlobalValue::PrivateLinkage, nullptr, "__weavec.extents");
  std::vector<llvm::Constant *> records;
  for (llvm::GlobalVariable *global : globals) {
    const auto index = static_cast<unsigned>(records.size());
    const std::uint64_t size =
        module.layout.getTypeAllocSize(global->getValueType()).getFixedValue();
    const bool far = isPreemptible(*global, module.module);
    if (far) {
      auto *pointer = new llvm::GlobalVariable(
          module.module, module.ptr, /*isConstant=*/true,
          llvm::GlobalValue::PrivateLinkage, global, "__weavec.extent");
      global = pointer;
    } else {
      global = keepApart(module, *global);
    }
    records.push_back(llvm::ConstantStruct::get(
        recordType, {module.relative(global, array, {0, index, 0}),
                     llvm::ConstantInt::get(
                         module.i64, size | (std::uint64_t{far} << 63U))}));
  }
  array->setInitializer(llvm::ConstantArray::get(arrayType, records));
  llvm::Type *voidType = llvm::Type::getVoidTy(context);
  auto *entryType =
      llvm::FunctionType::get(voidType, {module.ptr, module.i64}, false);
  const auto makeHook = [&](llvm::StringRef name, llvm::StringRef entry) {
    auto *hook = llvm::Function::Create(
        llvm::FunctionType::get(voidType, false),
        llvm::GlobalValue::InternalLinkage, name, module.module);
    hook->setDoesNotThrow();
    llvm::IRBuilder<> builder(llvm::BasicBlock::Create(context, "", hook));
    builder.CreateCall(
        module.runtime(entry, entryType),
        {array, llvm::ConstantInt::get(module.i64, records.size())});
    builder.CreateRetVoid();
    return hook;
  };
  llvm::appendToGlobalCtors(
      module.module, makeHook("__weavec.extents.register", "extents_register"),
      1);
  llvm::appendToGlobalDtors(
      module.module,
      makeHook("__weavec.extents.unregister", "extents_unregister"), 1);
}

void instrumentGlobals(ModuleContext &module) {
  const llvm::DataLayout &layout = module.layout;
  recordExtents(module);
  std::vector<llvm::GlobalVariable *> globals;
  for (llvm::GlobalVariable &global : module.module.globals())
    if (isTracked(global, layout))
      globals.push_back(&global);
  if (globals.empty() && module.frames.empty())
    return;
  llvm::LLVMContext &context = module.context;
  auto *recordType =
      llvm::StructType::get(context, {module.ptr, module.i64, module.i64,
                                      module.i64, module.i64, module.i64});
  auto *arrayType = llvm::ArrayType::get(recordType, globals.size());
  auto *array = new llvm::GlobalVariable(
      module.module, arrayType, /*isConstant=*/true,
      llvm::GlobalValue::PrivateLinkage, nullptr, "__weavec.globals");
  std::vector<llvm::Constant *> records;
  for (llvm::GlobalVariable *global : globals) {
    llvm::Type *type = global->getValueType();
    const std::uint64_t size = layout.getTypeAllocSize(type).getFixedValue();
    const std::uint64_t padded = paddedSize(size);
    const std::string name = global->getName().str();
    const std::string location = definitionOf(*global);
    // RFC 0054 §1.2: the global's layout, which a checked conversion of a
    // pointer into it reads.
    llvm::Constant *typeLayout = nullptr;
    if (module.options.safe != nullptr)
      if (const auto found = module.options.safe->globalTypes.find(name);
          found != module.options.safe->globalTypes.end())
        typeLayout = layoutGlobal(module, found->second);
    auto *zone = llvm::ArrayType::get(module.i8, padded - size);
    auto *wrapped = llvm::StructType::get(context, {type, zone});
    auto *initializer = llvm::ConstantStruct::get(
        wrapped,
        {global->getInitializer(), llvm::ConstantAggregateZero::get(zone)});
    auto *replacement = new llvm::GlobalVariable(
        module.module, wrapped, global->isConstant(), global->getLinkage(),
        initializer, "", global, global->getThreadLocalMode(),
        global->getAddressSpace());
    replacement->copyAttributesFrom(global);
    replacement->setAlignment(llvm::Align(
        std::max<std::uint64_t>(32, global->getAlign().valueOrOne().value())));
    replacement->copyMetadata(global, 0);
    replacement->takeName(global);
    global->replaceAllUsesWith(replacement);
    global->eraseFromParent();
    const auto index = static_cast<unsigned>(records.size());
    records.push_back(llvm::ConstantStruct::get(
        recordType, {replacement, llvm::ConstantInt::get(module.i64, size),
                     llvm::ConstantInt::get(module.i64, padded),
                     module.relative(module.text(name), array, {0, index}),
                     location.empty() ? llvm::ConstantInt::get(module.i64, 0)
                                      : module.relative(module.text(location),
                                                        array, {0, index}),
                     typeLayout == nullptr
                         ? llvm::ConstantInt::get(module.i64, 0)
                         : module.relative(typeLayout, array, {0, index, 5})}));
  }
  array->setInitializer(llvm::ConstantArray::get(arrayType, records));
  auto *framesType = llvm::ArrayType::get(module.ptr, module.frames.size());
  auto *frames = new llvm::GlobalVariable(
      module.module, framesType, /*isConstant=*/true,
      llvm::GlobalValue::PrivateLinkage,
      llvm::ConstantArray::get(
          framesType, std::vector<llvm::Constant *>(module.frames.begin(),
                                                    module.frames.end())),
      "__weavec.frames");
  llvm::Type *voidType = llvm::Type::getVoidTy(context);
  auto *entryType = llvm::FunctionType::get(
      voidType, {module.ptr, module.i64, module.ptr, module.i64}, false);
  auto makeHook = [&](llvm::StringRef name, llvm::StringRef entry) {
    auto *hook = llvm::Function::Create(
        llvm::FunctionType::get(voidType, false),
        llvm::GlobalValue::InternalLinkage, name, module.module);
    hook->setDoesNotThrow();
    llvm::IRBuilder<> builder(llvm::BasicBlock::Create(context, "", hook));
    builder.CreateCall(
        module.runtime(entry, entryType),
        {array, llvm::ConstantInt::get(module.i64, records.size()), frames,
         llvm::ConstantInt::get(module.i64, module.frames.size())});
    builder.CreateRetVoid();
    return hook;
  };
  // Priority 1: before the program's own constructors read the globals.
  llvm::appendToGlobalCtors(
      module.module, makeHook("__weavec.globals.register", "globals_register"),
      1);
  llvm::appendToGlobalDtors(
      module.module,
      makeHook("__weavec.globals.unregister", "globals_unregister"), 1);
}

} // namespace weavec::frontend::guard

//===- GuardFast.cpp - Type-stable memory in fast safe units --------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0045. A unit compiled as safe in the fast mode (`-fweavec-safe`
// without `-fweavec-safe-checks=full`):
//
//   - types its allocations: each call Clang gave the type it allocates
//     (`!alloc_token`) becomes, in GuardExpand, a call of the runtime's typed
//     entry point with a record of the type, whose pool the runtime finds
//     once per site (§2);
//   - marks the releases of its safe code, and of the standard library's
//     code it compiles, with the site flag that returns a typed block to its
//     pool (§3);
//   - in C++, places no guard on an access at a constant offset inside the
//     bytes a believed pointer covers (§4), clones the standard library's
//     trusted functions its safe functions call without guards (§5), lays
//     out frames whose locals never share bytes, and checks that a safe
//     function's pointer result is not into its own frame (Y4).
//
//===----------------------------------------------------------------------===//

#include "GuardPassImpl.h"
#include "weavec/Core/LibrarySpec.h"

#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Analysis/AliasAnalysis.h"
#include "llvm/Analysis/ValueTracking.h"
#include "llvm/Demangle/Demangle.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Intrinsics.h"
#include "llvm/IR/MDBuilder.h"
#include "llvm/IR/Operator.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/xxhash.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/ModuleUtils.h"

#include <bit>
#include <functional>
#include <tuple>

namespace weavec::frontend::guard {

// RFC 0045 §12: measure what each half of the fast mode buys (`-mllvm
// -weavec-pools=0`: no typed allocation or release; `-weavec-believe=0`:
// no believed access, trusted clone, unshared frame or result check); not
// a user's switch.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static llvm::cl::opt<bool> pools("weavec-pools", llvm::cl::init(true),
                                 llvm::cl::Hidden);
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static llvm::cl::opt<bool> believe("weavec-believe", llvm::cl::init(true),
                                   llvm::cl::Hidden);
// RFC 0048: what checking a fast unit's safe code against what it holds
// buys (`-mllvm -weavec-shadowless=0`: RFC 0045's fast mode); not a user's
// switch.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static llvm::cl::opt<bool> shadowlessOption("weavec-shadowless",
                                            llvm::cl::init(true),
                                            llvm::cl::Hidden);

bool shadowless(const ModuleContext &module) {
  return fastUnit(module) && shadowlessOption &&
         (!module.options.safe->cxx || believe);
}

bool fastUnit(const ModuleContext &module) {
  return module.options.safe != nullptr && module.options.safe->fast;
}

bool typedRelease(const ModuleContext &module, const llvm::Function &function) {
  return pools && fastCodeOf(module, function) != FastCode::None;
}

bool fastCxxUnit(const ModuleContext &module) {
  return fastUnit(module) && module.options.safe->cxx && believe;
}

FastCode fastCodeOf(const ModuleContext &module,
                    const llvm::Function &function) {
  if (!fastUnit(module))
    return FastCode::None;
  const SafeUnit &safe = *module.options.safe;
  // A safe C function's public entry (RFC 0041 amendment 18) is its code,
  // after its parameters' checks.
  if (!safe.cxx)
    return isSafe(module, function) ||
                   function.hasFnAttribute("weavec-safe-entry")
               ? FastCode::Safe
               : FastCode::None;
  llvm::StringRef name = function.getName();
  if (name.ends_with(TrustedSuffix))
    return FastCode::Trusted;
  // RFC 0047 §1.4: the body of a safe function split from its entry.
  name.consume_back(".weavec.safe");
  if (safe.cxxSafe.contains(name))
    return FastCode::Safe;
  // The unit's other functions, and those the compiler makes of its code
  // (its globals' initializers and destructors, a static local's
  // destructor, a coroutine's parts), which no other unit names.
  if (safe.cxxOther.contains(name) ||
      (function.hasLocalLinkage() && !safe.cxxInternal.contains(name)))
    return FastCode::None;
  return FastCode::Library;
}

/// Whether the printed type `name` mentions one of `names` (an identifier
/// of it, as a whole word).
static bool mentions(llvm::StringRef name, const llvm::StringSet<> &names) {
  if (names.empty())
    return false;
  const auto identifier = [](char each) {
    return llvm::isAlnum(each) || each == '_' || each == '$';
  };
  while (!name.empty()) {
    name = name.drop_until(identifier);
    const llvm::StringRef word = name.take_while(identifier);
    if (names.contains(word))
      return true;
    name = name.drop_front(word.size());
  }
  return false;
}

bool typeIdentified(const ModuleContext &module, llvm::StringRef name) {
  // (`(void *)malloc(n)`: the cast names no type, `const void *` neither.)
  constexpr llvm::StringLiteral NoType = "void";
  return !name.empty() && name.rsplit(' ').first != NoType &&
         name.rsplit(' ').second != NoType &&
         !mentions(name, module.options.safe->ambiguousTypeNames);
}

/// §2: the key of the type a `!alloc_token` names: a hash of its name, and
/// of the unit for a type the name does not identify across units (every
/// C type, a C++ type in an unnamed namespace or a function, or one whose
/// name mentions a type declared in a function: Clang prints such a type
/// without its function); an array `new`, which may put a cookie before
/// its elements, apart. A name that more than one of the unit's types
/// prints as (`typeIdentified`) is not keyed at all.
std::uint64_t typeKey(const ModuleContext &module, llvm::StringRef name,
                      bool array) {
  std::uint64_t key = llvm::xxh3_64bits(name);
  if (!module.options.safe->cxx || name.contains('(') ||
      name.contains("anonymous") ||
      mentions(name, module.options.safe->localTypeNames)) {
    llvm::SmallString<256> path(module.module.getSourceFileName());
    std::ignore = llvm::sys::fs::make_absolute(path);
    key ^= llvm::xxh3_64bits(path.str()) * 0x9E3779B97F4A7C15ULL;
  }
  // RFC 0055 G10: and of the type's layout (RFC 0054 §1.1: its size and
  // where it keeps pointers), so that two definitions of one name that a
  // link does not compare (one in a library) never share a pool.
  if (const auto found = module.options.safe->layouts.find(name);
      found != module.options.safe->layouts.end())
    key ^= std::rotl(found->second.identity, 17) * 0xC2B2AE3D27D4EB4FULL;
  if (array)
    key = std::rotl(key, 1) ^ 0x5BD1E9955BD1E995ULL;
  return key != 0 ? key : 1;
}

/// §2: the row of an allocation function whose calls a fast unit types:
/// one with a `typed` clause, called with its row's arguments.
static const core::LibraryEntry *typedRow(const llvm::CallBase &call) {
  const llvm::Function *callee = call.getCalledFunction();
  if (callee == nullptr || !callee->isDeclarationForLinker())
    return nullptr;
  const std::optional<core::LibraryMatch> match =
      core::LibrarySpec::shipped().lookup(libraryName(callee->getName()),
                                          call.arg_size());
  // (A typed release is the redirection's, GuardLibrary.cpp.)
  if (!match || match->entry == nullptr || match->alias != nullptr ||
      !match->entry->typed || match->entry->typed->name == "give" ||
      match->entry->params.size() != call.arg_size())
    return nullptr;
  return match->entry;
}

bool arrayNew(const llvm::CallBase &call) {
  const core::LibraryEntry *row = typedRow(call);
  return row != nullptr && row->typed->name == "take" &&
         (row->typedFlags & 3U) == 2;
}

/// Whether `call`'s row says that it gives blocks of `char` (`strdup`).
static bool charBlocks(const llvm::CallBase &call) {
  const core::LibraryEntry *row = typedRow(call);
  return row != nullptr &&
         (row->typedFlags & core::LibraryEntry::CharBlocks) != 0;
}

/// Why an allocation a fast unit's code makes is not typed: a row that
/// gives an owner without a typed form.
static llvm::StringRef untypedReason(const llvm::CallBase &call) {
  const llvm::Function *callee = call.getCalledFunction();
  if (callee == nullptr || !callee->isDeclarationForLinker())
    return {};
  const std::optional<core::LibraryMatch> match =
      core::LibrarySpec::shipped().lookup(libraryName(callee->getName()),
                                          call.arg_size());
  if (!match || match->entry == nullptr)
    return {};
  const core::LibraryEntry &entry = *match->entry;
  // (RFC 0055 §3: a `realloc` is typed; `reallocf` and `reallocarray` have
  // no typed form.)
  // A release's typed form is the redirection's (GuardLibrary.cpp), and it
  // allocates nothing.
  if (entry.typed)
    return entry.typed->name == "give" ? "" : "no type";
  return entry.owned && entry.releasedBy.empty() ? "no typed form"
                                                 : llvm::StringRef();
}

/// RFC 0045 §10: what the ledger says of a fast unit beyond its accesses.
static void noteLibrary(const ModuleContext &module, llvm::StringRef kind,
                        const llvm::Function &function,
                        const llvm::DebugLoc &location, llvm::StringRef name,
                        llvm::StringRef reason) {
  if (!module.options.ledger)
    return;
  // (A safe function's body, under the name the program gives it.)
  name.consume_back(".weavec.safe");
  LedgerLibrary entry{.kind = kind.str(),
                      .function = llvm::demangle(name),
                      .file = {},
                      .line = 0,
                      .reason = reason.str()};
  if (location) {
    const ModuleContext::Position at = module.namedPosition(location);
    entry.file = at.file;
    entry.line = at.line;
  } else if (const llvm::DISubprogram *program = function.getSubprogram()) {
    entry.file = fileName(program->getFile(), program->getUnit());
    entry.line = program->getLine();
  }
  // (An entry its body was inlined into makes the body's calls again.)
  if (llvm::any_of(
          module.options.ledger->library, [&](const LedgerLibrary &each) {
            return each.kind == entry.kind && each.function == entry.function &&
                   each.file == entry.file && each.line == entry.line &&
                   each.reason == entry.reason;
          }))
    return;
  module.options.ledger->library.push_back(std::move(entry));
}

/// The operand bundle that carries a typed site's record from GuardInsert
/// to GuardExpand: the inliner keeps a call's bundles where it drops its
/// `!alloc_token` (a call it turns into an `invoke`).
static constexpr llvm::StringLiteral TypeBundle = "weavec.type";

llvm::Value *allocationRecord(const llvm::CallBase &call) {
  const std::optional<llvm::OperandBundleUse> bundle =
      call.getOperandBundle(TypeBundle);
  return bundle && !bundle->Inputs.empty() ? bundle->Inputs[0].get() : nullptr;
}

/// Whether the checker marked the block that `call` allocates as one of
/// `kinds`.
static bool saidOf(const ModuleContext &module, const llvm::CallBase &call,
                   llvm::ArrayRef<SafeUnit::Memory::Kind> kinds) {
  const std::vector<SafeUnit::Memory> &memory = module.options.safe->memory;
  return llvm::any_of(call.users(), [&](const llvm::User *user) {
    const auto *mark = llvm::dyn_cast<llvm::CallInst>(user);
    if (mark == nullptr || mark->getCalledFunction() == nullptr ||
        mark->getCalledFunction()->getName() != MemoryMarker)
      return false;
    const auto *index =
        llvm::dyn_cast<llvm::ConstantInt>(mark->getArgOperand(1));
    return index != nullptr && index->getZExtValue() < memory.size() &&
           llvm::is_contained(kinds, memory[index->getZExtValue()].kind);
  });
}

bool saidUntyped(const ModuleContext &module, const llvm::CallBase &call) {
  using Kind = SafeUnit::Memory::Kind;
  return saidOf(module, call, {Kind::Untyped, Kind::Begins});
}

/// Whether `function` returns what `call` gives it, as Clang writes it: through
/// its locals.
static bool returnsResult(const llvm::CallBase &call) {
  llvm::SmallVector<const llvm::Value *, 8> left = {&call};
  llvm::SmallPtrSet<const llvm::Value *, 8> seen;
  while (!left.empty()) {
    const llvm::Value *value = left.pop_back_val();
    if (!seen.insert(value).second)
      continue;
    for (const llvm::User *user : value->users()) {
      if (llvm::isa<llvm::ReturnInst>(user))
        return true;
      if (const auto *store = llvm::dyn_cast<llvm::StoreInst>(user)) {
        if (store->getValueOperand() != value)
          continue;
        if (const auto *local =
                llvm::dyn_cast<llvm::AllocaInst>(store->getPointerOperand()))
          for (const llvm::User *read : local->users())
            if (llvm::isa<llvm::LoadInst>(read))
              left.push_back(read);
      } else if (const auto *mark = llvm::dyn_cast<llvm::CallInst>(user)) {
        // (The checker's marks.)
        if (mark->getCalledFunction() != nullptr &&
            mark->getCalledFunction()->getName().starts_with("__weavec.") &&
            mark->arg_size() != 0 && mark->getArgOperand(0) == value)
          left.push_back(user);
      } else if (llvm::isa<llvm::PHINode, llvm::SelectInst, llvm::CastInst>(
                     user)) {
        left.push_back(user);
      }
    }
  }
  return false;
}

/// RFC 0055 amendment 17: `node = xmalloc(sizeof *node)` allocates for the type
/// that Clang infers, which only the caller knows: it leaves the type's record
/// in the thread's words, with a number of the function that it calls. A
/// function that returns what it allocates takes the record when it starts, and
/// allocates for that type, or hands it on to the function that it calls.
static void handTypes(ModuleContext &module, llvm::Module &ir) {
  const llvm::StringSet<> &allocators = module.options.safe->allocators;
  if (allocators.empty())
    return;
  const auto numberOf = [&](const llvm::Function &function) {
    return llvm::ConstantInt::get(module.i64,
                                  llvm::xxh3_64bits(function.getName()) | 1U);
  };
  const auto leave = [&](llvm::CallBase &call, llvm::Value *record) {
    llvm::IRBuilder<> builder(&call);
    builder.CreateStore(record, heldWord(module, builder, AllocatesField));
    builder.CreateStore(numberOf(*call.getCalledFunction()),
                        heldWord(module, builder, AllocatorField));
  };
  std::vector<llvm::CallBase *> calls;
  for (llvm::Function &function : ir)
    for (llvm::Instruction &instruction : llvm::instructions(function))
      if (auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction))
        calls.push_back(call);
  // What the function that runs was given, by function.
  llvm::DenseMap<llvm::Function *, llvm::Value *> given;
  const auto givenTo = [&](llvm::Function &function) {
    llvm::Value *&record = given[&function];
    if (record != nullptr)
      return record;
    llvm::IRBuilder<> builder(
        &*function.getEntryBlock().getFirstNonPHIOrDbgOrAlloca());
    llvm::Value *word = heldWord(module, builder, AllocatorField);
    llvm::Value *mine = builder.CreateICmpEQ(
        builder.CreateLoad(module.i64, word, "allocator"), numberOf(function));
    record = builder.CreateSelect(
        mine,
        builder.CreateLoad(
            module.ptr, heldWord(module, builder, AllocatesField), "allocates"),
        llvm::ConstantPointerNull::get(module.ptr));
    builder.CreateStore(llvm::ConstantInt::get(module.i64, 0), word);
    return record;
  };
  for (llvm::CallBase *call : calls) {
    const llvm::Function *callee = call->getCalledFunction();
    if (callee == nullptr)
      continue;
    const bool known = allocators.contains(callee->getName());
    llvm::StringRef type;
    if (const llvm::MDNode *token =
            known ? call->getMetadata(AllocatesMetadata)
                  : call->getMetadata(llvm::LLVMContext::MD_alloc_token);
        token != nullptr && token->getNumOperands() != 0)
      if (const auto *name =
              llvm::dyn_cast<llvm::MDString>(token->getOperand(0)))
        type = name->getString();
    // (`char *p = malloc(n); … return p;` says nothing of the type.)
    const bool identified =
        typeIdentified(module, type) &&
        (known || !saidOf(module, *call, {SafeUnit::Memory::Kind::Untyped}));
    if (known)
      call->setMetadata(AllocatesMetadata, nullptr);
    if (known && identified) {
      leave(*call, typeRecord(module, typeKey(module, type, false), type));
      continue;
    }
    llvm::Function &within = *call->getFunction();
    if (identified || !allocators.contains(within.getName()) || skips(within) ||
        (!known && (typedRow(*call) == nullptr || charBlocks(*call))) ||
        saidOf(module, *call, {SafeUnit::Memory::Kind::Begins}) ||
        !returnsResult(*call))
      continue;
    llvm::Value *record = givenTo(within);
    if (known) {
      leave(*call, record);
      continue;
    }
    llvm::CallBase *marked = llvm::CallBase::addOperandBundle(
        call, module.context.getOrInsertBundleTag(TypeBundle)->getValue(),
        llvm::OperandBundleDef(TypeBundle.str(),
                               llvm::ArrayRef<llvm::Value *>{record}),
        call->getIterator());
    marked->setMetadata(llvm::LLVMContext::MD_alloc_token, nullptr);
    call->replaceAllUsesWith(marked);
    call->eraseFromParent();
  }
}

/// Before the optimizer: each allocation call whose type Clang inferred gets
/// a record of its type (the key, and the pool the runtime resolves), named
/// by a bundle; the metadata goes.
static void markAllocations(ModuleContext &module, llvm::Module &ir) {
  std::vector<llvm::CallBase *> calls;
  for (llvm::Function &function : ir)
    for (llvm::BasicBlock &block : function)
      for (llvm::Instruction &instruction : block)
        if (auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction);
            call != nullptr &&
            (call->hasMetadata(llvm::LLVMContext::MD_alloc_token) ||
             charBlocks(*call)))
          calls.push_back(call);
  for (llvm::CallBase *call : calls) {
    const llvm::MDNode *token =
        call->getMetadata(llvm::LLVMContext::MD_alloc_token);
    call->setMetadata(llvm::LLVMContext::MD_alloc_token, nullptr);
    const core::LibraryEntry *row = typedRow(*call);
    llvm::StringRef type;
    if (charBlocks(*call))
      type = "char";
    else if (token->getNumOperands() != 0)
      if (const auto *name =
              llvm::dyn_cast<llvm::MDString>(token->getOperand(0)))
        type = name->getString();
    // A type the name does not tell from another of the unit's stays
    // untyped: its block never goes back to a pool.
    if (row == nullptr || !typeIdentified(module, type) ||
        saidUntyped(module, *call))
      continue;
    // An array `new`, which may put a cookie before its elements, apart.
    const bool array = arrayNew(*call);
    // RFC 0054 §1.2: with the type's layout, which the block records,
    // unless a cookie comes before its elements.
    llvm::GlobalVariable *record =
        typeRecord(module, typeKey(module, type, array),
                   array && module.options.safe->cookieTypes.contains(type)
                       ? llvm::StringRef()
                       : type);
    llvm::CallBase *marked = llvm::CallBase::addOperandBundle(
        call, module.context.getOrInsertBundleTag(TypeBundle)->getValue(),
        llvm::OperandBundleDef(TypeBundle.str(),
                               llvm::ArrayRef<llvm::Value *>{record}),
        call->getIterator());
    call->replaceAllUsesWith(marked);
    call->eraseFromParent();
  }
}

void typeAllocations(ModuleContext &module, llvm::Function &function) {
  if (!fastUnit(module))
    return;
  std::vector<llvm::CallBase *> calls;
  for (llvm::BasicBlock &block : function)
    for (llvm::Instruction &instruction : block)
      if (auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction)) {
        if (call->getOperandBundle(TypeBundle)) {
          calls.push_back(call);
        } else if (fastCodeOf(module, function) != FastCode::None) {
          const llvm::StringRef reason = untypedReason(*call);
          if (!reason.empty())
            noteLibrary(module, "untyped", function, call->getDebugLoc(),
                        function.getName(), reason);
        }
      }
  for (llvm::CallBase *call : calls) {
    llvm::Value *record = call->getOperandBundle(TypeBundle)->Inputs[0];
    const core::LibraryEntry *row = typedRow(*call);
    const auto plain = [&](llvm::Instruction *at) {
      return llvm::CallBase::removeOperandBundle(
          call, module.context.getOrInsertBundleTag(TypeBundle)->getValue(),
          at->getIterator());
    };
    // Amendment 17: a record that the caller leaves, if it left one.
    const bool left = !llvm::isa<llvm::GlobalVariable>(record);
    if (row == nullptr || llvm::isa<llvm::ConstantPointerNull>(record) ||
        (left && llvm::isa<llvm::InvokeInst>(call))) {
      // (No longer an allocation the table types: the bundle goes.)
      llvm::CallBase *untyped = plain(call);
      call->replaceAllUsesWith(untyped);
      call->eraseFromParent();
      continue;
    }
    if (left && row->typed->name != "realloc_typed") {
      llvm::IRBuilder<> test(call);
      test.SetCurrentDebugLocation(call->getDebugLoc());
      llvm::Instruction *typed = nullptr;
      llvm::Instruction *without = nullptr;
      llvm::SplitBlockAndInsertIfThenElse(
          test.CreateICmpNE(record, llvm::ConstantPointerNull::get(module.ptr)),
          call, &typed, &without);

      llvm::CallBase *untyped = plain(without);
      call->moveBefore(typed->getIterator());
      llvm::BasicBlock *join = typed->getSuccessor(0);
      llvm::IRBuilder<> builder(join, join->getFirstNonPHIIt());
      llvm::PHINode *either = builder.CreatePHI(module.ptr, 2);
      call->replaceAllUsesWith(either);
      either->addIncoming(call, typed->getParent());
      either->addIncoming(untyped, without->getParent());
    }
    const llvm::StringRef name = row->typed->name;
    llvm::Value *flags = llvm::ConstantInt::get(module.i32, row->typedFlags);
    llvm::SmallVector<llvm::Value *, 3> arguments;
    if (name == "calloc_typed" ||
        (row->typedFlags & core::LibraryEntry::CharBlocks) != 0) {
      arguments.append(call->arg_begin(), call->arg_end());
      arguments.push_back(record);
    } else if (name == "realloc_typed") {
      // RFC 0055 §3: a `realloc` its row's wrapper did not take (one in an
      // unsafe region), with its site.
      arguments = {call->getArgOperand(0), call->getArgOperand(1), record,
                   module.site(call->getDebugLoc(),
                               typedRelease(module, function) ? SiteTyped : 0)};
    } else {
      arguments = {call->getArgOperand(0), record, flags};
    }
    llvm::SmallVector<llvm::Type *, 3> types;
    for (const llvm::Value *argument : arguments)
      types.push_back(argument->getType());
    const llvm::FunctionCallee entry =
        module.runtime(name, llvm::FunctionType::get(module.ptr, types, false));
    llvm::IRBuilder<> builder(call);
    llvm::CallBase *replacement = nullptr;
    if (const auto *invoke = llvm::dyn_cast<llvm::InvokeInst>(call))
      replacement = builder.CreateInvoke(entry, invoke->getNormalDest(),
                                         invoke->getUnwindDest(), arguments);
    else
      replacement = builder.CreateCall(entry, arguments);
    replacement->setDebugLoc(call->getDebugLoc());
    replacement->addRetAttr(llvm::Attribute::NoAlias);
    call->replaceAllUsesWith(replacement);
    call->eraseFromParent();
    if (module.options.ledger)
      ++module.options.ledger->typedSites;
  }
}

/// A constructor of the unit, `weavec.<name>` at priority 101, that calls
/// the runtime's `entry` (once per unit).
static void announce(ModuleContext &module, llvm::Module &ir,
                     llvm::StringRef name, llvm::StringRef entry) {
  const std::string symbol = ("weavec." + name).str();
  if (ir.getFunction(symbol) != nullptr)
    return;
  auto *type =
      llvm::FunctionType::get(llvm::Type::getVoidTy(module.context), false);
  auto *constructor = llvm::Function::Create(
      type, llvm::GlobalValue::InternalLinkage, symbol, ir);
  llvm::IRBuilder<> builder(
      llvm::BasicBlock::Create(module.context, "entry", constructor));
  builder.CreateCall(module.runtime(entry, type));
  builder.CreateRetVoid();
  llvm::appendToGlobalCtors(ir, constructor, 101);
}

/// RFC 0047, amendment 24: an object of an aliased class that ends in place, in
/// a container's storage or an optional, is cleared, as a block is when it is
/// released: what a pointer that is kept to it reads leads nowhere. (Clang says
/// that no one reads an object after its destructor, or those of what holds
/// it.)
static void clearEnded(const ModuleContext &module, llvm::Module &ir) {
  const llvm::StringMap<std::uint64_t> &ended =
      module.options.safe->clearedAtEnd;
  if (ended.empty())
    return;
  const auto told = [](auto &holder) {
    for (unsigned i = 0; i < holder.arg_size(); ++i)
      holder.removeParamAttr(i, llvm::Attribute::DeadOnReturn);
  };
  for (llvm::Function &function : ir) {
    told(function);
    for (llvm::Instruction &instruction : llvm::instructions(function))
      if (auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction))
        told(*call);
    const auto bytes = ended.find(function.getName());
    if (bytes == ended.end() || function.isDeclaration() ||
        function.arg_empty() || function.getName().ends_with("D0Ev"))
      continue;
    for (llvm::BasicBlock &block : function)
      if (auto *leaves =
              llvm::dyn_cast<llvm::ReturnInst>(block.getTerminator())) {
        llvm::IRBuilder<> builder(leaves);
        builder.CreateMemSet(function.getArg(0), builder.getInt8(0),
                             bytes->second, llvm::MaybeAlign());
      }
  }
}

void prepareFast(ModuleContext &module, llvm::Module &ir) {
  // RFC 0050 §3.1, RFC 0055 §2 (D2): a program with a unit in verify mode,
  // whose monitors read a released block's shadow, marks pooled slots
  // released and takes no short path, and its typed releases with no mark
  // wait for a sweep, watched (RFC 0058 §8); a program of fast and checked
  // units keeps its pooled slots' shadow whichever language released them
  // (RFC 0058 §9: the checked build's reference test is gone, and its
  // guards stop an access through a stale pointer at its own release).
  if (module.verify())
    announce(module, ir, "released", "tests_released");
  if (!fastUnit(module))
    return;
  // §2: the metadata is for GuardExpand; LLVM's own token pass, which
  // instruments the functions that carry this attribute, does nothing.
  for (llvm::Function &function : ir)
    function.removeFnAttr(llvm::Attribute::SanitizeAllocToken);
  // §9: a program with a fast unit records no heap stacks and makes no
  // container annotations, unless its environment asks.
  announce(module, ir, "fast", "fast_program");
  if (pools) {
    handTypes(module, ir);
    markAllocations(module, ir);
  }
  if (fastCxxUnit(module)) {
    clearEnded(module, ir);
    cloneTrusted(module, ir);
  }
}

/// Before the optimizer a parameter, or a reference a local holds, is read
/// back from the local Clang spilled it to: the value stored there, when
/// that local is stored once and only read.
static const llvm::Value *unspilled(const llvm::Value *value) {
  const auto *load = llvm::dyn_cast<llvm::LoadInst>(value);
  const auto *slot =
      load != nullptr
          ? llvm::dyn_cast<llvm::AllocaInst>(load->getPointerOperand())
          : nullptr;
  if (slot == nullptr)
    return value;
  const llvm::Value *stored = nullptr;
  for (const llvm::User *user : slot->users()) {
    if (llvm::isa<llvm::LoadInst>(user))
      continue;
    const auto *store = llvm::dyn_cast<llvm::StoreInst>(user);
    if (store == nullptr || store->getPointerOperand() != slot ||
        stored != nullptr)
      return value;
    stored = store->getValueOperand();
  }
  return stored != nullptr ? stored : value;
}

/// §4: the bytes from `base` a believed pointer covers, or 0.
static std::uint64_t believedBytes(const ModuleContext &module,
                                   const llvm::Value *base) {
  base = unspilled(base);
  if (const auto *argument = llvm::dyn_cast<llvm::Argument>(base))
    return argument->getDereferenceableBytes();
  // RFC 0054 §2.2: what a checked conversion gives is one object of its
  // type, as the runtime found it (or believed it, Y-A1).
  if (const auto size = checkedObject(*base))
    return *size;
  const auto *call = llvm::dyn_cast<llvm::CallBase>(base);
  if (call == nullptr)
    return 0;
  if (const llvm::MDNode *made = call->getMetadata(MadeMetadata))
    return llvm::mdconst::extract<llvm::ConstantInt>(made->getOperand(0))
        ->getZExtValue();
  const llvm::Function *callee = call->getCalledFunction();
  if (callee == nullptr || callee->isIntrinsic())
    return 0;
  const SafeUnit &safe = *module.options.safe;
  const llvm::StringRef name = callee->getName();
  // (RFC 0045 amendment 31: what safe code asks for is given to it only.)
  if (safe.elementAsks.contains(name.split(TrustedSuffix).first) &&
      fastCodeOf(module, *call->getFunction()) == FastCode::Library)
    return 0;
  // A safe or trusted function's reference result; a reference the unit's
  // other code returns is trusted to be one (Y-A1).
  if (!(fastCodeOf(module, *callee) == FastCode::Safe ||
        fastCodeOf(module, *callee) == FastCode::Trusted ||
        safe.cxxTrusted.contains(name) || safe.cxxOther.contains(name)))
    return 0;
  return call->getRetDereferenceableBytes();
}

/// Below the null page: an access through a null reference faults.
static constexpr std::uint64_t BelievedLimit = 4096;

bool believedAccess(const ModuleContext &module, const llvm::Function &function,
                    const llvm::Value *pointer, std::uint64_t width) {
  if (!fastCxxUnit(module) || width == 0 ||
      fastCodeOf(module, function) == FastCode::None)
    return false;
  const llvm::DataLayout &layout = module.layout;
  llvm::APInt offset(layout.getIndexTypeSizeInBits(pointer->getType()), 0);
  const llvm::Value *base = strippedBase(pointer, width, offset, layout);
  if (base == nullptr || offset.isNegative() || offset.getActiveBits() > 32)
    return false;
  const std::uint64_t end = offset.getZExtValue() + width;
  return end <= BelievedLimit && end <= believedBytes(module, base);
}

std::uint64_t believedObject(const ModuleContext &module,
                             const llvm::Function &function,
                             const llvm::Value *object) {
  if (!fastCxxUnit(module) || fastCodeOf(module, function) == FastCode::None)
    return 0;
  return std::min(believedBytes(module, object), BelievedLimit);
}

bool sharesFrames(const ModuleContext &module) {
  return !fastCxxUnit(module);
}

void dropUntrackedLifetimes(const ModuleContext &module,
                            llvm::Function &function,
                            llvm::ArrayRef<llvm::AllocaInst *> tracked) {
  if (!fastCxxUnit(module))
    return;
  // Locals no guard reaches are laid out by the code generator, which lets
  // two of them share bytes by their lifetime markers: without the markers
  // a local's bytes are its own for the whole call, so a believed pointer
  // to one whose scope ended reads that local's type.
  llvm::SmallPtrSet<const llvm::AllocaInst *, 16> kept(tracked.begin(),
                                                       tracked.end());
  std::vector<llvm::IntrinsicInst *> markers;
  for (llvm::BasicBlock &block : function)
    for (llvm::Instruction &instruction : block)
      if (auto *intrinsic = llvm::dyn_cast<llvm::IntrinsicInst>(&instruction);
          intrinsic != nullptr && intrinsic->isLifetimeStartOrEnd()) {
        const auto *alloca = llvm::dyn_cast<llvm::AllocaInst>(
            intrinsic->getArgOperand(intrinsic->arg_size() - 1)
                ->stripPointerCasts());
        if (alloca == nullptr || !kept.contains(alloca))
          markers.push_back(intrinsic);
      }
  for (llvm::IntrinsicInst *marker : markers)
    marker->eraseFromParent();
}

/// Safe C: whether `value`, a safe function's result, may point into its
/// frame: a local's own address, or what a call or a local gave it. (What
/// memory holds is no local's: one whose address is stored is on the heap,
/// RFC 0041 §6.)
static bool mayBeOwn(const llvm::Function &function, const llvm::Value *value) {
  llvm::SmallVector<const llvm::Value *, 4> objects;
  llvm::getUnderlyingObjects(value, objects);
  return llvm::any_of(objects, [&](const llvm::Value *object) {
    if (const auto *load = llvm::dyn_cast<llvm::LoadInst>(object))
      return llvm::isa<llvm::AllocaInst>(
          llvm::getUnderlyingObject(load->getPointerOperand()));
    const auto *call = llvm::dyn_cast<llvm::CallBase>(object);
    // (An entry's body has looked at its result.)
    if (const llvm::Function *callee =
            call != nullptr ? call->getCalledFunction() : nullptr;
        callee != nullptr &&
        callee->getName() == (function.getName() + ".weavec.safe").str())
      return false;
    return call != nullptr ? !llvm::isNoAliasCall(call)
                           : !llvm::isa<llvm::Argument, llvm::Constant>(object);
  });
}

void checkResults(ModuleContext &module, llvm::Function &function) {
  const SafeUnit *safe = module.options.safe.get();
  if (safe == nullptr || !function.getReturnType()->isPointerTy())
    return;
  // (A checked C++ unit is compiled as a guarded one.)
  if (safe->cxx ? !fastCxxUnit(module) ||
                      fastCodeOf(module, function) != FastCode::Safe
                : !isSafe(module, function) &&
                      !function.hasFnAttribute("weavec-safe-entry"))
    return;
  std::vector<llvm::ReturnInst *> returns;
  // (Nothing goes between a `musttail` call and its `ret`.)
  for (llvm::BasicBlock &block : function)
    if (auto *ret = llvm::dyn_cast<llvm::ReturnInst>(block.getTerminator());
        ret != nullptr && ret->getReturnValue() != nullptr &&
        !llvm::isa<llvm::Constant>(ret->getReturnValue()) &&
        (safe->cxx || mayBeOwn(function, ret->getReturnValue())) &&
        block.getTerminatingMustTailCall() == nullptr)
      returns.push_back(ret);
  if (returns.empty())
    return;
  llvm::Function *frameAddress = llvm::Intrinsic::getOrInsertDeclaration(
      &module.module, llvm::Intrinsic::frameaddress, {module.ptr});
  llvm::Function *stackSave = llvm::Intrinsic::getOrInsertDeclaration(
      &module.module, llvm::Intrinsic::stacksave, {module.ptr});
  const llvm::FunctionCallee fail = module.runtime(
      "frame_escape",
      llvm::FunctionType::get(llvm::Type::getVoidTy(module.context),
                              {module.i64, module.ptr, module.ptr}, false));
  llvm::StringRef name = function.getName();
  name.consume_back(".weavec.safe");
  for (llvm::ReturnInst *ret : returns) {
    llvm::IRBuilder<> builder(ret);
    // [sp - 64 KiB, the frame record's end): the function's own frame and
    // those of the calls it made, which are gone.
    llvm::Value *low = builder.CreateSub(
        builder.CreatePtrToInt(builder.CreateCall(stackSave), module.i64),
        llvm::ConstantInt::get(module.i64, 65536));
    llvm::Value *high = builder.CreateAdd(
        builder.CreatePtrToInt(
            builder.CreateCall(frameAddress, {builder.getInt32(0)}),
            module.i64),
        llvm::ConstantInt::get(module.i64, 16));
    llvm::Value *address =
        builder.CreatePtrToInt(ret->getReturnValue(), module.i64);
    llvm::Value *inside = builder.CreateICmpULT(builder.CreateSub(address, low),
                                                builder.CreateSub(high, low));
    llvm::Instruction *then = llvm::SplitBlockAndInsertIfThen(
        inside, ret->getIterator(), /*Unreachable=*/false,
        llvm::MDBuilder(module.context).createUnlikelyBranchWeights());
    llvm::IRBuilder<> slow(then);
    slow.CreateCall(fail, {address, module.text(llvm::demangle(name)),
                           module.site(ret->getDebugLoc(), 0)});
  }
}

/// RFC 0050 §2.4: the place of a range-based `for` an instruction made at
/// its colon would have, `<file>:<line>:<column>` (the function's own
/// instruction, not one inlined), or empty.
static std::string loopPlace(const llvm::Instruction &instruction) {
  const llvm::DebugLoc &location = instruction.getDebugLoc();
  if (!location || location.getInlinedAt() != nullptr)
    return {};
  return (llvm::sys::path::filename(location->getFilename()) + ":" +
          llvm::Twine(location.getLine()) + ":" +
          llvm::Twine(location.getCol()))
      .str();
}

bool rangeElement(const ModuleContext &module, const llvm::Function &function,
                  const llvm::Instruction &instruction) {
  return fastCxxUnit(module) && llvm::isa<llvm::LoadInst>(instruction) &&
         !module.options.safe->rangeLoops.empty() &&
         fastCodeOf(module, function) == FastCode::Safe &&
         module.options.safe->rangeLoops.contains(
             (function.getName().split(".weavec.safe").first + ":" +
              loopPlace(instruction))
                 .str());
}

void guardMadeViews(ModuleContext &module, llvm::Function &function) {
  if (!fastCxxUnit(module))
    return;
  // (`std::views::counted` makes one of what safe code gave it.)
  if (const FastCode code = fastCodeOf(module, function);
      code != FastCode::Safe && code != FastCode::Library)
    return;
  const SafeUnit &safe = *module.options.safe;
  std::vector<std::pair<llvm::CallBase *, const SafeUnit::ViewLayout *>> made;
  for (llvm::BasicBlock &block : function)
    for (llvm::Instruction &instruction : block)
      if (auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction))
        if (const llvm::Function *callee = call->getCalledFunction();
            callee != nullptr && call->arg_size() != 0)
          if (const auto found = safe.viewMakers.find(callee->getName());
              found != safe.viewMakers.end())
            made.emplace_back(call, &found->second);
  for (const auto &[call, layout] : made) {
    llvm::Instruction *after = nullptr;
    if (auto *invoke = llvm::dyn_cast<llvm::InvokeInst>(call)) {
      llvm::BasicBlock *normal = invoke->getNormalDest();
      if (normal->getSinglePredecessor() == nullptr)
        normal = llvm::SplitEdge(invoke->getParent(), normal);
      after = &*normal->getFirstInsertionPt();
    } else {
      after = call->getNextNode();
    }
    llvm::IRBuilder<> builder(after);
    builder.SetCurrentDebugLocation(call->getDebugLoc());
    llvm::Value *view = call->getArgOperand(0);
    llvm::Value *data = builder.CreateLoad(
        module.ptr,
        builder.CreateConstGEP1_64(module.i8, view, layout->pointerOffset));
    llvm::Value *count = llvm::ConstantInt::get(module.i64, layout->constant);
    if (const auto at = static_cast<std::uint64_t>(layout->countOffset);
        layout->countOffset >= 0)
      count = builder.CreateZExtOrTrunc(
          builder.CreateLoad(
              builder.getIntNTy(static_cast<unsigned>(layout->countWidth) * 8),
              builder.CreateConstGEP1_64(module.i8, view, at)),
          module.i64);
    // A count whose bytes overflow is longer than any object: all ones.
    llvm::Value *product = builder.CreateBinaryIntrinsic(
        llvm::Intrinsic::umul_with_overflow, count,
        llvm::ConstantInt::get(module.i64, layout->elementSize));
    llvm::Value *bytes =
        builder.CreateSelect(builder.CreateExtractValue(product, 1),
                             llvm::ConstantInt::getAllOnesValue(module.i64),
                             builder.CreateExtractValue(product, 0));
    const unsigned row = module.row(function, call->getDebugLoc(), "view", 0,
                                    LedgerRow::Outcome::Guarded, "view");
    module.insertRange(after, data, bytes, 0, row);
  }
}

/// Whether `value`, a reference, goes on: it is given to a function, returned
/// or stored. (An access to it in place has a guard of its own.)
static bool goesOn(const llvm::Value &value) {
  return llvm::any_of(value.uses(), [](const llvm::Use &use) {
    const llvm::User *user = use.getUser();
    if (const auto *store = llvm::dyn_cast<llvm::StoreInst>(user))
      return store->getValueOperand() == use.get();
    if (llvm::isa<llvm::GEPOperator>(user))
      return goesOn(*user);
    return !llvm::isa<llvm::LoadInst, llvm::ICmpInst, llvm::MemIntrinsic>(user);
  });
}

/// The metadata of what was guarded for `bytes` where it was made.
static llvm::MDNode *madeOf(const ModuleContext &module, std::uint64_t bytes) {
  return llvm::MDNode::get(
      module.context,
      llvm::ConstantAsMetadata::get(llvm::ConstantInt::get(module.i64, bytes)));
}

/// Where the result of `call` may first be used.
static llvm::Instruction &afterCall(llvm::CallBase &call) {
  auto *invoke = llvm::dyn_cast<llvm::InvokeInst>(&call);
  if (invoke == nullptr)
    return *call.getNextNode();
  llvm::BasicBlock *normal = invoke->getNormalDest();
  if (normal->getSinglePredecessor() == nullptr)
    normal = llvm::SplitEdge(invoke->getParent(), normal);
  return *normal->getFirstInsertionPt();
}

/// Guards `bytes` at `pointer` before `at`. The object is in one block, or in
/// none: of a large one the two ends say as much as all of it.
static void guardObject(ModuleContext &module, llvm::Instruction &at,
                        llvm::Value *pointer, std::uint64_t bytes,
                        const llvm::DebugLoc &location) {
  constexpr std::uint64_t Whole = 64;
  constexpr std::uint64_t End = 16;
  const unsigned row =
      module.row(*at.getFunction(), location, "reference", bytes,
                 LedgerRow::Outcome::Guarded, "reference");
  const auto guard = [&](llvm::Value *from, std::uint64_t width) {
    llvm::CallInst *marker = module.insertGuard(
        &at, from, width, llvm::Align(1), /*flags=*/0, nullptr, row);
    marker->setDebugLoc(location);
    marker->setMetadata(MadeMetadata, madeOf(module, width));
  };
  if (bytes <= Whole) {
    guard(pointer, bytes);
    return;
  }
  guard(pointer, End);
  llvm::IRBuilder<> builder(&at);
  guard(builder.CreateConstGEP1_64(module.i8, pointer, bytes - End), End);
}

void guardReference(ModuleContext &module, llvm::CallInst &marker,
                    llvm::Value *pointer, std::uint64_t bytes, bool orNull) {
  const llvm::Function &function = *marker.getFunction();
  if (bytes == 0 || !fastCxxUnit(module) ||
      fastCodeOf(module, function) != FastCode::Safe ||
      module.isUnsafe(marker.getDebugLoc()) ||
      namedObject(pointer, bytes, module.layout) != nullptr)
    return;
  llvm::Instruction *before = &marker;
  if (orNull && !llvm::isa<llvm::GetElementPtrInst>(pointer)) {
    if (llvm::isa<llvm::ConstantPointerNull>(pointer))
      return;
    llvm::IRBuilder<> builder(&marker);
    before = llvm::SplitBlockAndInsertIfThen(builder.CreateIsNotNull(pointer),
                                             marker.getIterator(),
                                             /*Unreachable=*/false);
  }
  const unsigned row =
      module.row(function, marker.getDebugLoc(), "reference", bytes,
                 LedgerRow::Outcome::Guarded, "reference");
  llvm::CallInst *guard = module.insertGuard(
      before, pointer, bytes, llvm::Align(1),
      orNull ? MarkerBelieved | MarkerKeep : 0, nullptr, row);
  guard->setDebugLoc(marker.getDebugLoc());
  guard->setMetadata(RefersMetadata, madeOf(module, bytes));
}

void askNodes(ModuleContext &module, llvm::Function &function) {
  if (module.options.safe == nullptr ||
      (module.options.safe->nodeReads.empty() &&
       module.options.safe->elementReads.empty()))
    return;
  const SafeUnit &safe = *module.options.safe;
  llvm::StringRef name = function.getName();
  name.consume_back(".weavec.safe");
  if (!safe.definedSafe.contains(name) && !safe.nodeReaders.contains(name))
    return;
  std::vector<std::pair<llvm::CallBase *, const SafeUnit::NodeRead *>> reads;
  for (llvm::Instruction &instruction : llvm::instructions(function))
    if (auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction);
        call != nullptr && call->getType()->isPointerTy() &&
        !module.isUnsafe(call->getDebugLoc()))
      if (const llvm::Function *callee = call->getCalledFunction()) {
        // §5: the comparison with the end was the check.
        if (fastCxxUnit(module) && !safe.elementReads.empty())
          if (const std::string place = loopPlace(*call); !place.empty())
            if (const std::uint64_t bytes = safe.elementReads.lookup(
                    (name + ":" + place + ":" +
                     callee->getName().split(TrustedSuffix).first)
                        .str());
                bytes != 0) {
              call->setMetadata(MadeMetadata, madeOf(module, bytes));
              continue;
            }
        if (const auto found = safe.nodeReads.find(callee->getName());
            found != safe.nodeReads.end())
          reads.emplace_back(call, &found->second);
      }
  for (const auto &[call, read] : reads) {
    llvm::Constant *layout = layoutGlobal(module, read->layout);
    if (layout == nullptr)
      continue;
    llvm::IRBuilder<> builder(&afterCall(*call));
    builder.SetCurrentDebugLocation(call->getDebugLoc());
    builder.CreateCall(
        module.runtime("element", llvm::FunctionType::get(
                                      llvm::Type::getVoidTy(module.context),
                                      {module.ptr, module.ptr, module.i64,
                                       module.i32, module.ptr},
                                      false)),
        {call, layout, llvm::ConstantInt::get(module.i64, read->offset),
         llvm::ConstantInt::get(module.i32, read->elsewhere ? 1 : 0),
         module.site(call->getDebugLoc(), 0)});
    // A node of the heap, whose value is an object of its type.
    if (fastCxxUnit(module))
      call->setMetadata(MadeMetadata, madeOf(module, read->bytes));
  }
}

void askElements(ModuleContext &module, llvm::Function &function) {
  if (module.options.safe == nullptr ||
      module.options.safe->elementAsks.empty())
    return;
  const SafeUnit &safe = *module.options.safe;
  llvm::StringRef name = function.getName();
  name.consume_back(".weavec.safe");
  if (!safe.definedSafe.contains(name))
    return;
  std::vector<std::pair<llvm::CallBase *, const SafeUnit::ElementAsk *>> asked;
  for (llvm::Instruction &instruction : llvm::instructions(function))
    if (auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction);
        call != nullptr && call->getCalledFunction() != nullptr &&
        !module.isUnsafe(call->getDebugLoc()))
      if (const auto found = safe.elementAsks.find(
              call->getCalledFunction()->getName().split(TrustedSuffix).first);
          found != safe.elementAsks.end())
        asked.emplace_back(call, &found->second);
  for (const auto &[call, ask] : asked) {
    const unsigned first = call->hasStructRetAttr() ? 1 : 0;
    if (call->arg_size() <= first + (ask->indexed ? 1U : 0U))
      continue;
    llvm::IRBuilder<> builder(call);
    llvm::Value *object = call->getArgOperand(first);
    const auto word = [&](std::uint64_t at, llvm::Type *type) {
      return builder.CreateLoad(
          type, builder.CreateConstGEP1_64(module.i8, object, at));
    };
    llvm::Value *none = nullptr;
    using Shape = SafeUnit::ElementAsk::Shape;
    if (ask->shape == Shape::Ring) {
      none = builder.CreateICmpEQ(word(0, module.ptr), object);
    } else {
      constexpr std::uint64_t Word = 8;
      const auto bits = [&](std::uint64_t at) {
        return builder.CreateAdd(
            builder.CreateShl(word(at, module.i64), 3),
            builder.CreateZExt(word(at + Word, module.i32), module.i64));
      };
      llvm::Value *size = nullptr;
      if (ask->shape == Shape::Bits)
        size = builder.CreateSub(bits(2 * Word), bits(0));
      else if (ask->shape == Shape::CountedBits)
        size = word(Word, module.i64);
      else
        size = builder.CreateUDiv(
            builder.CreateSub(word(Word, module.i64), word(0, module.i64)),
            llvm::ConstantInt::get(module.i64, ask->element));
      none = ask->indexed
                 ? builder.CreateICmpUGE(
                       builder.CreateZExtOrTrunc(call->getArgOperand(first + 1),
                                                 module.i64),
                       size)
                 : builder.CreateICmpEQ(size,
                                        llvm::ConstantInt::get(module.i64, 0));
    }
    llvm::Instruction *stop = llvm::SplitBlockAndInsertIfThen(
        none, call->getIterator(), false,
        llvm::MDBuilder(module.context).createUnlikelyBranchWeights());
    builder.SetInsertPoint(stop);
    builder.CreateCall(
        module.runtime(
            "library_assertion",
            llvm::FunctionType::get(llvm::Type::getVoidTy(module.context),
                                    {module.ptr, module.ptr}, false)),
        {builder.CreateGlobalString(ask->message, "__weavec.message"),
         module.site(call->getDebugLoc(), 0)});
  }
}

/// Whether `pointer` is a reference that was read from a member, a comparison
/// that a function object of the library holds: Clang says the alignment of
/// what it refers to, which it says of no pointer.
static bool fromReference(const llvm::Value &pointer) {
  const auto *load = llvm::dyn_cast<llvm::LoadInst>(unspilled(&pointer));
  return load != nullptr && load->hasMetadata(llvm::LLVMContext::MD_align);
}

/// How many calls `std::get` of a tuple is made of, at most.
constexpr unsigned DeepestAccessor = 6;

bool heldReference(const ModuleContext &module, const llvm::Value &pointer) {
  const llvm::Value *value = unspilled(&pointer);
  for (unsigned depth = 0; depth < DeepestAccessor; ++depth) {
    // (Clang says how the object is aligned where it loads a reference, and
    // where it loads no pointer.)
    if (const auto *load = llvm::dyn_cast<llvm::LoadInst>(value)) {
      const auto *local = llvm::dyn_cast<llvm::AllocaInst>(
          llvm::getUnderlyingObject(load->getPointerOperand()));
      return load->hasMetadata(llvm::LLVMContext::MD_align) &&
             (local == nullptr || local->getAllocatedType()->isStructTy());
    }
    const auto *call = llvm::dyn_cast<llvm::CallBase>(value);
    const llvm::Function *callee =
        call != nullptr ? call->getCalledFunction() : nullptr;
    if (callee == nullptr || callee->isDeclaration())
      return false;
    if (const FastCode code = fastCodeOf(module, *callee);
        code != FastCode::Library && code != FastCode::Trusted)
      return false;
    const llvm::Value *returned = nullptr;
    for (const llvm::BasicBlock &block : *callee)
      if (const auto *leave =
              llvm::dyn_cast<llvm::ReturnInst>(block.getTerminator())) {
        if (returned != nullptr || leave->getReturnValue() == nullptr)
          return false;
        returned = leave->getReturnValue();
      }
    if (returned == nullptr)
      return false;
    value = unspilled(returned);
  }
  return false;
}

/// Whether `callee` does nothing with its parameter `index`, as the call of an
/// object with no members does not with the object.
static bool ignoresParameter(const llvm::Function *callee, unsigned index) {
  if (callee == nullptr || callee->isDeclaration() ||
      index >= callee->arg_size())
    return false;
  return llvm::all_of(
      callee->getArg(index)->users(), [&](const llvm::User *user) {
        const auto *store = llvm::dyn_cast<llvm::StoreInst>(user);
        const auto *place =
            store != nullptr
                ? llvm::dyn_cast<llvm::AllocaInst>(store->getPointerOperand())
                : nullptr;
        return place != nullptr &&
               llvm::all_of(place->users(), [&](const llvm::User *use) {
                 return use == store ||
                        (llvm::isa<llvm::LoadInst>(use) && use->use_empty());
               });
      });
}

/// RFC 0045 §4 (amendment 28): a function of the library that is not trusted
/// (`std::sort`, `std::for_each`) finds objects through the iterators that it
/// was given, and may be told to look past them (by a comparison that is no
/// order). What it calls believes the references that it is given.
static void guardGivenByLibrary(ModuleContext &module,
                                llvm::Function &function) {
  std::vector<llvm::CallBase *> calls;
  for (llvm::Instruction &instruction : llvm::instructions(function))
    if (auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction);
        call != nullptr && !llvm::isa<llvm::IntrinsicInst>(call))
      calls.push_back(call);
  for (llvm::CallBase *call : calls) {
    // What a member of an object will refer to.
    if (const std::uint64_t bytes = call->getRetDereferenceableBytes();
        bytes != 0 && call->getType()->isPointerTy() &&
        believedBytes(module, call) == 0 &&
        llvm::any_of(call->users(), [&](const llvm::User *user) {
          const auto *store = llvm::dyn_cast<llvm::StoreInst>(user);
          return store != nullptr && store->getValueOperand() == call &&
                 !llvm::isa<llvm::AllocaInst>(store->getPointerOperand());
        }))
      guardObject(module, afterCall(*call), call, bytes, call->getDebugLoc());
    // (A function that is not safe has guards of its own; so has one that the
    // library's shared object defines: `guardReferences`.)
    const llvm::Function *callee = call->getCalledFunction();
    if (callee != nullptr && (callee->isDeclarationForLinker() ||
                              fastCodeOf(module, *callee) == FastCode::None))
      continue;
    for (unsigned index = 0; index < call->arg_size(); ++index) {
      llvm::Value *pointer = call->getArgOperand(index);
      const std::uint64_t bytes = call->getParamDereferenceableBytes(index);
      if (bytes != 0 && pointer->getType()->isPointerTy() &&
          !call->paramHasAttr(index, llvm::Attribute::StructRet) &&
          !call->isByValArgument(index) &&
          namedObject(pointer, bytes, module.layout) == nullptr &&
          !believedAccess(module, function, pointer, bytes) &&
          !fromReference(*pointer) && !heldReference(module, *pointer) &&
          !ignoresParameter(callee, index))
        guardObject(module, *call, pointer, bytes, call->getDebugLoc());
    }
  }
}

void guardPassedOn(ModuleContext &module, llvm::Function &function) {
  if (!fastCxxUnit(module))
    return;
  const FastCode code = fastCodeOf(module, function);
  if (code == FastCode::Library)
    guardGivenByLibrary(module, function);
  if (code != FastCode::Safe)
    return;
  // A function of the library that is not trusted, whose result nothing is
  // known of.
  const auto untrusted = [&](const llvm::Value *value) {
    const auto *call = llvm::dyn_cast<llvm::CallBase>(value);
    const llvm::Function *callee =
        call != nullptr ? call->getCalledFunction() : nullptr;
    return callee != nullptr && !callee->isIntrinsic() &&
           fastCodeOf(module, *callee) == FastCode::Library &&
           (!callee->isDeclarationForLinker() ||
            namesStandardLibrary(callee->getName())) &&
           believedBytes(module, call) == 0;
  };
  std::vector<llvm::CallBase *> calls;
  for (llvm::Instruction &instruction : llvm::instructions(function))
    if (auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction);
        call != nullptr && !llvm::isa<llvm::IntrinsicInst>(call) &&
        !module.isUnsafe(call->getDebugLoc()))
      calls.push_back(call);
  for (llvm::CallBase *call : calls)
    if (const std::uint64_t bytes = call->getRetDereferenceableBytes();
        bytes != 0 && call->getType()->isPointerTy() && untrusted(call) &&
        goesOn(*call)) {
      guardObject(module, afterCall(*call), call, bytes, call->getDebugLoc());
      call->setMetadata(MadeMetadata, madeOf(module, bytes));
    }
  // What the library gave as a pointer (`it->`, an iterator that is one), and
  // is given on as an object.
  for (llvm::CallBase *call : calls) {
    const llvm::Function *callee = call->getCalledFunction();
    // (The library's own code has guards, unless it is trusted; what its
    // shared object defines is guarded at the call: `guardReferences`.)
    if (callee != nullptr && fastCodeOf(module, *callee) == FastCode::Library &&
        (!callee->isDeclarationForLinker() ||
         namesStandardLibrary(callee->getName())))
      continue;
    for (unsigned index = 0; index < call->arg_size(); ++index) {
      llvm::Value *pointer = call->getArgOperand(index);
      const std::uint64_t bytes = call->getParamDereferenceableBytes(index);
      if (bytes == 0 || !pointer->getType()->isPointerTy() ||
          call->paramHasAttr(index, llvm::Attribute::StructRet) ||
          call->isByValArgument(index))
        continue;
      llvm::APInt offset(module.layout.getIndexTypeSizeInBits(module.ptr), 0);
      const llvm::Value *base =
          strippedBase(pointer, bytes, offset, module.layout);
      if (base != nullptr && untrusted(unspilled(base)))
        guardObject(module, *call, pointer, bytes, call->getDebugLoc());
    }
  }
}

void guardTexts(ModuleContext &module, llvm::Function &function) {
  if (!fastCxxUnit(module) || module.options.safe->texts.empty() ||
      fastCodeOf(module, function) != FastCode::Safe)
    return;
  const SafeUnit &safe = *module.options.safe;
  std::vector<std::pair<llvm::CallBase *, SafeUnit::TextArgument>> given;
  for (llvm::BasicBlock &block : function)
    for (llvm::Instruction &instruction : block)
      if (auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction))
        if (const llvm::Function *callee = call->getCalledFunction();
            callee != nullptr && callee->getName().ends_with(TrustedSuffix))
          if (const auto found = safe.texts.find(
                  callee->getName().drop_back(TrustedSuffix.size()));
              found != safe.texts.end())
            for (SafeUnit::TextArgument text : found->second) {
              if (text.fromLast)
                text.pointer = call->arg_size() - text.pointer;
              if (text.pointer < call->arg_size() &&
                  text.count.value_or(0) < call->arg_size())
                given.emplace_back(call, text);
            }
  for (const auto &[call, text] : given) {
    llvm::Value *pointer = call->getArgOperand(text.pointer);
    llvm::StringRef literal;
    if (!text.count.has_value() &&
        llvm::getConstantStringInfo(pointer, literal, /*TrimAtNul=*/false) &&
        literal.contains('\0'))
      continue;
    const unsigned row = module.row(
        function, call->getDebugLoc(), "text", 0, LedgerRow::Outcome::Guarded,
        text.count.has_value() ? "range" : "string");
    llvm::IRBuilder<> builder(call);
    if (text.indirect)
      pointer = builder.CreateLoad(module.ptr, pointer);
    if (text.count.has_value())
      module.insertRange(call, pointer,
                         builder.CreateZExtOrTrunc(
                             call->getArgOperand(*text.count), module.i64),
                         0, row);
    else
      module.insertString(builder, pointer,
                          llvm::ConstantInt::getAllOnesValue(module.i64), row,
                          /*flags=*/0);
  }
}

void cloneTrusted(ModuleContext &module, llvm::Module &ir) {
  const SafeUnit &safe = *module.options.safe;
  // The library functions reached from the safe functions' calls of
  // trusted ones, cloned once each; the clones call clones.
  llvm::DenseMap<llvm::Function *, llvm::Function *> clones;
  std::vector<llvm::Function *> work;
  auto cloneOf = [&](llvm::Function *original) -> llvm::Function * {
    if (const auto found = clones.find(original); found != clones.end())
      return found->second;
    llvm::ValueToValueMapTy map;
    llvm::Function *copy = llvm::CloneFunction(original, map);
    copy->setName(original->getName() + TrustedSuffix);
    // Never the symbol a guarded unit's instantiation has: the same name
    // in every fast unit, kept once.
    if (original->hasLocalLinkage()) {
      copy->setLinkage(llvm::GlobalValue::InternalLinkage);
    } else {
      copy->setLinkage(llvm::GlobalValue::LinkOnceODRLinkage);
      copy->setVisibility(llvm::GlobalValue::HiddenVisibility);
      if (original->hasComdat())
        copy->setComdat(ir.getOrInsertComdat(copy->getName()));
    }
    clones[original] = copy;
    work.push_back(copy);
    noteLibrary(module, "trusted", *original, {}, original->getName(),
                safe.cxxTrusted.contains(original->getName()) ? "called"
                                                              : "reached");
    return copy;
  };
  // Whether a call from trusted code goes to a clone: a library function
  // the unit defines (not the program's, which runs as it is).
  auto clonable = [&](const llvm::Function *callee) {
    return callee != nullptr && !callee->isDeclaration() &&
           !callee->isInterposable() && !callee->isIntrinsic() &&
           !callee->hasFnAttribute(llvm::Attribute::Naked) &&
           !ModuleContext::isRuntimeName(callee->getName()) &&
           fastCodeOf(module, *callee) == FastCode::Library;
  };
  // A constant table of the library's functions trusted code calls through
  // (a variant's visitors): a copy of it that names their clones.
  llvm::DenseMap<llvm::GlobalVariable *, llvm::GlobalVariable *> tables;
  std::function<llvm::Constant *(llvm::Constant *)> remap =
      [&](llvm::Constant *value) -> llvm::Constant * {
    if (auto *function = llvm::dyn_cast<llvm::Function>(value))
      return clonable(function) ? cloneOf(function) : function;
    if (llvm::isa<llvm::GlobalValue>(value) || value->getNumOperands() == 0)
      return value;
    llvm::SmallVector<llvm::Constant *, 8> operands;
    bool changed = false;
    for (llvm::Value *operand : value->operands()) {
      llvm::Constant *mapped = remap(llvm::cast<llvm::Constant>(operand));
      changed |= mapped != operand;
      operands.push_back(mapped);
    }
    if (!changed)
      return value;
    if (const auto *array = llvm::dyn_cast<llvm::ConstantArray>(value))
      return llvm::ConstantArray::get(array->getType(), operands);
    if (const auto *structure = llvm::dyn_cast<llvm::ConstantStruct>(value))
      return llvm::ConstantStruct::get(structure->getType(), operands);
    return value;
  };
  auto tableOf = [&](llvm::GlobalVariable *table) -> llvm::GlobalVariable * {
    if (const auto found = tables.find(table); found != tables.end())
      return found->second;
    tables[table] = table;
    if (!table->isConstant() || !table->hasInitializer() ||
        table->isInterposable())
      return table;
    llvm::Constant *initializer = remap(table->getInitializer());
    if (initializer == table->getInitializer())
      return table;
    auto *copy =
        new llvm::GlobalVariable(ir, table->getValueType(), /*isConstant=*/true,
                                 llvm::GlobalValue::PrivateLinkage, initializer,
                                 table->getName() + TrustedSuffix);
    copy->setAlignment(table->getAlign());
    copy->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
    tables[table] = copy;
    return copy;
  };
  // The copy of the table that `value` is, or points into (a constructor stores
  // the place in a class's table of virtual functions where they start).
  const auto tableAt = [&](llvm::Value *value) -> llvm::Constant * {
    auto *place = llvm::dyn_cast<llvm::GEPOperator>(value);
    auto *table = llvm::dyn_cast<llvm::GlobalVariable>(
        place != nullptr ? place->getPointerOperand() : value);
    if (table == nullptr ||
        (place != nullptr && !llvm::isa<llvm::Constant>(value)))
      return nullptr;
    llvm::GlobalVariable *copy = tableOf(table);
    if (copy == table)
      return nullptr;
    if (place == nullptr)
      return copy;
    llvm::SmallVector<llvm::Constant *, 4> operands{copy};
    for (llvm::Value *index : place->indices())
      operands.push_back(llvm::cast<llvm::Constant>(index));
    return llvm::cast<llvm::ConstantExpr>(value)->getWithOperands(operands);
  };
  // RFC 0050 §2.4: a range-based `for`'s iterator calls too. RFC 0074 §5: and
  // what reads or steps an iterator that was compared with the end.
  const auto trustedPlace = [&](const llvm::Function &caller,
                                const llvm::CallBase &call) {
    if (safe.rangeLoops.empty() && safe.elementReads.empty() &&
        safe.elementSteps.empty())
      return false;
    const std::string place = loopPlace(call);
    const std::string callee = call.getCalledFunction()->getName().str();
    if (safe.rangeLoops.contains(place + ":" + callee))
      return true;
    const std::string key = (caller.getName().split(".weavec.safe").first +
                             ":" + place + ":" + callee)
                                .str();
    return safe.elementReads.lookup(key) != 0 || safe.elementSteps.lookup(key);
  };
  auto redirect = [&](llvm::Function &caller, bool trusted) {
    for (llvm::BasicBlock &block : caller)
      for (llvm::Instruction &instruction : block) {
        if (trusted)
          for (llvm::Use &use : instruction.operands())
            if (llvm::Constant *copy = tableAt(use.get()); copy != nullptr)
              use.set(copy);
        auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction);
        llvm::Function *callee =
            call != nullptr ? call->getCalledFunction() : nullptr;
        if (!clonable(callee) ||
            (!trusted && !safe.cxxTrusted.contains(callee->getName()) &&
             !trustedPlace(caller, *call)))
          continue;
        call->setCalledFunction(cloneOf(callee));
      }
  };
  std::vector<llvm::Function *> safeFunctions;
  for (llvm::Function &function : ir)
    if (!function.isDeclaration() &&
        fastCodeOf(module, function) == FastCode::Safe)
      safeFunctions.push_back(&function);
  for (llvm::Function *function : safeFunctions)
    redirect(*function, /*trusted=*/false);
  while (!work.empty()) {
    llvm::Function *clone = work.back();
    work.pop_back();
    redirect(*clone, /*trusted=*/true);
  }
}

} // namespace weavec::frontend::guard

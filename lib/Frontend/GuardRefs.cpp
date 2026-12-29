//===- GuardRefs.cpp - Marks at the stores of references ------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0058. A typed heap block is reused at once for the next object of its
// type only if no pointer to it was ever written into memory as anything
// but its owner's link. The runtime keeps a byte for each granule of the
// arena (the map of marks); every store of a pointer into memory that is
// not a private local of the storing function writes the byte of the
// pointer's granule (a mark), and a release that finds a mark sends the
// block through the quarantine and a sweep.
//
// The default is the mark. Four facts, each decided before inlining from
// the function's own code and the checker's annotations, and recorded on
// one instruction, exempt a store (§4):
//
//   1. a link (`weavec.link` on the store): the store's address is a
//      member the checker says an owner keeps its block's address in: a
//      `WEAVEC_OWNED` member or element in C, a member of the structure of
//      a library owner in C++ (`weavec.link` on the member);
//   2. moved by the library (`weavec.moved` on the store, `weavec.inmemory`
//      on the load, both naming the library function): the standard
//      library's code moves a pointer it loaded from memory;
//   3. the library's own address (`weavec.link` on the store): the library
//      stores the address of its object or a part of it; and what a
//      constructor of an owner one pointer wide stores (`weavec.owner`);
//   4. a copied reference (`weavec.inmemory` on the load): the value was
//      loaded from a member the checker annotated as a reference, whose
//      store marked it.
//
// An instruction the optimizer rebuilt has no record and marks. A load
// whose address may be a local of the function at the end is no exemption
// (the store into the local may have made no mark).
//
//===----------------------------------------------------------------------===//

#include "GuardPassImpl.h"
#include "weavec/Frontend/EnforcementLedger.h"

#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Analysis/AliasAnalysis.h"
#include "llvm/Analysis/ValueTracking.h"
#include "llvm/Demangle/Demangle.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/MDBuilder.h"
#include "llvm/IR/Operator.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>
#include <vector>

// RFC 0058 §12 (S0): each mark's function, place and value on stderr, to
// find the stores that make a program's blocks referenced; not a user's
// switch.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static llvm::cl::opt<bool> printMarks("weavec-print-marks",
                                      llvm::cl::init(false), llvm::cl::Hidden);

namespace weavec::frontend::guard {

namespace {

/// The records (§4, amendment 2) are alias scopes of one domain, which no
/// access lists as `noalias`, so that they change no alias query: the
/// optimizer keeps an access's scopes through the passes that rebuild it
/// (CSE, PRE, SROA's splits of a memory transfer), merges two accesses'
/// scopes only to their union or to none, and clones the scopes of a
/// function each time it inlines it. A fact is a scope of the domain by its
/// name; a library function's own scope is named for the function, and is
/// on the function too.
constexpr llvm::StringLiteral ScopeDomain = "weavec.refs";
constexpr llvm::StringLiteral ScopeKind = "weavec.refs.scope";
/// The library functions of the unit, as locations name them.
constexpr llvm::StringLiteral LibraryFunctions = "weavec.refs.functions";
/// §10: a store into a reference member, the member's `file:line` (for the
/// ledger's count of the marks through it; a store rebuilt without it is
/// not counted).
constexpr llvm::StringLiteral MemberKind = "weavec.refs.member";
/// A library function's object and the parameters that point to an object
/// of the library (amendment 3), by number, on the function.
constexpr llvm::StringLiteral ObjectsKind = "weavec.refs.objects";
constexpr llvm::StringLiteral LinkFact = "weavec.link";
constexpr llvm::StringLiteral OwnFact = "weavec.own";
constexpr llvm::StringLiteral CopiedFact = "weavec.copied";
/// Amendment 15: a load or a store the program wrote (not the library),
/// wherever the inliner takes it.
constexpr llvm::StringLiteral ProgramFact = "weavec.program";
/// Amendment 19: an access of a fast C++ unit with none of the facts that
/// exempt (a store that is no link's and not the library's own, a load that
/// is neither a link's nor a reference's). Two merged accesses have both's
/// scopes, so a fact that exempts holds only without this one. (In another
/// unit an access with no fact has no scope of the domain, and merging it
/// drops the other's.)
constexpr llvm::StringLiteral OtherFact = "weavec.other";
/// Amendment 22: a store, in a C unit, of a pointer that was compared with
/// the bounds of the pointers it is made from: it is into (or at the end of)
/// their block. It holds only alone.
constexpr llvm::StringLiteral InsideFact = "weavec.inside";
/// Amendment 25: an access of a constructor of the library's owner of one
/// object, or of what it calls (each access of the function's, once the
/// inliner is done with it): a pointer it stores is the owner's. It holds for
/// a store that was written in one function's copy, which has one
/// `weavec.other`: two merged stores have two.
constexpr llvm::StringLiteral OwnerFact = "weavec.owner";
/// Amendment 26: a store of a structure's member that the function was given,
/// or that a call returned, in registers: the function that put the pointer in
/// the structure marked it (or it is a borrow, which the rules follow).
constexpr llvm::StringLiteral PassedFact = "weavec.passed";
/// On such a constructor.
constexpr llvm::StringLiteral OwnerKind = "weavec.refs.owner";
/// Amendment 15: a local a library function declared (on its `alloca`,
/// which the inliner copies with its metadata).
constexpr llvm::StringLiteral LibraryLocalKind = "weavec.refs.local";

/// A function whose marks are made.
constexpr llvm::StringLiteral MarkedAttribute = "weavec-marked";
/// The mark's call until the guards are expanded (`expandMarks`).
constexpr llvm::StringLiteral MarkName = "__weavec.mark";
/// Verify mode's note that an owner holds the pointer (amendment 23): the
/// monitor cannot tell an array of owners from one of references by its type.
constexpr llvm::StringLiteral LinkMarkName = "__weavec.mark.link";

/// Amendment 20: a mark recorded before inlining.
constexpr llvm::StringLiteral EarlyMarkName = "__weavec.mark.early";

/// Amendment 20: keeps the local it is passed in memory until the marks are
/// made: unlike the marks it takes the local's address for good, so that
/// no store into it is dead at a call.
constexpr llvm::StringLiteral HolderName = "__weavec.mark.holder";

/// `__weavec_rt_heap`'s fields the mark reads (runtime/weavec_rt.h).
constexpr std::uint64_t HeapBase = 0;
constexpr std::uint64_t HeapMarks = 16;
constexpr std::uint64_t HeapMarked = 24;

/// The flags of a layout's parts (runtime/weavec_rt.h).
constexpr std::uint32_t PartUnion = 1;
constexpr std::uint32_t PartLink = 8;

} // namespace

/// The annotation's text and the integers of its arguments.
static llvm::StringRef annotationText(const llvm::IntrinsicInst &call) {
  const auto *global = llvm::dyn_cast<llvm::GlobalVariable>(
      call.getArgOperand(1)->stripPointerCasts());
  if (global == nullptr || !global->hasInitializer())
    return {};
  const auto *text =
      llvm::dyn_cast<llvm::ConstantDataArray>(global->getInitializer());
  return text != nullptr && text->isCString() ? text->getAsCString()
                                              : llvm::StringRef();
}
static std::optional<std::uint64_t>
fieldFlags(const llvm::IntrinsicInst &call) {
  const auto *global = llvm::dyn_cast<llvm::GlobalVariable>(
      call.getArgOperand(4)->stripPointerCasts());
  if (global == nullptr || !global->hasInitializer())
    return std::nullopt;
  const llvm::Constant *init = global->getInitializer();
  // `weavec.field`'s integers; the flags are the fifth.
  if (init->getNumOperands() != FieldAnnotationValues)
    return std::nullopt;
  const auto *flags = llvm::dyn_cast<llvm::ConstantInt>(init->getOperand(4));
  if (flags == nullptr)
    return std::nullopt;
  return flags->getZExtValue();
}

/// Whether `scope` is one of the domain's scopes (a fact or a function).
static bool ours(const llvm::MDNode *scope) {
  const llvm::MDNode *domain = llvm::AliasScopeNode(scope).getDomain();
  if (domain == nullptr || domain->getNumOperands() < 2)
    return false;
  const auto *name = llvm::dyn_cast<llvm::MDString>(domain->getOperand(1));
  return name != nullptr && name->getString() == ScopeDomain;
}

/// Whether `scope` names a fact rather than a library function.
static bool isFact(const llvm::MDNode *scope) {
  const llvm::StringRef name = llvm::AliasScopeNode(scope).getName();
  return name == LinkFact || name == OwnFact || name == CopiedFact ||
         name == ProgramFact || name == OtherFact || name == InsideFact ||
         name == OwnerFact || name == PassedFact;
}

/// The domain's scopes on `instruction`.
static llvm::SmallVector<const llvm::MDNode *, 2>
scopesOf(const llvm::Instruction &instruction) {
  llvm::SmallVector<const llvm::MDNode *, 2> found;
  if (const llvm::MDNode *list =
          instruction.getMetadata(llvm::LLVMContext::MD_alias_scope))
    for (const llvm::MDOperand &each : list->operands())
      if (const auto *scope = llvm::dyn_cast<llvm::MDNode>(each);
          scope != nullptr && ours(scope))
        found.push_back(scope);
  return found;
}

static bool hasFact(const llvm::Instruction &instruction,
                    llvm::StringRef fact) {
  return llvm::any_of(scopesOf(instruction), [&](const llvm::MDNode *scope) {
    return llvm::AliasScopeNode(scope).getName() == fact;
  });
}

/// Whether a constructor of an owner wrote `store`, one function's copy
/// alone.
static bool makesOwner(const llvm::StoreInst &store) {
  return hasFact(store, OwnerFact) && !hasFact(store, ProgramFact) &&
         !hasFact(store, InsideFact) &&
         llvm::count_if(scopesOf(store), [](const llvm::MDNode *scope) {
           return llvm::AliasScopeNode(scope).getName() == OtherFact;
         }) == 1;
}

/// Whether `store`, or every store merged into it, is a link's or the
/// library's own.
static bool storesLink(const llvm::StoreInst &store) {
  return ((hasFact(store, LinkFact) || hasFact(store, OwnFact)) &&
          !hasFact(store, OtherFact) && !hasFact(store, InsideFact)) ||
         makesOwner(store);
}

/// Whether `store`, and every store merged into it, is of a pointer into the
/// block of the pointers it is made from.
static bool storesInside(const llvm::Instruction *store) {
  if (store == nullptr)
    return false;
  const llvm::SmallVector<const llvm::MDNode *, 2> scopes = scopesOf(*store);
  return !scopes.empty() && llvm::all_of(scopes, [](const auto *scope) {
    return llvm::AliasScopeNode(scope).getName() == InsideFact;
  });
}

/// Whether `store`, and every store merged into it, is of what was marked where
/// it was put in a structure, or a link's.
static bool storesPassed(const llvm::StoreInst &store) {
  const llvm::SmallVector<const llvm::MDNode *, 2> scopes = scopesOf(store);
  return hasFact(store, PassedFact) &&
         llvm::all_of(scopes, [](const auto *scope) {
           const llvm::StringRef name = llvm::AliasScopeNode(scope).getName();
           return name == PassedFact || name == LinkFact || name == ProgramFact;
         });
}

/// Whether `load`, or every load merged into it, is a link's.
static bool loadsLink(const llvm::LoadInst &load) {
  return hasFact(load, LinkFact) && !hasFact(load, CopiedFact) &&
         !hasFact(load, OtherFact);
}

/// Whether `load`, or every load merged into it, is a reference's.
static bool loadsReference(const llvm::LoadInst &load) {
  return hasFact(load, CopiedFact) && !hasFact(load, LinkFact) &&
         !hasFact(load, OtherFact);
}

/// `instruction`'s alias scopes and `scope`'s.
static void addScope(llvm::Instruction &instruction, llvm::MDNode *scope) {
  instruction.setMetadata(
      llvm::LLVMContext::MD_alias_scope,
      llvm::MDNode::concatenate(
          instruction.getMetadata(llvm::LLVMContext::MD_alias_scope), scope));
}

/// The stores into `address` (through GEPs when `elements`), recorded with
/// `stores`, and the loads from it with `loads` (none when null); the
/// stores into the array a load of it points to with `elementStores`.
static void recordUses(llvm::Value *address, bool elements,
                       llvm::MDNode *stores, llvm::MDNode *loads,
                       llvm::MDNode *elementStores) {
  llvm::SmallVector<llvm::Value *, 8> work{address};
  llvm::SmallPtrSet<llvm::Value *, 8> seen;
  while (!work.empty()) {
    llvm::Value *at = work.pop_back_val();
    if (!seen.insert(at).second)
      continue;
    for (llvm::User *user : at->users()) {
      if (auto *store = llvm::dyn_cast<llvm::StoreInst>(user)) {
        if (stores != nullptr && store->getPointerOperand() == at)
          addScope(*store, stores);
      } else if (auto *load = llvm::dyn_cast<llvm::LoadInst>(user)) {
        if (loads != nullptr && load->getType()->isPointerTy())
          addScope(*load, loads);
        if (elementStores != nullptr && load->getType()->isPointerTy())
          recordUses(load, /*elements=*/true, elementStores, nullptr, nullptr);
      } else if (auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(user)) {
        if (elements || gep->hasAllZeroIndices())
          work.push_back(gep);
      } else if (auto *inner = llvm::dyn_cast<llvm::IntrinsicInst>(user);
                 inner != nullptr &&
                 inner->getIntrinsicID() == llvm::Intrinsic::ptr_annotation &&
                 inner->getArgOperand(0) == at) {
        // Another annotation of the same member.
        work.push_back(inner);
      }
    }
  }
}

/// Amendment 28: the stores into a member of the library's structure through
/// a function that returns its address (`_M_leftmost() = node`), recorded
/// with `link`, as those that name one of the `links` are.
static void recordAccessors(const ModuleContext &module,
                            const std::vector<llvm::IntrinsicInst *> &links,
                            llvm::MDNode *link) {
  llvm::SmallVector<llvm::Value *, 16> work(links.begin(), links.end());
  llvm::SmallPtrSet<const llvm::Value *, 16> places(links.begin(), links.end());
  llvm::SmallPtrSet<const llvm::Function *, 16> seen;
  const auto returnsPlace = [&](const llvm::BasicBlock &block) {
    const auto *exit = llvm::dyn_cast<llvm::ReturnInst>(block.getTerminator());
    return exit == nullptr || places.contains(exit->getReturnValue());
  };
  while (!work.empty()) {
    llvm::Value *place = work.pop_back_val();
    for (llvm::User *each : place->users()) {
      auto *exit = llvm::dyn_cast<llvm::ReturnInst>(each);
      if (exit == nullptr)
        continue;
      llvm::Function &function = *exit->getFunction();
      if (!llvm::all_of(function, returnsPlace) ||
          !seen.insert(&function).second)
        continue;
      for (llvm::User *user : function.users()) {
        auto *call = llvm::dyn_cast<llvm::CallBase>(user);
        if (call == nullptr || call->getCalledFunction() != &function)
          continue;
        const FastCode code = fastCodeOf(module, *call->getFunction());
        if (code != FastCode::Library && code != FastCode::Trusted)
          continue;
        recordUses(call, /*elements=*/false, link, nullptr, nullptr);
        places.insert(call);
        work.push_back(call);
      }
    }
  }
}

/// §10: the stores into the reference member `call` annotates, with the
/// member's place (Clang's annotation carries its declaration's file and
/// line).
static void nameStores(llvm::IntrinsicInst &call) {
  const auto *file = llvm::dyn_cast<llvm::GlobalVariable>(
      call.getArgOperand(2)->stripPointerCasts());
  const auto *line = llvm::dyn_cast<llvm::ConstantInt>(call.getArgOperand(3));
  const auto *text =
      file != nullptr && file->hasInitializer()
          ? llvm::dyn_cast<llvm::ConstantDataArray>(file->getInitializer())
          : nullptr;
  if (text == nullptr || !text->isCString() || line == nullptr)
    return;
  llvm::MDNode *name = nullptr;
  llvm::SmallVector<llvm::Value *, 8> work{&call};
  llvm::SmallPtrSet<llvm::Value *, 8> seen;
  while (!work.empty()) {
    llvm::Value *at = work.pop_back_val();
    if (!seen.insert(at).second)
      continue;
    for (llvm::User *user : at->users())
      if (auto *store = llvm::dyn_cast<llvm::StoreInst>(user);
          store != nullptr && store->getPointerOperand() == at) {
        if (name == nullptr)
          name = llvm::MDNode::get(
              call.getContext(),
              llvm::MDString::get(call.getContext(),
                                  (text->getAsCString() + ":" +
                                   llvm::Twine(line->getZExtValue()))
                                      .str()));
        store->setMetadata(MemberKind, name);
      } else if (auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(user);
                 gep != nullptr && gep->hasAllZeroIndices()) {
        work.push_back(gep);
      } else if (auto *inner = llvm::dyn_cast<llvm::IntrinsicInst>(user);
                 inner != nullptr &&
                 inner->getIntrinsicID() == llvm::Intrinsic::ptr_annotation &&
                 inner->getArgOperand(0) == at) {
        work.push_back(inner);
      }
  }
}

/// Before the optimizer a parameter is read back from the local Clang
/// spilled it to: the parameter, when `value` is such a read (through
/// GEPs and casts of the read).
static const llvm::Argument *parameterOf(const llvm::Value *value) {
  for (unsigned depth = 0; depth < 16; ++depth) {
    value = value->stripPointerCasts();
    if (const auto *gep = llvm::dyn_cast<llvm::GEPOperator>(value)) {
      value = gep->getPointerOperand();
      continue;
    }
    if (const auto *argument = llvm::dyn_cast<llvm::Argument>(value))
      return argument;
    const auto *load = llvm::dyn_cast<llvm::LoadInst>(value);
    const auto *slot =
        load != nullptr
            ? llvm::dyn_cast<llvm::AllocaInst>(load->getPointerOperand())
            : nullptr;
    if (slot == nullptr)
      return nullptr;
    const llvm::StoreInst *only = nullptr;
    for (const llvm::User *user : slot->users()) {
      if (const auto *store = llvm::dyn_cast<llvm::StoreInst>(user)) {
        if (only != nullptr || store->getPointerOperand() != slot)
          return nullptr;
        only = store;
      } else if (!llvm::isa<llvm::LoadInst>(user) &&
                 !llvm::isa<llvm::IntrinsicInst>(user)) {
        return nullptr;
      }
    }
    if (only == nullptr)
      return nullptr;
    value = only->getValueOperand();
  }
  return nullptr;
}

/// The parameter Clang spilled to the local `slot`, if it is one.
static const llvm::Argument *spilled(const llvm::Value *slot) {
  if (!llvm::isa<llvm::AllocaInst>(slot))
    return nullptr;
  const llvm::Argument *only = nullptr;
  for (const llvm::User *user : slot->users())
    if (const auto *store = llvm::dyn_cast<llvm::StoreInst>(user);
        store != nullptr && store->getPointerOperand() == slot) {
      const auto *parameter =
          llvm::dyn_cast<llvm::Argument>(store->getValueOperand());
      if (parameter == nullptr || only != nullptr)
        return nullptr;
      only = parameter;
    }
  return only;
}

/// The parameter that is a library function's object: its first, or its
/// second after a returned structure's address.
static const llvm::Argument *objectOf(const llvm::Function &function) {
  if (function.arg_empty())
    return nullptr;
  const llvm::Argument *first = function.getArg(0);
  if (first->hasStructRetAttr())
    first = function.arg_size() > 1 ? function.getArg(1) : nullptr;
  return first != nullptr && first->getType()->isPointerTy() ? first : nullptr;
}

/// Whether `address` is (a part of) the structure the function returns
/// through `result`: the program's memory, not the library's (amendment 2).
static bool writesResult(const llvm::Value *address,
                         const llvm::Argument *result) {
  return result != nullptr && parameterOf(address) == result;
}

/// The mangled name of the class an access tag's member is of (its TBAA
/// base type, `_ZTS` and the name), or empty.
static llvm::StringRef classOf(const llvm::MDNode *tag) {
  if (tag == nullptr || tag->getNumOperands() < 3)
    return {};
  const auto *base = llvm::dyn_cast<llvm::MDNode>(tag->getOperand(0));
  if (base == nullptr || base == tag->getOperand(1) ||
      base->getNumOperands() < 1)
    return {};
  const auto *name = llvm::dyn_cast<llvm::MDString>(base->getOperand(0));
  if (name == nullptr || !name->getString().starts_with("_ZTS"))
    return {};
  return name->getString().drop_front(4);
}

/// Whether the access tag `tag` names a member of a C++ class: its base
/// type's name is the class's mangled name, which one class has in a unit.
static bool memberOfClass(const llvm::MDNode *tag) {
  return !classOf(tag).empty();
}

/// Amendment 10: Clang annotates a member where an expression names it,
/// not where a constructor's initializer list or a defaulted copy
/// initializes it, so a link stored or read there has no annotation. Its
/// access tag is the one an annotated access of the member carries (the
/// class and the member's offset in it): a load or a store of a pointer
/// with that tag is the link's.
static void linkByTags(llvm::Module &ir, llvm::MDNode *link) {
  llvm::SmallPtrSet<const llvm::MDNode *, 16> tags;
  std::vector<llvm::Instruction *> others;
  for (llvm::Function &function : ir)
    for (llvm::Instruction &instruction : llvm::instructions(function)) {
      const llvm::Type *type = nullptr;
      if (const auto *store = llvm::dyn_cast<llvm::StoreInst>(&instruction))
        type = store->getValueOperand()->getType();
      else if (llvm::isa<llvm::LoadInst>(instruction))
        type = instruction.getType();
      if (type == nullptr || !type->isPointerTy())
        continue;
      const llvm::MDNode *tag =
          instruction.getMetadata(llvm::LLVMContext::MD_tbaa);
      if (!memberOfClass(tag))
        continue;
      if (hasFact(instruction, LinkFact))
        tags.insert(tag);
      else
        others.push_back(&instruction);
    }
  for (llvm::Instruction *instruction : others)
    if (tags.contains(instruction->getMetadata(llvm::LLVMContext::MD_tbaa)))
      addScope(*instruction, link);
}

/// Amendment 24: where the owners of each struct of a safe C unit are, by the
/// name the struct has in the code (`struct.pair`). (None in a union: another
/// member may be there.)
static llvm::StringMap<llvm::SmallVector<std::uint64_t, 4>>
ownersOf(const ModuleContext &module) {
  llvm::StringMap<llvm::SmallVector<std::uint64_t, 4>> owners;
  if (module.options.safe == nullptr || module.options.safe->cxx)
    return owners;
  llvm::StringSet<> several;
  for (const SafeUnit::TypeLayout &layout :
       llvm::make_second_range(module.options.safe->layouts)) {
    // (`typedef struct { … } pair;` has the name of its type.)
    llvm::StringRef name = layout.display;
    name.consume_front("struct ");
    const auto [at, added] = owners.try_emplace(("struct." + name).str());
    if (!added)
      several.insert(at->getKey());
    for (const auto &part : layout.parts)
      if ((part.flags & PartLink) != 0 && (part.flags & PartUnion) == 0)
        for (std::uint32_t i = 0; i < std::min(part.elements, 16U); ++i)
          // (RFC 0056 amendment 58: several, in each element of an array.)
          for (std::uint32_t j = 0; j <= std::min((part.flags >> 8U), 16U); ++j)
            if (j == 0 || j < part.flags >> 8U)
              at->getValue().push_back(part.offset +
                                       (std::uint64_t{part.stride} * i) +
                                       (std::uint64_t{8} * j));
  }
  // (Two of one name, in two scopes.)
  for (const auto &each : several)
    owners.erase(each.getKey());
  return owners;
}

/// The owners of the struct that the local `alloca` is; null when it has none.
static const llvm::SmallVector<std::uint64_t, 4> *
ownersIn(const llvm::StringMap<llvm::SmallVector<std::uint64_t, 4>> &owners,
         const llvm::AllocaInst &alloca) {
  const auto *record =
      llvm::dyn_cast<llvm::StructType>(alloca.getAllocatedType());
  if (record == nullptr || !record->hasName())
    return nullptr;
  const auto at = owners.find(record->getName());
  return at == owners.end() || at->getValue().empty() ? nullptr
                                                      : &at->getValue();
}

/// Amendment 24: `(struct pair){key, value}` gives its members no name, and so
/// the stores into its owners no annotation.
static void linkByOffsets(const ModuleContext &module, llvm::Module &ir,
                          llvm::MDNode *link) {
  const auto owners = ownersOf(module);
  if (owners.empty())
    return;
  const llvm::DataLayout &layout = ir.getDataLayout();
  for (llvm::Function &function : ir)
    for (llvm::Instruction &instruction : llvm::instructions(function)) {
      auto *store = llvm::dyn_cast<llvm::StoreInst>(&instruction);
      if (store == nullptr ||
          !store->getValueOperand()->getType()->isPointerTy() ||
          hasFact(*store, LinkFact))
        continue;
      llvm::APInt offset(64, 0);
      const auto *local = llvm::dyn_cast<llvm::AllocaInst>(
          store->getPointerOperand()->stripAndAccumulateConstantOffsets(
              layout, offset, /*AllowNonInbounds=*/false));
      const auto *places =
          local == nullptr ? nullptr : ownersIn(owners, *local);
      if (places != nullptr &&
          llvm::is_contained(*places, offset.getZExtValue()))
        addScope(*store, link);
    }
}

namespace {

/// One scalar of a struct, and where it is.
struct Leaf {
  std::uint64_t offset = 0;
  llvm::Type *type = nullptr;
};

} // namespace

/// The scalars of `type`, which is `offset` bytes into a struct; false when
/// they are too many to copy one by one, or are not known (a union).
static bool leavesOf(llvm::Type *type, std::uint64_t offset,
                     const llvm::DataLayout &layout,
                     llvm::SmallVectorImpl<Leaf> &leaves) {
  constexpr std::size_t MaxLeaves = 8;
  if (auto *record = llvm::dyn_cast<llvm::StructType>(type)) {
    if (record->hasName() && record->getName().starts_with("union."))
      return false;
    const llvm::StructLayout *places = layout.getStructLayout(record);
    for (unsigned i = 0; i < record->getNumElements(); ++i)
      if (!leavesOf(record->getElementType(i),
                    offset + places->getElementOffset(i), layout, leaves))
        return false;
    return true;
  }
  if (!type->isSingleValueType() || leaves.size() == MaxLeaves)
    return false;
  leaves.push_back({.offset = offset, .type = type});
  return true;
}

void splitCopies(ModuleContext &module, llvm::Module &ir) {
  const auto owners = ownersOf(module);
  if (owners.empty())
    return;
  const llvm::DataLayout &layout = ir.getDataLayout();
  llvm::MDBuilder scopes(module.context);
  llvm::MDNode *link = llvm::MDNode::get(
      module.context,
      scopes.createAnonymousAliasScope(
          scopes.createAnonymousAliasScopeDomain(ScopeDomain), LinkFact));
  // (A safe function's copies are moves, RFC 0051.)
  std::vector<llvm::MemTransferInst *> copies;
  for (llvm::Function &function : ir)
    if (!skips(function))
      for (llvm::Instruction &instruction : llvm::instructions(function))
        if (auto *copy = llvm::dyn_cast<llvm::MemTransferInst>(&instruction);
            copy != nullptr && !copy->isVolatile())
          copies.push_back(copy);
  for (llvm::MemTransferInst *copy : copies) {
    const auto *from = llvm::dyn_cast<llvm::AllocaInst>(copy->getRawSource());
    const auto *size = llvm::dyn_cast<llvm::ConstantInt>(copy->getLength());
    if (from == nullptr || size == nullptr ||
        llvm::isa<llvm::AllocaInst>(copy->getRawDest()))
      continue;
    const auto *places = ownersIn(owners, *from);
    llvm::SmallVector<Leaf, 8> leaves;
    if (places == nullptr ||
        layout.getTypeAllocSize(from->getAllocatedType()) !=
            size->getZExtValue() ||
        !leavesOf(from->getAllocatedType(), 0, layout, leaves))
      continue;
    llvm::IRBuilder<> builder(copy);
    llvm::AAMDNodes tags = copy->getAAMetadata();
    const auto at = [&](llvm::Value *base, std::uint64_t offset) {
      return offset == 0 ? base
                         : builder.CreateConstInBoundsGEP1_64(
                               builder.getInt8Ty(), base, offset);
    };
    llvm::SmallVector<llvm::Value *, 8> values;
    for (const Leaf &leaf : leaves)
      values.push_back(builder.CreateAlignedLoad(
          leaf.type, at(copy->getRawSource(), leaf.offset),
          llvm::commonAlignment(copy->getSourceAlign().valueOrOne(),
                                leaf.offset)));
    for (const auto &[leaf, value] : llvm::zip_equal(leaves, values)) {
      llvm::StoreInst *store = builder.CreateAlignedStore(
          value, at(copy->getRawDest(), leaf.offset),
          llvm::commonAlignment(copy->getDestAlign().valueOrOne(),
                                leaf.offset));
      store->setAAMetadata(
          tags.adjustForAccess(leaf.offset, leaf.type, layout));
      if (leaf.type->isPointerTy() && llvm::is_contained(*places, leaf.offset))
        addScope(*store, link);
    }
    copy->eraseFromParent();
  }
}

namespace {

/// A call of a function of the library's table that WeaveC did not compile,
/// or of the runtime's checked wrapper of one.
struct ForeignRow {
  std::optional<core::LibraryMatch> match;
  /// The function's own arguments: a wrapper takes the site after them.
  unsigned arguments = 0;

  ForeignRow(const ModuleContext &module, const llvm::CallBase &call) {
    const llvm::Function *callee = call.getCalledFunction();
    if (callee == nullptr || !callee->isDeclaration() || callee->isIntrinsic())
      return;
    llvm::StringRef name = libraryName(callee->getName());
    arguments = call.arg_size();
    bool wrapped = false;
    if (ModuleContext::isRuntimeName(name)) {
      // (A wrapper of a row that is not variadic takes the site last.)
      if (!name.consume_front("__weavec_rt_") || arguments == 0)
        return;
      wrapped = true;
      --arguments;
    }
    match = libraryRow(module, name, arguments);
    if (!match)
      return;
    const core::LibraryEntry *entry = match->entry;
    if (entry == nullptr || (wrapped && (entry->variadic || !entry->wrapper ||
                                         entry->wrapper->name != name)))
      match.reset();
  }

  /// What the table says of argument `index`, if anything.
  [[nodiscard]] const core::LibraryParam *parameter(unsigned index) const {
    const int row = match && index < arguments ? match->rowArgument(index) : -1;
    return row >= 0 &&
                   static_cast<std::size_t>(row) < match->entry->params.size()
               ? &match->entry->params[static_cast<std::size_t>(row)]
               : nullptr;
  }

  /// Whether the call writes a pointer-sized word through argument `index`.
  [[nodiscard]] bool writesWord(unsigned index) const {
    const core::LibraryParam *param = parameter(index);
    return param != nullptr &&
           param->type == core::LibraryParam::Type::Pointer &&
           (param->access == core::LibraryParam::Access::Write ||
            param->access == core::LibraryParam::Access::ReadWrite) &&
           param->bytes &&
           param->bytes->kind == core::LibTerm::Kind::Constant &&
           param->bytes->value == 8;
  }
};

/// A local of the function whose address is used only to load and store
/// its own bytes: a pointer in it is a value of the function, not yet in
/// memory (§1). (So is one that a library function stores a pointer in, and
/// keeps no address of: `strtol(text, &end, 10)`, amendment 28.)
class PrivateLocals {
public:
  PrivateLocals(const ModuleContext &module, llvm::Function &function) {
    for (llvm::Instruction &instruction : llvm::instructions(function))
      if (auto *alloca = llvm::dyn_cast<llvm::AllocaInst>(&instruction);
          alloca != nullptr && keepsToItself(module, alloca))
        locals.insert(alloca);
  }
  [[nodiscard]] bool contains(const llvm::Value *value) const {
    return locals.contains(value);
  }
  /// Whether every object `address` may name is a private local.
  [[nodiscard]] bool only(const llvm::Value *address) const {
    llvm::SmallVector<const llvm::Value *, 4> objects;
    llvm::getUnderlyingObjects(address, objects, nullptr, 0);
    return !objects.empty() &&
           llvm::all_of(objects, [&](const llvm::Value *object) {
             return locals.contains(object);
           });
  }

private:
  llvm::SmallPtrSet<const llvm::Value *, 16> locals;

  static bool keepsToItself(const ModuleContext &module,
                            llvm::AllocaInst *alloca) {
    llvm::SmallVector<llvm::Value *, 8> work{alloca};
    llvm::SmallPtrSet<llvm::Value *, 8> seen;
    while (!work.empty()) {
      llvm::Value *at = work.pop_back_val();
      if (!seen.insert(at).second)
        continue;
      for (const llvm::Use &use : at->uses()) {
        llvm::User *user = use.getUser();
        if (llvm::isa<llvm::LoadInst>(user))
          continue;
        if (auto *store = llvm::dyn_cast<llvm::StoreInst>(user)) {
          if (store->getPointerOperand() != at ||
              store->getValueOperand() == at)
            return false;
          continue;
        }
        if (llvm::isa<llvm::GetElementPtrInst>(user)) {
          work.push_back(user);
          continue;
        }
        if (auto *intrinsic = llvm::dyn_cast<llvm::IntrinsicInst>(user)) {
          if (intrinsic->isLifetimeStartOrEnd() ||
              llvm::isa<llvm::DbgInfoIntrinsic>(intrinsic) ||
              intrinsic->isDroppable())
            continue;
          // Its own bytes set, or filled from elsewhere (the bytes are
          // judged again where they are stored on).
          if (llvm::isa<llvm::MemSetInst>(intrinsic) ||
              (llvm::isa<llvm::MemTransferInst>(intrinsic) &&
               use.getOperandNo() == 0))
            continue;
        } else if (const auto *call = llvm::dyn_cast<llvm::CallBase>(user);
                   call != nullptr && call->isArgOperand(&use) &&
                   ForeignRow(module, *call)
                       .writesWord(call->getArgOperandNo(&use))) {
          continue;
        }
        return false;
      }
    }
    return true;
  }
};

} // namespace

/// What a mark writes is the map of marks, which no guard reads: a guard of
/// the same address still moves out of a loop that stores pointers. (Guards
/// read the inaccessible memory; this is another part of what the program
/// cannot name.)
static llvm::MemoryEffects markEffects() {
  return {llvm::IRMemLocation::TargetMem0, llvm::ModRefInfo::Mod};
}

/// The marker `name`, which expandMarks makes inline.
static llvm::FunctionCallee markFunction(llvm::Module &ir,
                                         llvm::StringRef name) {
  llvm::LLVMContext &context = ir.getContext();
  llvm::FunctionCallee callee = ir.getOrInsertFunction(
      name, llvm::FunctionType::get(llvm::Type::getVoidTy(context),
                                    {llvm::Type::getInt64Ty(context)},
                                    /*isVarArg=*/false));
  if (auto *function = llvm::dyn_cast<llvm::Function>(callee.getCallee())) {
    function->setDoesNotThrow();
    function->setDoesNotFreeMemory();
    function->setWillReturn();
    function->setNoSync();
    function->setMemoryEffects(markEffects());
    function->addFnAttr(llvm::Attribute::NoMerge);
  }
  return callee;
}

/// `__weavec.mark.early(ptr)`: a mark made before inlining (amendment 20).
/// Unlike the mark's own call it takes the pointer, which it does not
/// capture.
static llvm::FunctionCallee earlyMarkFunction(llvm::Module &ir) {
  llvm::LLVMContext &context = ir.getContext();
  llvm::FunctionCallee callee = ir.getOrInsertFunction(
      EarlyMarkName,
      llvm::FunctionType::get(llvm::Type::getVoidTy(context),
                              {llvm::PointerType::getUnqual(context)},
                              /*isVarArg=*/false));
  if (auto *function = llvm::dyn_cast<llvm::Function>(callee.getCallee())) {
    function->setDoesNotThrow();
    function->setDoesNotFreeMemory();
    function->setWillReturn();
    function->setNoSync();
    function->setMemoryEffects(markEffects());
    function->addFnAttr(llvm::Attribute::NoMerge);
    function->addFnAttr("call-inline-cost", "0");
    function->addParamAttr(0, llvm::Attribute::getWithCaptureInfo(
                                  context, llvm::CaptureInfo::none()));
  }
  return callee;
}

void markEarly(llvm::Instruction &before, llvm::Value *pointer) {
  llvm::IRBuilder<> builder(&before);
  builder.CreateCall(earlyMarkFunction(*before.getModule()), {pointer});
}

/// Amendment 20: the locals the checker says hold pointers in a class of the
/// library stay locals (`HolderAnnotation`).
static void keepHolders(llvm::Module &ir) {
  std::vector<llvm::IntrinsicInst *> marks;
  for (llvm::Function &function : ir)
    for (llvm::Instruction &instruction : llvm::instructions(function))
      if (auto *call = llvm::dyn_cast<llvm::IntrinsicInst>(&instruction);
          call != nullptr &&
          call->getIntrinsicID() == llvm::Intrinsic::var_annotation &&
          annotationText(*call) == HolderAnnotation)
        marks.push_back(call);
  if (marks.empty())
    return;
  llvm::FunctionCallee keep = ir.getOrInsertFunction(
      HolderName,
      llvm::FunctionType::get(llvm::Type::getVoidTy(ir.getContext()),
                              {llvm::PointerType::getUnqual(ir.getContext())},
                              /*isVarArg=*/false));
  if (auto *function = llvm::dyn_cast<llvm::Function>(keep.getCallee())) {
    function->setDoesNotThrow();
    function->setDoesNotFreeMemory();
    function->setWillReturn();
    function->setMemoryEffects(llvm::MemoryEffects::inaccessibleMemOnly());
    function->addFnAttr("call-inline-cost", "0");
  }
  for (llvm::IntrinsicInst *call : marks) {
    llvm::IRBuilder<> builder(call);
    builder.CreateCall(keep, {call->getArgOperand(0)});
    call->eraseFromParent();
  }
}

static bool isEarlyMark(const llvm::CallBase &call) {
  const llvm::Function *callee = call.getCalledFunction();
  return callee != nullptr && callee->getName() == EarlyMarkName;
}

/// Whether a library function was given `address`: a parameter, a reference
/// it loads, or what a function that returns one of those does (the
/// element of a `std::tuple<T &>`; a `std::unique_ptr`'s `_M_ptr()` returns
/// a place in its object).
static bool givenAddress(const llvm::Value *address, unsigned depth) {
  if (llvm::isa<llvm::Argument, llvm::LoadInst>(address))
    return true;
  const auto *call = llvm::dyn_cast<llvm::CallBase>(address);
  const llvm::Function *callee =
      call != nullptr ? call->getCalledFunction() : nullptr;
  if (callee == nullptr || callee->isDeclaration() || depth > 8)
    return false;
  return llvm::any_of(*callee, [&](const llvm::BasicBlock &block) {
    const auto *result =
        llvm::dyn_cast<llvm::ReturnInst>(block.getTerminator());
    const llvm::Value *value =
        result != nullptr ? result->getReturnValue() : nullptr;
    if (value == nullptr ||
        (llvm::isa<llvm::LoadInst>(value) && parameterOf(value) != nullptr))
      return false;
    return givenAddress(value, depth + 1);
  });
}

/// Amendment 20: whether a store into `address`, judged at the end, may be
/// judged as one into a value of the function where the source stored into
/// an object: the address of another function's object, which that function
/// may turn out to keep to itself once this one is inlined, or a structure
/// or an array of this one. A local pointer is no object: what it holds is
/// a borrow, which the rules follow.
static bool mayBecomePrivate(const llvm::Value *address,
                             const PrivateLocals &locals, bool cxx) {
  llvm::SmallVector<const llvm::Value *, 4> objects;
  llvm::getUnderlyingObjects(address, objects, nullptr, 0);
  return llvm::any_of(objects, [&](const llvm::Value *object) {
    if (llvm::isa<llvm::GlobalValue>(object))
      return false;
    const auto *local = llvm::dyn_cast<llvm::AllocaInst>(object);
    if (local == nullptr)
      return true;
    // (Safe C++ follows the members of a local it sees used as itself
    // alone; Safe C takes each as a reference.)
    return !local->getAllocatedType()->isSingleValueType() &&
           !(cxx && locals.contains(local));
  });
}

/// Amendment 26: whether `store`, of a function as Clang makes it, puts into
/// a structure of the function's own what it was given for one, or what a call
/// of a function that WeaveC compiled returned, whole or a part at a time: a
/// scalar parameter goes to a variable of its own, and a call's scalar result
/// is no structure.
static bool isPassed(const ModuleContext &module, const llvm::StoreInst &store,
                     bool safe) {
  const auto *local = llvm::dyn_cast<llvm::AllocaInst>(
      llvm::getUnderlyingObject(store.getPointerOperand(), 0));
  if (local == nullptr || !local->getAllocatedType()->isStructTy())
    return false;
  const llvm::Value *value = store.getValueOperand();
  // (Arm passes a structure of two words as an array of integers.)
  if (llvm::isa<llvm::Argument>(value))
    return value->getType()->isPointerTy() || value->getType()->isArrayTy();
  if (const auto *part = llvm::dyn_cast<llvm::ExtractValueInst>(value))
    value = part->getAggregateOperand();
  const auto *call = value->getType()->isAggregateType()
                         ? llvm::dyn_cast<llvm::CallBase>(value)
                         : nullptr;
  const llvm::Function *callee =
      call == nullptr ? nullptr : call->getCalledFunction();
  if (callee == nullptr || callee->isIntrinsic())
    return false;
  // (One of another file has no contract, or a link needs its definition from a
  // unit that WeaveC compiled: RFC 0057.)
  return callee->isDeclaration()
             ? safe && !libraryRow(module, libraryName(callee->getName()),
                                   call->arg_size())
             : !skips(*callee);
}

/// Amendment 20: the mark of each pointer the program stores into an object
/// is recorded before inlining, beside the store. The store itself is
/// marked at the end, when it still writes memory; when the optimizer has
/// made the object a value of one function (a local with a member function
/// that keeps a pointer in it), there is no store, but the program still
/// loads the member after the block is released.
static void markEarly(ModuleContext &module, llvm::Function &function,
                      bool library, llvm::MDNode *passed) {
  std::optional<PrivateLocals> locals;
  std::vector<llvm::StoreInst *> stores;
  for (llvm::Instruction &instruction : llvm::instructions(function)) {
    auto *store = llvm::dyn_cast<llvm::StoreInst>(&instruction);
    if (store == nullptr || hasFact(*store, LinkFact) ||
        hasFact(*store, OwnFact))
      continue;
    if (passed != nullptr && !library &&
        isPassed(module, *store,
                 module.options.safe->find(function.getName()) != nullptr)) {
      addScope(*store, passed);
      continue;
    }
    const llvm::Value *value = store->getValueOperand();
    const llvm::Type *type = value->getType();
    if (!type->isPointerTy() &&
        !(type->isStructTy() && llvm::isa<llvm::CallBase>(value)))
      continue;
    // (Null and the addresses of globals and locals have no mark.)
    if (type->isPointerTy() && llvm::isa<llvm::Constant, llvm::AllocaInst>(
                                   llvm::getUnderlyingObject(value, 0)))
      continue;
    // Of the library's own stores, those into an object it was given the
    // address of (`std::exchange(cache.last, p)`); the ones into its own
    // structures are its owners' links and its iterators and views, which
    // the rules follow.
    if (library &&
        (!type->isPointerTy() ||
         memberOfClass(store->getMetadata(llvm::LLVMContext::MD_tbaa)) ||
         !givenAddress(store->getPointerOperand(), 0)))
      continue;
    // What a function of the library returned in registers, put into the
    // local it returns to (Clang's store of it has no access tag): an
    // iterator (`begin()` of a range-based `for`) or a view, which the rules
    // follow.
    // (Arm's calling convention returns a class of one pointer as an integer.)
    const auto *coerced = llvm::dyn_cast<llvm::IntToPtrInst>(value);
    if (const auto *made = llvm::dyn_cast<llvm::CallBase>(
            coerced != nullptr ? coerced->getOperand(0) : value);
        made != nullptr && made->getCalledFunction() != nullptr &&
        store->getMetadata(llvm::LLVMContext::MD_tbaa) == nullptr &&
        llvm::isa<llvm::AllocaInst>(
            llvm::getUnderlyingObject(store->getPointerOperand(), 0))) {
      const FastCode code = fastCodeOf(module, *made->getCalledFunction());
      if (code == FastCode::Library || code == FastCode::Trusted)
        continue;
    }
    if (!locals)
      locals.emplace(module, function);
    if (mayBecomePrivate(store->getPointerOperand(), *locals,
                         module.options.safe != nullptr &&
                             module.options.safe->cxx))
      stores.push_back(store);
  }
  if (stores.empty())
    return;
  llvm::FunctionCallee early = earlyMarkFunction(module.module);
  for (llvm::StoreInst *store : stores) {
    llvm::IRBuilder<> builder(store);
    builder.SetCurrentDebugLocation(store->getDebugLoc());
    llvm::Value *value = store->getValueOperand();
    llvm::SmallVector<llvm::Value *, 2> pointers;
    if (value->getType()->isPointerTy()) {
      pointers.push_back(value);
    } else {
      const auto *record = llvm::cast<llvm::StructType>(value->getType());
      for (unsigned index = 0; index < record->getNumElements(); ++index)
        if (record->getElementType(index)->isPointerTy())
          pointers.push_back(builder.CreateExtractValue(value, index));
    }
    for (llvm::Value *pointer : pointers) {
      llvm::CallInst *call = builder.CreateCall(early, {pointer});
      if (llvm::MDNode *member = store->getMetadata(MemberKind))
        call->setMetadata(MemberKind, member);
    }
  }
}

void recordReferences(ModuleContext &module, llvm::Module &ir) {
  llvm::LLVMContext &context = module.context;
  llvm::MDBuilder builder(context);
  llvm::MDNode *domain = builder.createAnonymousAliasScopeDomain(ScopeDomain);
  const auto fact = [&](llvm::StringRef name) {
    return llvm::MDNode::get(context,
                             builder.createAnonymousAliasScope(domain, name));
  };
  llvm::MDNode *link = fact(LinkFact);
  llvm::MDNode *own = fact(OwnFact);
  llvm::MDNode *copied = fact(CopiedFact);
  // §4.1, §4.4: the members, by the checker's annotations.
  std::vector<llvm::IntrinsicInst *> links;
  for (llvm::Function &function : ir)
    for (llvm::Instruction &instruction : llvm::instructions(function)) {
      auto *call = llvm::dyn_cast<llvm::IntrinsicInst>(&instruction);
      if (call == nullptr ||
          call->getIntrinsicID() != llvm::Intrinsic::ptr_annotation)
        continue;
      const llvm::StringRef text = annotationText(*call);
      if (text == LinkAnnotation) {
        recordUses(call, /*elements=*/false, link, link, nullptr);
        links.push_back(call);
        continue;
      }
      if (text != FieldAnnotation)
        continue;
      const std::optional<std::uint64_t> flags = fieldFlags(*call);
      if (!flags)
        continue;
      // A member that is not an owner holds a reference (or, in a local
      // struct, a borrow: a load of a local is no exemption at the end).
      const bool owner = (*flags & FieldBounds::Owner) != 0;
      recordUses(call, (*flags & FieldBounds::Array) != 0,
                 owner ? link : nullptr, owner ? link : copied,
                 (*flags & FieldBounds::ElementOwner) != 0 ? link : nullptr);
      if (!owner)
        nameStores(*call);
    }
  if (fastCxxUnit(module))
    recordAccessors(module, links, link);
  for (llvm::IntrinsicInst *call : links) {
    call->replaceAllUsesWith(call->getArgOperand(0));
    call->eraseFromParent();
  }
  // Amendment 23: the stores into owners that no member names.
  for (llvm::Function &function : ir)
    for (llvm::Instruction &instruction : llvm::instructions(function))
      if (instruction.getMetadata(GivenMetadata) != nullptr) {
        instruction.setMetadata(GivenMetadata, nullptr);
        if (!hasFact(instruction, LinkFact))
          addScope(instruction, link);
      }
  linkByTags(ir, link);
  linkByOffsets(module, ir, link);
  keepHolders(ir);
  llvm::MDNode *passed =
      module.options.safe != nullptr ? fact(PassedFact) : nullptr;
  // (RFC 0043 amendment 216: a reference that no store marks.)
  if (module.options.safe != nullptr)
    for (llvm::Function &function : ir)
      if (!function.isDeclaration() &&
          function.getReturnType()->isPointerTy() &&
          module.options.safe->marksResult.contains(function.getName()))
        for (llvm::BasicBlock &block : function)
          if (auto *leave =
                  llvm::dyn_cast<llvm::ReturnInst>(block.getTerminator()))
            markEarly(*leave, leave->getReturnValue());
  for (llvm::Function &function : ir)
    if (!skips(function)) {
      const FastCode code = fastCodeOf(module, function);
      markEarly(module, function,
                code == FastCode::Library || code == FastCode::Trusted, passed);
    }
  // §4.2, §4.3: the standard library's code in a fast C++ unit.
  if (!fastCxxUnit(module))
    return;
  // Amendment 15: the program's own loads and stores, which no exemption
  // of the library's covers once the inliner puts them in a library
  // function's copy (a lambda an algorithm calls).
  llvm::MDNode *program = fact(ProgramFact);
  // Amendment 19: on the accesses with no fact that exempts.
  llvm::MDNode *other = fact(OtherFact);
  llvm::MDNode *owner = fact(OwnerFact);
  for (llvm::Function &function : ir) {
    if (skips(function))
      continue;
    const FastCode code = fastCodeOf(module, function);
    if (code == FastCode::Library || code == FastCode::Trusted)
      continue;
    for (llvm::Instruction &instruction : llvm::instructions(function))
      if (llvm::isa<llvm::LoadInst, llvm::StoreInst, llvm::MemTransferInst>(
              instruction)) {
        addScope(instruction, program);
        if (!hasFact(instruction, LinkFact) &&
            !hasFact(instruction, CopiedFact) &&
            !hasFact(instruction, PassedFact))
          addScope(instruction, other);
      } else if (const auto *call =
                     llvm::dyn_cast<llvm::CallInst>(&instruction);
                 call != nullptr && isEarlyMark(*call)) {
        addScope(instruction, program);
      }
  }
  // The function a load, a store, a memory transfer or an allocation was
  // written in is a scope (amendment 2): two copies of one function are two
  // scopes once it is inlined.
  for (llvm::Function &function : ir) {
    if (skips(function))
      continue;
    const FastCode code = fastCodeOf(module, function);
    if (code != FastCode::Library && code != FastCode::Trusted)
      continue;
    llvm::MDNode *scope = llvm::MDNode::get(
        context, builder.createAnonymousAliasScope(domain, function.getName()));
    function.setMetadata(ScopeKind, scope);
    if (llvm::DISubprogram *subprogram = function.getSubprogram())
      ir.getOrInsertNamedMetadata(LibraryFunctions)->addOperand(subprogram);
    // The function's object, and the parameters that point to an object
    // of the library (amendment 3): what it stores of them is its own.
    llvm::SmallPtrSet<const llvm::Argument *, 4> objects;
    if (const llvm::Argument *object = objectOf(function))
      objects.insert(object);
    std::vector<llvm::IntrinsicInst *> marks;
    for (llvm::Instruction &instruction : llvm::instructions(function))
      if (auto *call = llvm::dyn_cast<llvm::IntrinsicInst>(&instruction);
          call != nullptr &&
          call->getIntrinsicID() == llvm::Intrinsic::var_annotation &&
          annotationText(*call) == OwnerMadeAnnotation) {
        marks.push_back(call);
        function.setMetadata(OwnerKind, owner);
      } else if (call != nullptr &&
                 call->getIntrinsicID() == llvm::Intrinsic::var_annotation &&
                 annotationText(*call) == LibraryObjectAnnotation) {
        marks.push_back(call);
        if (const llvm::Argument *parameter =
                spilled(call->getArgOperand(0)->stripPointerCasts()))
          objects.insert(parameter);
      }
    for (llvm::IntrinsicInst *call : marks)
      call->eraseFromParent();
    // (For the marks: the parameters, by number.)
    llvm::SmallVector<llvm::Metadata *, 4> numbers;
    for (const llvm::Argument *each : objects)
      numbers.push_back(llvm::ConstantAsMetadata::get(
          llvm::ConstantInt::get(module.i64, each->getArgNo())));
    function.setMetadata(ObjectsKind, llvm::MDNode::get(context, numbers));
    const llvm::Argument *result =
        !function.arg_empty() && function.getArg(0)->hasStructRetAttr()
            ? function.getArg(0)
            : nullptr;
    for (llvm::Instruction &instruction : llvm::instructions(function)) {
      if (llvm::isa<llvm::AllocaInst>(instruction)) {
        instruction.setMetadata(LibraryLocalKind,
                                llvm::MDNode::get(context, {}));
        continue;
      }
      if (auto *load = llvm::dyn_cast<llvm::LoadInst>(&instruction)) {
        if (!hasFact(*load, CopiedFact)) {
          addScope(*load, scope);
          if (!hasFact(*load, LinkFact))
            addScope(*load, other);
        }
        continue;
      }
      if (auto *transfer =
              llvm::dyn_cast<llvm::MemTransferInst>(&instruction)) {
        if (!writesResult(transfer->getRawDest(), result)) {
          addScope(*transfer, scope);
          addScope(*transfer, other);
        }
        continue;
      }
      if (auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction)) {
        // (Amendment 28: what a function with no result does for this one, too.
        // The optimizer may make one store of theirs and this one's.)
        if (!llvm::isa<llvm::IntrinsicInst>(call))
          addScope(*call, scope);
        continue;
      }
      auto *store = llvm::dyn_cast<llvm::StoreInst>(&instruction);
      if (store == nullptr || hasFact(*store, LinkFact))
        continue;
      if (!store->getValueOperand()->getType()->isPointerTy()) {
        // (A word that may carry a pointer, §3.2.)
        if (!writesResult(store->getPointerOperand(), result)) {
          addScope(*store, scope);
          addScope(*store, other);
        }
        continue;
      }
      // (A spill of the parameter itself is the function's own local.)
      if (!llvm::isa<llvm::Argument>(store->getValueOperand()) &&
          objects.contains(parameterOf(store->getValueOperand()))) {
        addScope(*store, own);
      } else if (!writesResult(store->getPointerOperand(), result)) {
        addScope(*store, scope);
        addScope(*store, other);
      }
    }
  }
}

/*===-- The marks (§3)
 * ------------------------------------------------------===*/

namespace {

class Marks {
public:
  Marks(ModuleContext &module, llvm::Function &function,
        llvm::AAResults *aliases)
      : module(module), function(function), aliases(aliases),
        locals(module, function) {
    if (const llvm::MDNode *numbers = function.getMetadata(ObjectsKind))
      for (const llvm::MDOperand &each : numbers->operands())
        if (const auto *number =
                llvm::mdconst::dyn_extract_or_null<llvm::ConstantInt>(each);
            number != nullptr && number->getZExtValue() < function.arg_size())
          ownObjects.insert(
              function.getArg(static_cast<unsigned>(number->getZExtValue())));
  }

  void run() {
    early();
    std::vector<llvm::Instruction *> work;
    for (llvm::Instruction &instruction : llvm::instructions(function))
      if (llvm::isa<llvm::StoreInst, llvm::AtomicRMWInst,
                    llvm::AtomicCmpXchgInst, llvm::CallBase>(instruction))
        work.push_back(&instruction);
    for (llvm::Instruction *instruction : work)
      visit(*instruction);
  }

  unsigned made = 0;

private:
  ModuleContext &module;
  llvm::Function &function;
  /// (None at -O0.)
  llvm::AAResults *aliases;
  PrivateLocals locals;
  llvm::DenseMap<const llvm::Value *, bool> carried;
  /// The library function's object and the parameters that point to an
  /// object of the library.
  llvm::SmallPtrSet<const llvm::Argument *, 4> ownObjects;
  /// What the library functions of the unit are to a location, once asked.
  std::optional<llvm::SmallPtrSet<const llvm::MDNode *, 32>> library;

  [[nodiscard]] bool isLibrary(const llvm::DISubprogram *written) {
    if (!library) {
      library.emplace();
      if (const llvm::NamedMDNode *functions =
              function.getParent()->getNamedMetadata(LibraryFunctions))
        library->insert_range(functions->operands());
    }
    return library->contains(written);
  }

  [[nodiscard]] EnforcementLedger *ledger() const {
    return module.options.ledger.get();
  }

  /// Amendment 20: the marks recorded before inlining, each made unless the
  /// store it was recorded for is still there, and marked as any other.
  void early() {
    std::vector<llvm::CallInst *> calls;
    for (llvm::Instruction &instruction : llvm::instructions(function))
      if (auto *call = llvm::dyn_cast<llvm::CallInst>(&instruction);
          call != nullptr && isEarlyMark(*call))
        calls.push_back(call);
    for (llvm::CallInst *call : calls) {
      llvm::Value *value = call->getArgOperand(0);
      llvm::SmallPtrSet<const llvm::Value *, 8> seen;
      if (!plain(value) && !stored(*call, *value) &&
          exemption(value, call, seen, nullptr) == Exemption::None)
        mark(*call, value);
      call->eraseFromParent();
    }
  }

  /// Whether `value` is stored into memory after `call`, on every path but
  /// those on which a check of the store stops the program.
  [[nodiscard]] bool stored(const llvm::CallInst &call,
                            const llvm::Value &value) const {
    constexpr unsigned Checks = 8;
    const llvm::Instruction *next = call.getNextNode();
    for (unsigned passed = 0; next != nullptr;) {
      if (const auto *store = llvm::dyn_cast<llvm::StoreInst>(next);
          store != nullptr && store->getValueOperand() == &value &&
          !locals.only(store->getPointerOperand()) && !storesLink(*store))
        return true;
      if (!next->isTerminator()) {
        next = next->getNextNode();
        continue;
      }
      const llvm::BasicBlock *only = nullptr;
      for (const llvm::BasicBlock *after : llvm::successors(next)) {
        if (llvm::isa<llvm::UnreachableInst>(after->getTerminator()))
          continue;
        if (only != nullptr)
          return false;
        only = after;
      }
      if (only == nullptr || ++passed > Checks)
        return false;
      next = &only->front();
    }
    return false;
  }

  void visit(llvm::Instruction &instruction) {
    if (auto *store = llvm::dyn_cast<llvm::StoreInst>(&instruction)) {
      if (locals.only(store->getPointerOperand()))
        return;
      llvm::Value *value = store->getValueOperand();
      if (!holdsPointer(value->getType()) && !carriesPointer(value))
        return;
      if (storesPassed(*store)) {
        if (ledger() != nullptr)
          ++ledger()->copiedStores;
        return;
      }
      if (storesLink(*store)) {
        if (ledger() != nullptr)
          ++(hasFact(*store, OwnFact) ? ledger()->ownStores
                                      : ledger()->linkStores);
        if (module.verify() && module.options.safe != nullptr &&
            !module.options.safe->cxx && value->getType()->isPointerTy() &&
            !llvm::isa<llvm::Constant>(value)) {
          llvm::IRBuilder<> builder(store);
          builder.CreateCall(markFunction(module.module, LinkMarkName),
                             {builder.CreatePtrToInt(value, module.i64)});
        }
        return;
      }
      markValue(*store, value, store);
      return;
    }
    if (auto *exchange = llvm::dyn_cast<llvm::AtomicRMWInst>(&instruction)) {
      if (exchange->getOperation() == llvm::AtomicRMWInst::Xchg &&
          !locals.only(exchange->getPointerOperand()))
        markValue(*exchange, exchange->getValOperand(), nullptr);
      return;
    }
    if (auto *swap = llvm::dyn_cast<llvm::AtomicCmpXchgInst>(&instruction)) {
      if (!locals.only(swap->getPointerOperand()))
        markValue(*swap, swap->getNewValOperand(), nullptr);
      return;
    }
    auto *call = llvm::cast<llvm::CallBase>(&instruction);
    if (const auto *intrinsic = llvm::dyn_cast<llvm::IntrinsicInst>(call)) {
      // A masked store or scatter of pointers: every lane.
      if (intrinsic->getIntrinsicID() == llvm::Intrinsic::masked_store ||
          intrinsic->getIntrinsicID() == llvm::Intrinsic::masked_scatter)
        markValue(*call, call->getArgOperand(0), nullptr);
      return;
    }
    foreignCall(*call);
  }

  /// RFC 0048 amendment 25: a function of the C++ library that the table says
  /// keeps what it is given (`std::basic_ios::rdbuf`).
  bool standardKeeps(llvm::StringRef name) {
    if (!name.starts_with("_ZNSt"))
      return false;
    const auto [found, inserted] = standard.try_emplace(name, false);
    if (inserted)
      found->second = tableKeeps(name.str());
    return found->second;
  }
  llvm::StringMap<bool> standard;

  static bool tableKeeps(const std::string &name) {
    llvm::ItaniumPartialDemangler demangled;
    // (True is an error. What it made refers to the text of `name`.)
    if (demangled.partialDemangle(name.c_str()) || !demangled.isFunction())
      return false;
    const auto text = [](char *made) {
      std::string found = made == nullptr ? "" : made;
      std::free(made); // NOLINT(cppcoreguidelines-no-malloc)
      return found;
    };
    std::string plainName;
    unsigned nested = 0;
    for (const char each :
         text(demangled.getFunctionDeclContextName(nullptr, nullptr)) +
             "::" + text(demangled.getFunctionBaseName(nullptr, nullptr))) {
      if (each == '<')
        ++nested;
      else if (each == '>')
        --nested;
      else if (nested == 0)
        plainName += each;
    }
    return core::LibrarySpec::shipped().functionIs(plainName, "keeps");
  }

  /// §3.3: a pointer handed to code WeaveC did not compile for a parameter
  /// its row or contract says is kept. Amendment 13: and every pointer
  /// argument of a call that may keep one where no store of the program's
  /// is seen: a row that writes a pointer-sized word through an argument (an
  /// end, a save pointer: `strtol`, `strtok_r`) or keeps state of its own
  /// (`unshared`: `strtok`). Amendment 19: and the arguments a thread start
  /// (`spawns`) does not access itself: what it gives the thread it starts.
  /// A library function the runtime's checked wrapper replaced is its row's.
  void foreignCall(llvm::CallBase &call) {
    const llvm::Function *callee = call.getCalledFunction();
    if (callee == nullptr || !callee->isDeclaration())
      return;
    if (standardKeeps(libraryName(callee->getName()))) {
      for (llvm::Value *argument : call.args())
        if (argument->getType()->isPointerTy() && !plain(argument))
          mark(call, argument);
      return;
    }
    const ForeignRow row(module, call);
    if (!row.match)
      return;
    const core::LibraryEntry &entry = *row.match->entry;
    // (What is written into a local of the function's own is a value.)
    bool keepsAny = entry.unshared;
    for (unsigned index = 0; index < row.arguments && !keepsAny; ++index)
      keepsAny =
          row.writesWord(index) &&
          !llvm::isa<llvm::ConstantPointerNull>(call.getArgOperand(index)) &&
          !locals.only(call.getArgOperand(index));
    for (unsigned index = 0; index < row.arguments; ++index) {
      const core::LibraryParam *param = row.parameter(index);
      if (param == nullptr)
        continue;
      const bool given = entry.spawns &&
                         param->type == core::LibraryParam::Type::Pointer &&
                         param->access == core::LibraryParam::Access::None;
      if (!param->kept && !given &&
          (!keepsAny || param->handle || row.writesWord(index)))
        continue;
      llvm::Value *argument = call.getArgOperand(index);
      if (argument->getType()->isPointerTy() && !plain(argument))
        mark(call, argument);
    }
  }

  [[nodiscard]] static bool holdsPointer(llvm::Type *type) {
    if (type->isPointerTy())
      return true;
    if (const auto *vector = llvm::dyn_cast<llvm::VectorType>(type))
      return vector->getElementType()->isPointerTy();
    if (const auto *array = llvm::dyn_cast<llvm::ArrayType>(type))
      return holdsPointer(array->getElementType());
    if (const auto *record = llvm::dyn_cast<llvm::StructType>(type))
      return llvm::any_of(record->elements(), holdsPointer);
    return false;
  }

  /// A value whose address needs no mark: a constant, a global's, a
  /// function's or a local's address, null.
  [[nodiscard]] static bool plain(const llvm::Value *value) {
    const llvm::Value *object = llvm::getUnderlyingObject(value, 0);
    return llvm::isa<llvm::Constant, llvm::AllocaInst>(object);
  }

  /// §3.2: whether an integer (or an aggregate of them) of the pointer's
  /// width may carry a pointer: traced through bit-keeping operations to a
  /// `ptrtoint`, a call's result, a parameter, or a load of a local (whose
  /// stores were not judged). A load of other memory is a copy of what the
  /// map already describes.
  bool carriesPointer(llvm::Value *value) {
    llvm::Type *type = value->getType();
    if (const auto *integer = llvm::dyn_cast<llvm::IntegerType>(type)) {
      if (integer->getBitWidth() < 64 || integer->getBitWidth() % 64 != 0)
        return false;
    } else if (const auto *vector = llvm::dyn_cast<llvm::VectorType>(type)) {
      const auto *element =
          llvm::dyn_cast<llvm::IntegerType>(vector->getElementType());
      if (element == nullptr || element->getBitWidth() != 64)
        return false;
    } else if (llvm::isa<llvm::ArrayType, llvm::StructType>(type)) {
      // (An aggregate with a pointer is `holdsPointer`'s; one of integers
      // is traced.)
    } else {
      return false;
    }
    return origin(value, 0);
  }

  bool origin(llvm::Value *value, unsigned depth) {
    if (depth > 12)
      return true;
    const auto known = carried.find(value);
    if (known != carried.end())
      return known->second;
    carried[value] = false;
    bool result = false;
    if (llvm::isa<llvm::Constant>(value)) {
      result = false;
    } else if (llvm::isa<llvm::Argument, llvm::PtrToIntInst>(value)) {
      result = true;
    } else if (auto *call = llvm::dyn_cast<llvm::CallBase>(value)) {
      // (An intrinsic computes; a function may return a structure's words. A
      // bound passed to a callee, RFC 0056 §6, is no pointer to its block.)
      const llvm::Function *callee = call->getCalledFunction();
      result = !llvm::isa<llvm::IntrinsicInst>(call) &&
               (callee == nullptr || callee->getName() != BoundMarker);
    } else if (auto *load = llvm::dyn_cast<llvm::LoadInst>(value)) {
      llvm::SmallVector<const llvm::Value *, 4> objects;
      llvm::getUnderlyingObjects(load->getPointerOperand(), objects, nullptr,
                                 0);
      result = llvm::any_of(objects, [&](const llvm::Value *object) {
        return locals.contains(object);
      });
    } else if (llvm::isa<llvm::PHINode, llvm::SelectInst, llvm::FreezeInst,
                         llvm::ExtractValueInst, llvm::InsertValueInst>(
                   value) ||
               (llvm::isa<llvm::CastInst>(value) &&
                llvm::cast<llvm::CastInst>(value)->isNoopCast(
                    function.getParent()->getDataLayout()))) {
      // Only what keeps every bit of a word (§3.2): an address moved, not
      // computed with.
      auto *instruction = llvm::cast<llvm::Instruction>(value);
      const unsigned first = llvm::isa<llvm::SelectInst>(instruction) ? 1 : 0;
      for (unsigned index = first; index < instruction->getNumOperands();
           ++index)
        if (origin(instruction->getOperand(index), depth + 1)) {
          result = true;
          break;
        }
    }
    carried[value] = result;
    return result;
  }

  /// Whether `a` and `b` were written in one copy of one library function:
  /// they share one of its scopes.
  [[nodiscard]] static bool oneCopy(const llvm::Instruction &a,
                                    const llvm::Instruction &b) {
    // (The program's code inlined into a library function is not the
    // library's, amendment 15.)
    if (hasFact(a, ProgramFact) || hasFact(b, ProgramFact))
      return false;
    const llvm::SmallVector<const llvm::MDNode *, 2> right = scopesOf(b);
    return llvm::any_of(scopesOf(a), [&](const llvm::MDNode *scope) {
      return !isFact(scope) && llvm::is_contained(right, scope);
    });
  }

  /// Amendment 28: `oneCopy` of a call in a `try` block, whose scopes the
  /// inliner drops as it makes an `invoke` of it. Its location still says which
  /// library function's copy it was written in, or inlined into.
  [[nodiscard]] bool calledBeside(const llvm::CallBase &call,
                                  const llvm::Instruction &at) {
    if (!llvm::isa<llvm::InvokeInst>(call) || hasFact(at, ProgramFact) ||
        call.getMetadata(llvm::LLVMContext::MD_alias_scope) != nullptr)
      return false;
    const auto written = [](const llvm::DILocation &location) {
      return location.getScope()->getSubprogram();
    };
    for (const llvm::DILocation *each = call.getDebugLoc(); each != nullptr;
         each = each->getInlinedAt()) {
      const llvm::DISubprogram *name = written(*each);
      if (!isLibrary(name))
        return false;
      for (const llvm::DILocation *stored = at.getDebugLoc(); stored != nullptr;
           stored = stored->getInlinedAt())
        if (written(*stored) == name &&
            stored->getInlinedAt() == each->getInlinedAt())
          return true;
    }
    return false;
  }

  /// Whether two addresses are a constant number of bytes from one base, and
  /// how many bytes `b` is after `a`.
  [[nodiscard]] std::optional<std::int64_t>
  bytesBetween(const llvm::Value *a, const llvm::Value *b) const {
    const llvm::DataLayout &layout = function.getParent()->getDataLayout();
    llvm::APInt before(layout.getIndexTypeSizeInBits(a->getType()), 0);
    llvm::APInt after(layout.getIndexTypeSizeInBits(b->getType()), 0);
    if (a->stripAndAccumulateConstantOffsets(layout, before, true) !=
        b->stripAndAccumulateConstantOffsets(layout, after, true))
      return std::nullopt;
    return (after - before).getSExtValue();
  }

  /// Whether `load` reads the place that `at` writes.
  [[nodiscard]] bool loadsPlace(const llvm::LoadInst &load,
                                const llvm::Instruction *at) const {
    const auto *store = llvm::dyn_cast_or_null<llvm::StoreInst>(at);
    return store != nullptr && bytesBetween(load.getPointerOperand(),
                                            store->getPointerOperand()) == 0;
  }

  /// Amendment 28: whether nothing from `since` to `until` writes the place
  /// that `at` writes, or releases a block: what was read there is there
  /// still, and a pointer into the same block put in its place (`++cur`) is
  /// no reference that was not there.
  [[nodiscard]] bool unwritten(const llvm::Instruction *at,
                               const llvm::Instruction &since,
                               const llvm::Instruction &until) const {
    return stays(at, until, nullptr, [&](const llvm::Instruction &each) {
      return &each == &since;
    });
  }

  /// The same of `value`, which was stored there.
  [[nodiscard]] bool isThere(const llvm::Instruction *at,
                             const llvm::Value &value,
                             const llvm::Instruction &until) const {
    return stays(at, until, &value, [&](const llvm::Instruction &each) {
      const auto *other = llvm::dyn_cast<llvm::StoreInst>(&each);
      return other != nullptr && other != at &&
             other->getValueOperand() == &value &&
             bytesBetween(
                 other->getPointerOperand(),
                 llvm::cast<llvm::StoreInst>(at)->getPointerOperand()) == 0;
    });
  }

  /// Whether each path to `until` comes from an instruction that `starts`
  /// takes, with nothing after it that writes the place that `at` writes or
  /// releases a block. (Before the instruction that computes that place, or
  /// `value`, both are those of an earlier turn of a loop.)
  [[nodiscard]] bool
  stays(const llvm::Instruction *at, const llvm::Instruction &until,
        const llvm::Value *value,
        llvm::function_ref<bool(const llvm::Instruction &)> starts) const {
    constexpr unsigned Most = 256;
    const auto *store = llvm::dyn_cast_or_null<llvm::StoreInst>(at);
    if (store == nullptr)
      return false;
    const llvm::Value *place =
        store->getPointerOperand()->stripInBoundsConstantOffsets();
    const auto harmless = [&](const llvm::Instruction &each) {
      if (&each == place || &each == value)
        return false;
      if (!each.mayWriteToMemory())
        return true;
      if (const auto *call = llvm::dyn_cast<llvm::CallBase>(&each)) {
        const auto *intrinsic = llvm::dyn_cast<llvm::IntrinsicInst>(call);
        return isEarlyMark(*call) || ModuleContext::markerOf(*call) ||
               call->onlyAccessesInaccessibleMemory() ||
               (intrinsic != nullptr && (intrinsic->isLifetimeStartOrEnd() ||
                                         intrinsic->isDroppable()));
      }
      const auto *other = llvm::dyn_cast<llvm::StoreInst>(&each);
      if (other == nullptr)
        return false;
      if (locals.only(other->getPointerOperand()) ||
          (aliases != nullptr &&
           aliases->isNoAlias(llvm::MemoryLocation::get(store),
                              llvm::MemoryLocation::get(other))))
        return true;
      const llvm::DataLayout &layout = function.getParent()->getDataLayout();
      const auto size = [&](const llvm::StoreInst &one) {
        const llvm::TypeSize bytes =
            layout.getTypeStoreSize(one.getValueOperand()->getType());
        return bytes.isScalable()
                   ? std::numeric_limits<std::int64_t>::max()
                   : static_cast<std::int64_t>(bytes.getFixedValue());
      };
      const std::optional<std::int64_t> bytes =
          bytesBetween(store->getPointerOperand(), other->getPointerOperand());
      return bytes && (*bytes >= size(*store) || *bytes <= -size(*other));
    };
    llvm::SmallVector<const llvm::Instruction *, 8> work{&until};
    llvm::SmallPtrSet<const llvm::BasicBlock *, 8> seen;
    for (unsigned steps = 0; !work.empty();) {
      const llvm::Instruction *each = work.pop_back_val();
      const llvm::BasicBlock *block = each->getParent();
      // (An `invoke` that ends a block is on the way too.)
      bool found = each != &until && starts(*each);
      if (!found && each != &until && !harmless(*each))
        return false;
      while (!found && (each = each->getPrevNode()) != nullptr) {
        if (++steps == Most)
          return false;
        found = starts(*each);
        if (!found && !harmless(*each))
          return false;
      }
      if (found)
        continue;
      if (llvm::pred_empty(block))
        return false;
      for (const llvm::BasicBlock *before : llvm::predecessors(block))
        if (seen.insert(before).second)
          work.push_back(before->getTerminator());
    }
    return true;
  }

  /// The exemption that covers `value` (§4.2 to §4.4) for the store `at`
  /// (or null), if any: through steps within the pointer's block, `phi`s
  /// and `select`s, each value it may be is exempt.
  enum class Exemption : std::uint8_t { None, Copied, Moved, Fresh };
  Exemption exemption(const llvm::Value *value, const llvm::Instruction *at,
                      llvm::SmallPtrSetImpl<const llvm::Value *> &seen,
                      const llvm::Instruction *from) {
    value = value->stripPointerCasts();
    if (!seen.insert(value).second || llvm::isa<llvm::Constant>(value) ||
        (value->getType()->isPointerTy() && plain(value)))
      return Exemption::Copied;
    if (from != nullptr && !llvm::isa<llvm::PHINode, llvm::LoadInst>(value) &&
        isThere(at, *value, *from))
      return Exemption::Copied;
    // (A word that keeps a pointer's bits is the pointer, §3.2.)
    if (const auto *cast = llvm::dyn_cast<llvm::CastInst>(value);
        cast != nullptr &&
        (llvm::isa<llvm::PtrToIntInst, llvm::IntToPtrInst>(cast) ||
         cast->isNoopCast(cast->getModule()->getDataLayout())))
      return exemption(cast->getOperand(0), at, seen, from);
    if (const auto *gep = llvm::dyn_cast<llvm::GEPOperator>(value)) {
      // (Stepped within its block, a pointer marks the block it came from.)
      // (Safe code's arithmetic wraps, RFC 0051, and is compared with the
      // bounds where it is stored.)
      if (!gep->isInBounds() && !storesInside(at))
        return Exemption::None;
      return exemption(gep->getPointerOperand(), at, seen, from);
    }
    if (const auto *phi = llvm::dyn_cast<llvm::PHINode>(value)) {
      Exemption all = Exemption::Copied;
      const bool same = from != nullptr && unwritten(at, *phi, *from);
      for (const llvm::Use &incoming : phi->incoming_values()) {
        const Exemption each = exemption(
            incoming, at, seen,
            same ? phi->getIncomingBlock(incoming)->getTerminator() : nullptr);
        if (each == Exemption::None)
          return Exemption::None;
        all = std::max(all, each);
      }
      return all;
    }
    if (const auto *select = llvm::dyn_cast<llvm::SelectInst>(value)) {
      const Exemption left = exemption(select->getTrueValue(), at, seen, from);
      if (left == Exemption::None)
        return Exemption::None;
      const Exemption right =
          exemption(select->getFalseValue(), at, seen, from);
      return right == Exemption::None ? Exemption::None : std::max(left, right);
    }
    if (const auto *load = llvm::dyn_cast<llvm::LoadInst>(value)) {
      // A private local's stores were not judged; any other memory's were.
      llvm::SmallVector<const llvm::Value *, 4> objects;
      llvm::getUnderlyingObjects(load->getPointerOperand(), objects, nullptr,
                                 0);
      if (llvm::any_of(objects, [&](const llvm::Value *object) {
            return locals.contains(object);
          }))
        return Exemption::None;
      if (loadsReference(*load) || (from != nullptr && loadsPlace(*load, at) &&
                                    unwritten(at, *load, *from)))
        return Exemption::Copied;
      // An owner's pointer read from its link was never marked: stored by
      // code the reading function did not run (a view's constructor given
      // `data()`), it marks (amendment 15; a link's store is exempt as a
      // link). The owner's own function moving it (into its buffer, a
      // local of its own) does not.
      // (A link of the library's own local, a node's holder, is the
      // library's structure.)
      if (hasFact(*load, LinkFact) &&
          !onlyLibraryLocals(load->getPointerOperand()) &&
          (at == nullptr ||
           (!intoLibraryLocal(*at) && !within(*load, *at) &&
            !ownersCopy(*load, *at) && !ownStructure(*load, *at))))
        return Exemption::None;
      return at != nullptr && oneCopy(*load, *at) ? Exemption::Moved
                                                  : Exemption::None;
    }
    // A member of a structure a call returned in registers.
    if (const auto *member = llvm::dyn_cast<llvm::ExtractValueInst>(value))
      return exemption(member->getAggregateOperand(), at, seen, from);
    if (const auto *call = llvm::dyn_cast<llvm::CallBase>(value);
        call != nullptr && !llvm::isa<llvm::IntrinsicInst>(call) &&
        at != nullptr && (oneCopy(*call, *at) || calledBeside(*call, *at))) {
      // A block the same copy of the library function allocated: its own
      // structure (amendment 2).
      if (call->returnDoesNotAlias())
        return Exemption::Fresh;
      // What the callee returns of an argument is the argument.
      if (const llvm::Value *returned = call->getReturnedArgOperand())
        return exemption(returned, at, seen, from);
      // What another function of the library returned to it: a pointer
      // of its structure (R-A1, amendment 4); not what the program's
      // function an algorithm calls returned (amendment 15).
      const llvm::Function *callee = call->getCalledFunction();
      return callee != nullptr && !callee->isDeclaration() &&
                     callee->getMetadata(ScopeKind) != nullptr
                 ? Exemption::Moved
                 : Exemption::None;
    }
    // The address of the function's object, or of an object of the library
    // it was passed, stored by its own code (§4.3, decided again here for
    // the code inlined into it).
    if (const auto *parameter = llvm::dyn_cast<llvm::Argument>(value);
        parameter != nullptr && at != nullptr &&
        ownObjects.contains(parameter) && !hasFact(*at, ProgramFact) &&
        ownCode(*at))
      return Exemption::Fresh;
    return Exemption::None;
  }

  /// Whether `inner` ran within each library function `outer` was written
  /// in or inlined into: every scope of `outer`'s is one of `inner`'s.
  [[nodiscard]] static bool within(const llvm::Instruction &outer,
                                   const llvm::Instruction &inner) {
    if (hasFact(outer, ProgramFact) || hasFact(inner, ProgramFact))
      return false;
    const llvm::SmallVector<const llvm::MDNode *, 2> inside = scopesOf(inner);
    bool any = false;
    for (const llvm::MDNode *scope : scopesOf(outer)) {
      if (isFact(scope))
        continue;
      if (!llvm::is_contained(inside, scope))
        return false;
      any = true;
    }
    return any;
  }

  /// Whether `load`, of a link, and `store` share a copy of a member
  /// function of the link's own class (`shared_ptr`'s move assignment,
  /// whose `swap` stores what its constructor read): the owner moving its
  /// pointer. A member function's mangled name begins with its class's,
  /// spelled as the class's access tag spells it.
  [[nodiscard]] static bool ownersCopy(const llvm::LoadInst &load,
                                       const llvm::Instruction &store) {
    llvm::StringRef owner =
        classOf(load.getMetadata(llvm::LLVMContext::MD_tbaa));
    // (`N<class>E`: the member's name follows the class's in `_ZN<class>`.
    // A class of `std` itself is `St<name>` (libstdc++'s), and its
    // member's name `_ZNSt<name>`, amendment 18.)
    if (!owner.starts_with("St") &&
        (!owner.consume_front("N") || !owner.consume_back("E")))
      return false;
    if (owner.empty() || hasFact(load, ProgramFact) ||
        hasFact(store, ProgramFact))
      return false;
    const llvm::SmallVector<const llvm::MDNode *, 2> right = scopesOf(store);
    return llvm::any_of(scopesOf(load), [&](const llvm::MDNode *scope) {
      if (isFact(scope) || !llvm::is_contained(right, scope))
        return false;
      llvm::StringRef name = llvm::AliasScopeNode(scope).getName();
      return (name.consume_front("_ZN") &&
              (name.starts_with(owner) ||
               (name.consume_front("K") && name.starts_with(owner))));
    });
  }

  /// Amendment 18: whether `load`, of a link, and `store` are the library's
  /// structure reorganizing itself: `store` was written in the library
  /// function's own body (nothing was inlined around it), the link was read
  /// from the function's object through links alone, and `store` writes
  /// that object or a block the function's own copy allocated (libstdc++'s
  /// hash table rehashing: each node its chain holds, read through
  /// `_Hash_node::_M_next()`, into the buckets it allocated). A view's
  /// constructor inlined into the function that allocated its block (a
  /// `std::span` `make_shared` makes) stores in the constructor's copy, and
  /// reads its argument's link, not its own.
  [[nodiscard]] bool ownStructure(const llvm::LoadInst &load,
                                  const llvm::Instruction &at) const {
    const auto *write = llvm::dyn_cast<llvm::StoreInst>(&at);
    if (write == nullptr)
      return false;
    const llvm::StoreInst &store = *write;
    const llvm::Argument *object = objectOf(function);
    if (object == nullptr || !ownObjects.contains(object) || !bodyOnly(store) ||
        !readThroughLinks(load.getPointerOperand(), object))
      return false;
    llvm::SmallVector<const llvm::Value *, 4> objects;
    llvm::getUnderlyingObjects(store.getPointerOperand(), objects, nullptr, 0);
    return !objects.empty() &&
           llvm::all_of(objects, [&](const llvm::Value *each) {
             if (each == object)
               return true;
             const auto *call = llvm::dyn_cast<llvm::CallBase>(each);
             return call != nullptr && !llvm::isa<llvm::IntrinsicInst>(call) &&
                    call->returnDoesNotAlias() && ownCode(*call) &&
                    !hasFact(*call, ProgramFact);
           });
  }

  /// Whether `instruction` was written in the library function's own body:
  /// its scopes, other than the facts, are the function's alone.
  [[nodiscard]] bool bodyOnly(const llvm::Instruction &instruction) const {
    if (!ownCode(instruction) || hasFact(instruction, ProgramFact))
      return false;
    const llvm::MDNode *own = function.getMetadata(ScopeKind);
    const auto *scope = llvm::dyn_cast<llvm::MDNode>(own->getOperand(0));
    return llvm::all_of(scopesOf(instruction), [&](const llvm::MDNode *each) {
      return isFact(each) || each == scope;
    });
  }

  /// Whether `address` is computed from `object` alone: through steps,
  /// `phi`s, `select`s and loads of links (a chain of nodes it holds).
  [[nodiscard]] static bool readThroughLinks(const llvm::Value *address,
                                             const llvm::Argument *object) {
    llvm::SmallVector<const llvm::Value *, 8> work{address};
    llvm::SmallPtrSet<const llvm::Value *, 8> seen;
    while (!work.empty()) {
      const llvm::Value *value = work.pop_back_val()->stripPointerCasts();
      if (!seen.insert(value).second || value == object)
        continue;
      if (const auto *gep = llvm::dyn_cast<llvm::GEPOperator>(value)) {
        work.push_back(gep->getPointerOperand());
      } else if (const auto *phi = llvm::dyn_cast<llvm::PHINode>(value)) {
        llvm::append_range(work, phi->incoming_values());
      } else if (const auto *select = llvm::dyn_cast<llvm::SelectInst>(value)) {
        work.push_back(select->getTrueValue());
        work.push_back(select->getFalseValue());
      } else if (const auto *load = llvm::dyn_cast<llvm::LoadInst>(value);
                 load != nullptr && loadsLink(*load)) {
        work.push_back(load->getPointerOperand());
      } else {
        return false;
      }
    }
    return true;
  }

  /// Whether `store` writes only locals a library function declared.
  [[nodiscard]] static bool intoLibraryLocal(const llvm::Instruction &at) {
    const auto *store = llvm::dyn_cast<llvm::StoreInst>(&at);
    return store != nullptr && onlyLibraryLocals(store->getPointerOperand());
  }

  /// Whether `address` is within locals a library function declared.
  [[nodiscard]] static bool onlyLibraryLocals(const llvm::Value *address) {
    llvm::SmallVector<const llvm::Value *, 4> objects;
    llvm::getUnderlyingObjects(address, objects, nullptr, 0);
    return !objects.empty() &&
           llvm::all_of(objects, [](const llvm::Value *object) {
             const auto *local = llvm::dyn_cast<llvm::AllocaInst>(object);
             return local != nullptr &&
                    local->getMetadata(LibraryLocalKind) != nullptr;
           });
  }

  /// Whether `instruction` was written in the library function's own copy
  /// (its scope, widened over what was inlined into it).
  [[nodiscard]] bool ownCode(const llvm::Instruction &instruction) const {
    const llvm::MDNode *own = function.getMetadata(ScopeKind);
    return own != nullptr && own->getNumOperands() == 1 &&
           llvm::is_contained(scopesOf(instruction),
                              llvm::dyn_cast<llvm::MDNode>(own->getOperand(0)));
  }

  /// Whether the pointer `value`, stored by `store` (or null), is exempt by
  /// §4.2 to §4.4; counted in the ledger.
  bool exempt(const llvm::Value *value, const llvm::StoreInst *store) {
    llvm::SmallPtrSet<const llvm::Value *, 8> seen;
    const Exemption found = exemption(value, store, seen, store);
    if (found == Exemption::None)
      return false;
    if (ledger() != nullptr) {
      if (found == Exemption::Copied)
        ++ledger()->copiedStores;
      else if (found == Exemption::Moved)
        ++ledger()->movedStores;
      else
        ++ledger()->ownStores;
    }
    return true;
  }

  /// The marks of the pointers `value` (stored by `at`) holds.
  void markValue(llvm::Instruction &at, llvm::Value *value,
                 const llvm::StoreInst *store) {
    llvm::Type *type = value->getType();
    if (type->isPointerTy()) {
      if (!plain(value) && !exempt(value, store))
        mark(at, value);
      return;
    }
    llvm::IRBuilder<> builder(&at);
    if (const auto *vector = llvm::dyn_cast<llvm::FixedVectorType>(type)) {
      // (A lane that is no word, of a vector in an aggregate that may carry
      // a pointer or of a masked store, holds none: amendment 19.)
      if (!vector->getElementType()->isPointerTy() &&
          !vector->getElementType()->isIntegerTy(64))
        return;
      for (unsigned lane = 0; lane < vector->getNumElements(); ++lane)
        mark(at, builder.CreateExtractElement(value, lane));
      return;
    }
    if (llvm::isa<llvm::ScalableVectorType>(type))
      return;
    if (const auto *array = llvm::dyn_cast<llvm::ArrayType>(type)) {
      for (unsigned index = 0; index < array->getNumElements(); ++index)
        markValue(at, builder.CreateExtractValue(value, index), nullptr);
      return;
    }
    if (const auto *record = llvm::dyn_cast<llvm::StructType>(type)) {
      for (unsigned index = 0; index < record->getNumElements(); ++index)
        markValue(at, builder.CreateExtractValue(value, index), nullptr);
      return;
    }
    if (const auto *integer = llvm::dyn_cast<llvm::IntegerType>(type);
        integer != nullptr && integer->getBitWidth() >= 64 &&
        integer->getBitWidth() % 64 == 0 && origin(value, 0) &&
        !exempt(value, store)) {
      for (unsigned word = 0; word < integer->getBitWidth() / 64; ++word)
        mark(at,
             builder.CreateTrunc(
                 word == 0 ? value : builder.CreateLShr(value, word * 64ULL),
                 module.i64));
    }
  }

  /// The mark of `value` (a pointer or an i64), before `at`:
  ///
  ///   if (p - heap.base < heap.marked) marks[(p - heap.base) >> 4] = 1;
  void mark(llvm::Instruction &at, llvm::Value *value) {
    if (llvm::isa<llvm::Constant>(value))
      return;
    if (value->getType()->isPointerTy() && plain(value))
      return;
    if (printMarks) {
      llvm::errs() << "weavec-mark: " << function.getName() << " ";
      if (const llvm::DebugLoc &location = at.getDebugLoc())
        location.print(llvm::errs());
      llvm::errs() << " |";
      at.print(llvm::errs());
      llvm::errs() << " | value:";
      value->print(llvm::errs());
      llvm::errs() << "\n";
    }
    // (A call, expanded once the guards are merged: the mark's branch
    // would split the block of two accesses' one guard, rule 6.3.)
    llvm::IRBuilder<> builder(&at);
    builder.SetCurrentDebugLocation(at.getDebugLoc());
    llvm::Value *address = value->getType()->isPointerTy()
                               ? builder.CreatePtrToInt(value, module.i64)
                               : builder.CreateZExtOrTrunc(value, module.i64);
    builder.CreateCall(markFunction(module.module, MarkName), {address});
    ++made;
    if (const llvm::MDNode *member = at.getMetadata(MemberKind);
        member != nullptr && ledger() != nullptr)
      if (const auto *name =
              llvm::dyn_cast<llvm::MDString>(member->getOperand(0)))
        ++ledger()->memberMarks[name->getString().str()];
  }
};

} // namespace

/// The calls of `name`, made inline.
static void expandMarks(llvm::Module &ir, llvm::StringRef name) {
  llvm::Function *marker = ir.getFunction(name);
  if (marker == nullptr)
    return;
  llvm::LLVMContext &context = ir.getContext();
  llvm::Type *i64 = llvm::Type::getInt64Ty(context);
  llvm::Type *i8 = llvm::Type::getInt8Ty(context);
  llvm::Type *ptr = llvm::PointerType::getUnqual(context);
  llvm::Constant *heap =
      ir.getOrInsertGlobal("__weavec_rt_heap", llvm::ArrayType::get(i64, 2));
  std::vector<llvm::CallInst *> calls;
  for (llvm::User *user : marker->users())
    if (auto *call = llvm::dyn_cast<llvm::CallInst>(user))
      calls.push_back(call);
  //   if (p - heap.base < heap.marked) marks[(p - heap.base) >> 4] = 1;
  // (A link's: 4 there, where nothing is.)
  for (llvm::CallInst *call : calls) {
    llvm::IRBuilder<> builder(call);
    llvm::Value *address = call->getArgOperand(0);
    llvm::Value *base =
        builder.CreateLoad(i64, builder.CreateConstGEP1_64(i8, heap, HeapBase));
    llvm::Value *window = builder.CreateLoad(
        i64, builder.CreateConstGEP1_64(i8, heap, HeapMarked));
    llvm::Value *offset = builder.CreateSub(address, base);
    llvm::Instruction *then = llvm::SplitBlockAndInsertIfThen(
        builder.CreateICmpULT(offset, window), call->getIterator(),
        /*Unreachable=*/false);
    llvm::IRBuilder<> inside(then);
    inside.SetCurrentDebugLocation(call->getDebugLoc());
    llvm::Value *marks =
        inside.CreateLoad(i64, inside.CreateConstGEP1_64(i8, heap, HeapMarks));
    llvm::Value *byte = inside.CreateIntToPtr(
        inside.CreateAdd(marks, inside.CreateLShr(offset, 4)), ptr);
    if (name == LinkMarkName) {
      llvm::Value *before = inside.CreateLoad(i8, byte);
      inside.CreateStore(inside.CreateSelect(inside.CreateIsNull(before),
                                             llvm::ConstantInt::get(i8, 4),
                                             before),
                         byte);
    } else {
      inside.CreateStore(llvm::ConstantInt::get(i8, 1), byte);
    }
    call->eraseFromParent();
  }
  if (marker->use_empty())
    marker->eraseFromParent();
}

void expandMarks(llvm::Module &ir) {
  if (llvm::NamedMDNode *functions = ir.getNamedMetadata(LibraryFunctions))
    functions->eraseFromParent();
  for (const llvm::StringRef name : {EarlyMarkName, HolderName})
    if (llvm::Function *used = ir.getFunction(name);
        used != nullptr && used->use_empty())
      used->eraseFromParent();
  for (const llvm::StringRef name : {MarkName, LinkMarkName})
    expandMarks(ir, name);
}

void widenScopes(llvm::Function &function) {
  llvm::MDNode *own = function.getMetadata(ScopeKind);
  if (own == nullptr || own->getNumOperands() != 1)
    return;
  const llvm::MDOperand &scope = own->getOperand(0);
  llvm::MDNode *owner = function.getMetadata(OwnerKind);
  for (llvm::Instruction &instruction : llvm::instructions(function)) {
    if (owner != nullptr && !hasFact(instruction, OwnerFact) &&
        hasFact(instruction, OtherFact) && !hasFact(instruction, ProgramFact))
      addScope(instruction, owner);
    const llvm::MDNode *scopes =
        instruction.getMetadata(llvm::LLVMContext::MD_alias_scope);
    if (scopes == nullptr || llvm::is_contained(scopes->operands(), scope))
      continue;
    // (Library code inlined into the function; not the program's.)
    if (!hasFact(instruction, ProgramFact) &&
        llvm::any_of(scopesOf(instruction),
                     [](const llvm::MDNode *each) { return !isFact(each); }))
      addScope(instruction, own);
  }
}

void staysInBlock(llvm::StoreInst &store) {
  if (!scopesOf(store).empty())
    return;
  llvm::MDBuilder builder(store.getContext());
  llvm::MDNode *domain = builder.createAnonymousAliasScopeDomain(ScopeDomain);
  llvm::MDNode *inside =
      llvm::MDNode::get(store.getContext(),
                        builder.createAnonymousAliasScope(domain, InsideFact));
  addScope(store, inside);
  // (And the mark recorded beside it, amendment 20.)
  for (llvm::Instruction *before = store.getPrevNode(); before != nullptr;
       before = before->getPrevNode())
    if (auto *call = llvm::dyn_cast<llvm::CallInst>(before);
        call != nullptr && isEarlyMark(*call) &&
        call->getArgOperand(0) == store.getValueOperand() &&
        scopesOf(*call).empty())
      addScope(*call, inside);
}

void markReferences(ModuleContext &module, llvm::Function &function,
                    llvm::AAResults *aliases) {
  // Once: at the vectorizers' start, or (a pipeline without them, -O0) in
  // GuardExpand.
  if (function.hasFnAttribute(MarkedAttribute))
    return;
  function.addFnAttr(MarkedAttribute);
  widenScopes(function);
  Marks marks(module, function, aliases);
  marks.run();
  if (llvm::Function *keep = module.module.getFunction(HolderName))
    for (llvm::User *user : llvm::make_early_inc_range(keep->users()))
      if (auto *call = llvm::dyn_cast<llvm::CallInst>(user);
          call != nullptr && call->getFunction() == &function)
        call->eraseFromParent();
  if (module.options.ledger != nullptr) {
    module.options.ledger->referenceMarks += marks.made;
    // (By the function's own name: its safe body's and its library
    // clone's marks are its marks.)
    llvm::StringRef name = function.getName();
    name.consume_back(".weavec.safe");
    name.consume_back(".weavec.t");
    if (marks.made != 0)
      module.options.ledger->functionMarks[name.str()] += marks.made;
  }
}

} // namespace weavec::frontend::guard

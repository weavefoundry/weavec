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

#include "llvm/ADT/SmallBitVector.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Analysis/CFG.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Analysis/TargetLibraryInfo.h"
#include "llvm/Analysis/ValueTracking.h"
#include "llvm/Demangle/Demangle.h"
#include "llvm/IR/DIBuilder.h"
#include "llvm/IR/DiagnosticInfo.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/GetElementPtrTypeIterator.h"
#include "llvm/IR/GlobalAlias.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/MDBuilder.h"
#include "llvm/IR/Operator.h"
#include "llvm/IR/ValueHandle.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/xxhash.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"
#include "llvm/Transforms/Utils/Local.h"
#include "llvm/Transforms/Utils/PromoteMemToReg.h"

namespace weavec::frontend::guard {

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static llvm::cl::opt<bool> linkedBodies(
    "weavec-linked-bodies",
    llvm::cl::desc("Call the bodies of other files' safe functions"),
    llvm::cl::init(true), llvm::cl::Hidden);

/// Amendment 18: a safe function with validated parameters is split into
/// its body (internal, `weavec-safe-body` naming the public symbol) and an
/// entry with the public symbol that validates them and calls the body.
static constexpr llvm::StringLiteral BodyAttribute = "weavec-safe-body";
static constexpr llvm::StringLiteral EntryAttribute = "weavec-safe-entry";
/// RFC 0056 §6: a body whose last parameter is `held`, an array of
/// `{low, high}` with one element for each parameter the table marks
/// `held`, in order: the bounds its safe caller holds, zero for none.
static constexpr llvm::StringLiteral HeldAttribute = "weavec-held";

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

/// Whether a pointer with no declared bound is believed to point to one
/// object of its type, whose size the unit knows: what receives it checks
/// nothing, and what gives it does (B3). A position (RFC 0056 amendment 49)
/// is not.
static bool believedSingle(const PointerBounds &bounds) {
  return bounds.kind == PointerBounds::Kind::Single &&
         bounds.pointeeSize != 0 && !bounds.position;
}

/// RFC 0042 §6: in a typed unit, a single pointer of known size and a
/// string are checked at the entry too, so that the body believes them.
static bool typedValidated(const PointerBounds &bounds) {
  return validated(bounds) || believedSingle(bounds) ||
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

/// The first argument of the compiled function that each of `parameters` is,
/// of `count` arguments, of which `copied` are pointers to a copy; more follow
/// for the `...` of a `variadic` function. Empty when the two do not fit
/// together: no argument is then checked or believed by its index.
static llvm::SmallVector<unsigned, 8>
placesOf(llvm::ArrayRef<PointerBounds> parameters, unsigned count,
         bool variadic, llvm::function_ref<bool(unsigned)> copied) {
  llvm::SmallVector<unsigned, 8> places;
  unsigned next = 0;
  for (const PointerBounds &parameter : parameters) {
    if (parameter.slots == 0 || next >= count)
      return {};
    places.push_back(next);
    next += copied(next) ? 1 : parameter.slots;
  }
  if (next > count || (next != count && !variadic))
    places.clear();
  return places;
}

/// A function's arguments by the table's parameter index: a hidden result
/// pointer (`sret`) is no parameter. A struct that the ABI passes in two
/// registers is its first one here. Empty when they cannot be placed.
static llvm::SmallVector<llvm::Value *, 8>
sourceArguments(llvm::Function &function,
                llvm::ArrayRef<PointerBounds> parameters) {
  llvm::SmallVector<llvm::Argument *, 8> arguments;
  for (llvm::Argument &argument : function.args())
    if (!argument.hasStructRetAttr())
      arguments.push_back(&argument);
  // (RFC 0056 §6: `held` is no parameter of the source.)
  if (function.hasFnAttribute(HeldAttribute) && !arguments.empty())
    arguments.pop_back();
  llvm::SmallVector<llvm::Value *, 8> values;
  for (const unsigned place :
       placesOf(parameters, static_cast<unsigned>(arguments.size()),
                /*variadic=*/false, [&](unsigned index) {
                  return arguments[index]->hasByValAttr();
                }))
    values.push_back(arguments[place]);
  return values;
}

/// Where a call's arguments that its source has start and end.
static std::pair<unsigned, unsigned> sourceRange(const llvm::CallBase &call) {
  const llvm::Function *callee = call.getCalledFunction();
  const unsigned first =
      call.arg_size() != 0 && call.paramHasAttr(0, llvm::Attribute::StructRet)
          ? 1
          : 0;
  const bool held = callee != nullptr && callee->hasFnAttribute(HeldAttribute);
  return {first, std::max(first, call.arg_size() - (held ? 1 : 0))};
}

/// A call's arguments by its callee's parameter index (as above).
static llvm::SmallVector<llvm::Value *, 8>
sourceArguments(const llvm::CallBase &call,
                llvm::ArrayRef<PointerBounds> parameters) {
  const auto [first, end] = sourceRange(call);
  llvm::SmallVector<llvm::Value *, 8> values;
  for (const unsigned place : placesOf(
           parameters, end - first, call.getFunctionType()->isVarArg(),
           [&, first = first](unsigned index) {
             return call.paramHasAttr(first + index, llvm::Attribute::ByVal);
           }))
    values.push_back(call.getArgOperand(first + place));
  return values;
}

/// The parameter of the callee that the argument `index` of `call` is; none
/// for a part of a struct.
static std::optional<unsigned>
sourceParameter(const llvm::CallBase &call, unsigned index,
                llvm::ArrayRef<PointerBounds> parameters) {
  const auto [first, end] = sourceRange(call);
  const auto copied = [&, first = first](unsigned each) {
    return call.paramHasAttr(first + each, llvm::Attribute::ByVal);
  };
  const llvm::SmallVector<unsigned, 8> places = placesOf(
      parameters, end - first, call.getFunctionType()->isVarArg(), copied);
  for (unsigned i = 0; i < places.size(); ++i)
    if (first + places[i] == index &&
        (parameters[i].slots == 1 || copied(places[i])))
      return i;
  return std::nullopt;
}

/// RFC 0056 §6: the parameters of `table` its body's `held` array has an
/// element for, in order.
static llvm::SmallVector<unsigned, 4>
heldParameters(const FunctionBounds &table) {
  llvm::SmallVector<unsigned, 4> held;
  for (unsigned i = 0; i < table.parameters.size(); ++i)
    if (table.parameters[i].held)
      held.push_back(i);
  return held;
}

/// The type of a `held` array of `count` elements.
static llvm::ArrayType *heldType(const ModuleContext &module,
                                 std::size_t count) {
  return llvm::ArrayType::get(
      llvm::StructType::get(module.context, {module.i64, module.i64}), count);
}

/// What a caller that holds no bound passes: an array of zeros.
static llvm::Constant *noneHeld(ModuleContext &module, std::size_t count) {
  const std::string name = "__weavec.held.none." + std::to_string(count);
  if (llvm::GlobalVariable *made =
          module.module.getGlobalVariable(name, /*AllowInternal=*/true))
    return made;
  llvm::ArrayType *type = heldType(module, count);
  auto *none =
      new llvm::GlobalVariable(module.module, type, /*isConstant=*/true,
                               llvm::GlobalValue::PrivateLinkage,
                               llvm::ConstantAggregateZero::get(type), name);
  none->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
  return none;
}

/// The type of the body of a function of type `type` with a `held` array.
static llvm::FunctionType *heldBodyType(const ModuleContext &module,
                                        const llvm::FunctionType *type) {
  llvm::SmallVector<llvm::Type *, 8> parameters(type->param_begin(),
                                                type->param_end());
  parameters.push_back(module.ptr);
  return llvm::FunctionType::get(type->getReturnType(), parameters, false);
}

/// What a body says of its `held` parameter: it reads `count` elements and
/// keeps nothing.
static void describeHeld(const ModuleContext &module, llvm::Function &body,
                         std::size_t count) {
  body.addFnAttr(HeldAttribute, std::to_string(count));
  llvm::Argument *held = std::prev(body.arg_end());
  held->addAttr(llvm::Attribute::getWithCaptureInfo(module.context,
                                                    llvm::CaptureInfo::none()));
  held->addAttr(llvm::Attribute::ReadOnly);
  held->addAttr(llvm::Attribute::NoUndef);
  held->addAttr(llvm::Attribute::NonNull);
  held->addAttr(
      llvm::Attribute::getWithDereferenceableBytes(module.context, count * 16));
}

bool passesHeld(const llvm::CallBase &call, const llvm::Use &use) {
  const llvm::Function *callee = call.getCalledFunction();
  return callee != nullptr && callee->hasFnAttribute(HeldAttribute) &&
         call.arg_size() != 0 &&
         &use == &call.getArgOperandUse(call.arg_size() - 1);
}

/// §6: `function`, a body nothing names yet, with one more parameter, the
/// last: `held`. Its code moves to the function that replaces it.
static llvm::Function *addHeld(const ModuleContext &module,
                               llvm::Function &function, std::size_t count) {
  llvm::Function *body = llvm::Function::Create(
      heldBodyType(module, function.getFunctionType()), function.getLinkage(),
      function.getAddressSpace(), "");
  function.getParent()->getFunctionList().insert(function.getIterator(), body);
  body->copyAttributesFrom(&function);
  body->setComdat(function.getComdat());
  body->copyMetadata(&function, 0);
  function.clearMetadata();
  body->takeName(&function);
  body->splice(body->begin(), &function);
  auto *to = body->arg_begin();
  for (llvm::Argument &from : function.args()) {
    from.replaceAllUsesWith(&*to);
    to->takeName(&from);
    ++to;
  }
  to->setName("weavec.held");
  describeHeld(module, *body, count);
  function.eraseFromParent();
  return body;
}

/// RFC 0056 amendment 60: the symbol by which another file's safe callers reach
/// the body of `name`, whose declaration gives `table`. It names the bounds
/// that the caller compares its arguments with: files whose declarations differ
/// (or were compiled by another version) do not meet.
static std::string linkName(llvm::StringRef name, const FunctionBounds &table,
                            const llvm::FunctionType &type) {
  std::string text;
  llvm::raw_string_ostream out(text);
  out << "1;" << type;
  const auto say = [&](const PointerBounds &bounds) {
    out << ';' << static_cast<unsigned>(bounds.kind);
    for (const std::int64_t each :
         {std::int64_t{bounds.count}, std::int64_t{bounds.countPointee},
          std::int64_t{bounds.end}, bounds.memberOffset})
      out << ',' << each;
    for (const std::uint64_t each :
         {std::uint64_t{bounds.pointeeWidth}, bounds.constant,
          bounds.elementSize, bounds.pointeeSize, bounds.memberWidth,
          std::uint64_t{bounds.ownedIf}, std::uint64_t{bounds.slots}})
      out << ',' << each;
    for (const bool each : {bounds.countSigned, bounds.orNull, bounds.escapes,
                            bounds.lifetimeBound, bounds.owned, bounds.position,
                            bounds.held, bounds.guarded})
      out << (each ? 'y' : 'n');
  };
  say(table.result);
  for (const PointerBounds &parameter : table.parameters)
    say(parameter);
  return (name + ".weavec.link." + llvm::utohexstr(llvm::xxh3_64bits(text)))
      .str();
}

/// Whether the unit's safe code calls the bodies of other files' safe functions
/// (and gives its own that name): what the fast mode believes.
static bool linksBodies(const ModuleContext &module) {
  return linkedBodies && shadowless(module) && !module.verify() &&
         !module.options.safe->full;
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

/// Whether the pointer `call` returns may point into what its arguments point
/// to: a function of the library table that gives no block of its own and no
/// string it keeps (`strchr`, `memcpy`, `strcpy`).
static bool intoArgument(const llvm::CallBase &call) {
  const llvm::Function *callee = call.getCalledFunction();
  if (callee == nullptr || !call.getType()->isPointerTy())
    return false;
  // (Clang's name for a header's own definition: glibc's fortified
  // `strcpy`.)
  llvm::StringRef name = libraryName(callee->getName());
  if (!name.consume_back(".inline") && !callee->isDeclarationForLinker())
    return false;
  const std::optional<core::LibraryMatch> match =
      core::LibrarySpec::shipped().lookup(name, call.arg_size());
  return match && match->entry != nullptr && !match->entry->owned &&
         !match->entry->resultString && !match->entry->resultBytes &&
         !match->entry->resultTable;
}

/// Whether the address of `alloca` may outlive its scope.
static bool mayOutlive(const ModuleContext &module, llvm::AllocaInst &alloca,
                       Scopes &scopes) {
  llvm::SmallVector<const llvm::Value *, 16> work{&alloca};
  llvm::SmallPtrSet<const llvm::Value *, 16> seen{&alloca};
  // RFC 0070 §4: of these, the pointers to blocks that refer to the local.
  llvm::SmallPtrSet<const llvm::Value *, 4> holders;
  auto derive = [&](const llvm::Value *value, bool holder) {
    const bool added = seen.insert(value).second;
    if ((holder && holders.insert(value).second) || added)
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
        derive(user, holders.contains(value));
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
        // RFC 0056 amendment 29: a member's pointer is the local's.
        if (checkedObject(*call) || intoArgument(*call)) {
          derive(call, holders.contains(value));
          continue;
        }
        // The callee writes its result there and keeps nothing.
        if (call->paramHasAttr(index, llvm::Attribute::StructRet))
          continue;
        // RFC 0069 §4: kept, as the type of the pointer to the function says.
        if (const llvm::MDNode *kept = call->getMetadata(KeepsMetadata);
            kept != nullptr &&
            llvm::any_of(kept->operands(), [&](const llvm::MDOperand &each) {
              return llvm::mdconst::extract<llvm::ConstantInt>(each)
                         ->getZExtValue() == index;
            }))
          return true;
        const FunctionBounds *table = calleeBounds(module, *call);
        const auto row =
            call->getCalledFunction() == nullptr
                ? std::nullopt
                : libraryRow(module,
                             libraryName(call->getCalledFunction()->getName()),
                             call->arg_size());
        // (What a library's function reads of its `...`, it does not keep.)
        if (index >= call->getFunctionType()->getNumParams() && row)
          continue;
        // RFC 0070 §4: a block that refers to the local, which goes on.
        if (row && row->entry != nullptr && row->entry->resultOver &&
            row->rowArgument(index) ==
                static_cast<int>(*row->entry->resultOver))
          derive(call, /*holder=*/true);
        if (table != nullptr && !table->parameters.empty()) {
          // An argument the table cannot place may escape.
          const auto source = sourceParameter(*call, index, table->parameters);
          if (!source || table->parameters[*source].escapes)
            return true;
          // (What takes the block may keep it, and with it the address.)
          if (table->parameters[*source].owned && holders.contains(value))
            return true;
          if (table->parameters[*source].lifetimeBound)
            derive(call, table->result.owned);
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

/// The name of `alloca` in the source: a parameter's without Clang's
/// suffix, "" for a temporary.
static llvm::StringRef sourceName(const llvm::AllocaInst &alloca) {
  llvm::StringRef name = alloca.getName();
  name.consume_back(".addr");
  return name.contains('.') ? "" : name;
}

/// Whether nothing happens at `instruction` that could tell when a scope
/// that ends before it, `ended`'s, ended: the end of another, a load of
/// another local or arithmetic. (A load through a pointer could: it may
/// read `ended`.)
static bool quiet(const llvm::Instruction &instruction,
                  const llvm::Value *ended) {
  const auto own = [&](const llvm::Value *pointer) {
    const llvm::Value *at = llvm::getUnderlyingObject(pointer);
    return at != ended && llvm::isa<llvm::AllocaInst>(at);
  };
  if (const auto *load = llvm::dyn_cast<llvm::LoadInst>(&instruction))
    return own(load->getPointerOperand());
  if (const auto *intrinsic = llvm::dyn_cast<llvm::IntrinsicInst>(&instruction))
    return intrinsic->isLifetimeStartOrEnd() ||
           intrinsic->isDebugOrPseudoInst() ||
           (llvm::isa<llvm::MemTransferInst>(intrinsic) &&
            own(llvm::cast<llvm::MemTransferInst>(intrinsic)->getRawSource()));
  // (RFC 0054 §1.3: the records of the frame's locals end too.)
  if (const auto *call = llvm::dyn_cast<llvm::CallInst>(&instruction);
      call != nullptr && call->getCalledFunction() != nullptr &&
      call->getCalledFunction()->getName() == "__weavec_rt_frame_pop")
    return true;
  return !llvm::isa<llvm::CallBase, llvm::StoreInst, llvm::AtomicRMWInst,
                    llvm::AtomicCmpXchgInst, llvm::FenceInst>(instruction) &&
         (!instruction.isTerminator() ||
          llvm::isa<llvm::ReturnInst, llvm::UncondBrInst, llvm::SwitchInst,
                    llvm::CondBrInst>(instruction));
}

/// Where the code from `at` goes when it does nothing before the function
/// returns: every path of it (`All`), some (`Some`: the switch of a cleanup
/// that a `return` shares with the scope's other exits), or none.
namespace {
enum class Returns : std::uint8_t { None, Some, All };
} // namespace
static Returns returnsFrom(const llvm::Instruction &at,
                           const llvm::Value *ended, unsigned depth = 0) {
  if (depth > 8)
    return Returns::None;
  for (const llvm::Instruction *next = &at; next != nullptr;
       next = next->getNextNode()) {
    if (!quiet(*next, ended))
      return Returns::None;
    if (!next->isTerminator())
      continue;
    if (llvm::isa<llvm::ReturnInst>(next))
      return Returns::All;
    bool all = true;
    bool some = false;
    for (const llvm::BasicBlock *successor : llvm::successors(next)) {
      const Returns each = returnsFrom(successor->front(), ended, depth + 1);
      all = all && each == Returns::All;
      some = some || each != Returns::None;
    }
    if (!some)
      return Returns::None;
    return all ? Returns::All : Returns::Some;
  }
  return Returns::None;
}

/// A local placed on the heap is released where its scope ends. On the way
/// to a `return` that is the return itself, so that a result that points to
/// the local is compared with a block that is still its own (`leaves`): the
/// end of the scope `end` is moved to the paths that go on, when some only
/// return.
static void endAtReturns(llvm::IntrinsicInst &end, unsigned depth = 0) {
  const llvm::Value *ended = end.getArgOperand(0)->stripPointerCasts();
  const Returns returns = returnsFrom(*end.getNextNode(), ended);
  if (returns == Returns::None || depth > 8)
    return;
  if (returns == Returns::All) {
    end.eraseFromParent();
    return;
  }
  llvm::Instruction *branch = end.getParent()->getTerminator();
  llvm::SmallPtrSet<llvm::BasicBlock *, 4> seen;
  llvm::SmallVector<llvm::BasicBlock *, 4> successors(llvm::successors(branch));
  for (llvm::BasicBlock *successor : successors) {
    if (!seen.insert(successor).second ||
        returnsFrom(successor->front(), ended) == Returns::All)
      continue;
    // (Two edges of a switch to one block stay one.)
    llvm::BasicBlock *before = llvm::BasicBlock::Create(
        end.getContext(), "", end.getFunction(), successor);
    llvm::IRBuilder<>(before).CreateBr(successor);
    for (llvm::PHINode &phi : successor->phis()) {
      llvm::Value *value = phi.getIncomingValueForBlock(branch->getParent());
      while (phi.getBasicBlockIndex(branch->getParent()) >= 0)
        phi.removeIncomingValue(branch->getParent(),
                                /*DeletePHIIfEmpty=*/false);
      phi.addIncoming(value, before);
    }
    branch->replaceSuccessorWith(successor, before);
    auto *moved = llvm::cast<llvm::IntrinsicInst>(end.clone());
    moved->insertBefore(before->getTerminator()->getIterator());
    if (successor->getSinglePredecessor() != nullptr) {
      moved->moveBefore(successor->getFirstInsertionPt());
      endAtReturns(*moved, depth + 1);
    }
  }
  end.eraseFromParent();
}

namespace {

/// What the results of a function say of its locals placed on the heap
/// (RFC 0041 §6): one that points to a local is `stack-escape`, in both
/// builds.
class Results {
public:
  Results(ModuleContext &module, llvm::Function &function)
      : module(module), function(function) {
    for (llvm::BasicBlock &block : function)
      if (auto *ret = llvm::dyn_cast<llvm::ReturnInst>(block.getTerminator()))
        returns.push_back(ret);
  }

  /// Before `alloca` is replaced: for each return, whether its result was
  /// made from the local's address, which a scope that ended may no longer
  /// say (null: it was not).
  llvm::SmallVector<llvm::Value *, 4> madeFrom(llvm::AllocaInst &alloca) {
    made.clear();
    made[&alloca] = llvm::ConstantInt::getTrue(module.context);
    llvm::SmallVector<llvm::Value *, 4> out;
    for (const llvm::ReturnInst *ret : returns) {
      llvm::Value *value = ret->getReturnValue();
      llvm::Value *from = value != nullptr && value->getType()->isPointerTy()
                              ? madeOf(value)
                              : nullptr;
      const auto *constant = llvm::dyn_cast_or_null<llvm::ConstantInt>(from);
      out.push_back(constant != nullptr && constant->isZero() ? nullptr : from);
    }
    return out;
  }

  /// Before the block in `slot`, of `bytes`, is released at the return
  /// `index`: the pointers of the result do not point into it.
  void leaves(std::size_t index, llvm::Value *slot, std::uint64_t bytes,
              llvm::Value *derived, llvm::StringRef local) {
    llvm::ReturnInst *ret = returns[index];
    llvm::IRBuilder<> builder(ret);
    llvm::Value *inside = derived;
    // (The local's own address: every return of it is one.)
    const bool always =
        derived != nullptr && llvm::isa<llvm::Constant>(derived);
    llvm::Value *block = nullptr;
    const auto compare = [&](llvm::Value *pointer) {
      if (llvm::isa<llvm::Constant>(pointer))
        return;
      if (block == nullptr)
        block = builder.CreatePtrToInt(builder.CreateLoad(module.ptr, slot),
                                       module.i64);
      llvm::Value *in = builder.CreateAnd(
          builder.CreateICmpULT(
              builder.CreateSub(builder.CreatePtrToInt(pointer, module.i64),
                                block),
              llvm::ConstantInt::get(module.i64, bytes)),
          builder.CreateIsNotNull(block));
      inside = inside != nullptr ? builder.CreateOr(inside, in) : in;
    };
    llvm::Value *value = ret->getReturnValue();
    if (!always && value != nullptr && value->getType()->isPointerTy())
      compare(value);
    // A struct's pointers, wherever the ABI returns it.
    else if (!always)
      for (const std::uint64_t offset : resultPointers()) {
        if (value != nullptr) {
          if (llvm::Value *pointer = wordAt(builder, value, offset))
            compare(pointer);
          continue;
        }
        for (llvm::Argument &argument : function.args())
          if (argument.hasStructRetAttr())
            compare(builder.CreateLoad(module.ptr,
                                       builder.CreateConstInBoundsGEP1_64(
                                           module.i8, &argument, offset)));
      }
    if (inside == nullptr)
      return;
    llvm::Instruction *then = llvm::SplitBlockAndInsertIfThen(
        inside, ret->getIterator(), /*Unreachable=*/false,
        llvm::MDBuilder(module.context).createUnlikelyBranchWeights());
    llvm::IRBuilder<> slow(then);
    slow.CreateCall(
        module.runtime("local_escape",
                       llvm::FunctionType::get(
                           llvm::Type::getVoidTy(module.context),
                           {module.ptr, module.ptr, module.ptr}, false)),
        {module.text(llvm::demangle(function.getName())), module.text(local),
         module.site(ret->getDebugLoc(), 0)});
  }

  [[nodiscard]] std::size_t count() const { return returns.size(); }

private:
  ModuleContext &module;
  llvm::Function &function;
  std::vector<llvm::ReturnInst *> returns;
  llvm::DenseMap<const llvm::Value *, llvm::Value *> made;

  /// An `i1`: whether `value` is made from the local's address by
  /// arithmetic, on the path that ran.
  llvm::Value *madeOf(llvm::Value *value) {
    if (const auto found = made.find(value); found != made.end())
      return found->second;
    llvm::Value *no = llvm::ConstantInt::getFalse(module.context);
    made[value] = no;
    if (auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(value))
      return made[value] = madeOf(gep->getPointerOperand());
    if (const auto *call = llvm::dyn_cast<llvm::CallInst>(value);
        call != nullptr && checkedObject(*call))
      return made[value] = madeOf(call->getArgOperand(0));
    if (auto *select = llvm::dyn_cast<llvm::SelectInst>(value)) {
      llvm::Value *yes = madeOf(select->getTrueValue());
      llvm::Value *otherwise = madeOf(select->getFalseValue());
      if (yes == no && otherwise == no)
        return no;
      return made[value] = llvm::IRBuilder<>(select).CreateSelect(
                 select->getCondition(), yes, otherwise);
    }
    if (auto *phi = llvm::dyn_cast<llvm::PHINode>(value)) {
      llvm::PHINode *own = llvm::IRBuilder<>(phi).CreatePHI(
          llvm::Type::getInt1Ty(module.context), phi->getNumIncomingValues());
      made[value] = own;
      for (unsigned i = 0; i < phi->getNumIncomingValues(); ++i)
        own->addIncoming(madeOf(phi->getIncomingValue(i)),
                         phi->getIncomingBlock(i));
      return own;
    }
    return no;
  }

  /// Where the function's result, a struct, has pointers.
  [[nodiscard]] llvm::ArrayRef<std::uint64_t> resultPointers() const {
    llvm::StringRef name = function.getName();
    name.consume_back(".weavec.safe");
    const auto found = module.options.safe->resultPointers.find(name);
    if (found == module.options.safe->resultPointers.end())
      return {};
    return found->second;
  }

  /// The pointer at byte `offset` of `value`, a struct as the ABI returns it
  /// (its memory's layout): one of its pointers, or a word of the integers
  /// that hold it (AArch64's `[2 x i64]`). Null if it has none there.
  llvm::Value *wordAt(llvm::IRBuilder<> &builder, llvm::Value *value,
                      std::uint64_t offset) const {
    llvm::Type *type = value->getType();
    if (type->isPointerTy())
      return offset == 0 ? value : nullptr;
    if (auto *structure = llvm::dyn_cast<llvm::StructType>(type)) {
      const llvm::StructLayout *layout =
          module.layout.getStructLayout(structure);
      if (offset >= layout->getSizeInBytes().getFixedValue())
        return nullptr;
      const unsigned index = layout->getElementContainingOffset(offset);
      return wordAt(builder, builder.CreateExtractValue(value, index),
                    offset - layout->getElementOffset(index).getFixedValue());
    }
    if (const auto *array = llvm::dyn_cast<llvm::ArrayType>(type)) {
      const std::uint64_t stride =
          module.layout.getTypeAllocSize(array->getElementType())
              .getFixedValue();
      if (stride == 0 || offset / stride >= array->getNumElements())
        return nullptr;
      return wordAt(builder,
                    builder.CreateExtractValue(
                        value, static_cast<unsigned>(offset / stride)),
                    offset % stride);
    }
    if (!type->isIntegerTy() || type->getIntegerBitWidth() < (offset + 8) * 8)
      return nullptr;
    return builder.CreateIntToPtr(
        builder.CreateTrunc(builder.CreateLShr(value, offset * 8), module.i64),
        module.ptr);
  }
};

} // namespace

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

  // Safe C: a result does not point to the local.
  Results results(module, function);
  llvm::SmallVector<llvm::Value *, 4> made;
  if (!module.options.safe->cxx)
    made = results.madeFrom(alloca);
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
  const auto *length = llvm::dyn_cast<llvm::ConstantInt>(alloca.getArraySize());
  const std::uint64_t bytes =
      (length != nullptr ? length->getZExtValue() : 1) *
      module.layout.getTypeAllocSize(alloca.getAllocatedType()).getFixedValue();
  for (std::size_t i = 0; i < made.size(); ++i)
    results.leaves(i, slot, std::max<std::uint64_t>(bytes, 1), made[i],
                   sourceName(alloca));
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
      sourceArguments(function, table->parameters).size() !=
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
  // RFC 0056 §6: the body takes the bounds its safe callers hold; the entry
  // holds none.
  const std::size_t held = heldParameters(*table).size();
  llvm::Function *body =
      held != 0 ? addHeld(module, function, held) : &function;
  if (const llvm::DISubprogram *subprogram = body->getSubprogram()) {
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
  if (external && linksBodies(module))
    llvm::GlobalAlias::create(llvm::GlobalValue::ExternalLinkage,
                              linkName(name, *table, *entry->getFunctionType()),
                              body)
        ->setVisibility(llvm::GlobalValue::HiddenVisibility);
  const llvm::DebugLoc location = functionLocation(*entry);
  llvm::IRBuilder<> builder(
      llvm::BasicBlock::Create(module.context, "entry", entry));
  builder.SetCurrentDebugLocation(location);
  llvm::SmallVector<llvm::Value *, 8> arguments;
  for (llvm::Argument &argument : entry->args())
    arguments.push_back(&argument);
  if (held != 0)
    arguments.push_back(noneHeld(module, held));
  llvm::CallInst *call = builder.CreateCall(body, arguments);
  call->setCallingConv(body->getCallingConv());
  call->setAttributes(body->getAttributes());
  if (call->getType()->isVoidTy())
    builder.CreateRetVoid();
  else
    builder.CreateRet(call);
  builder.SetInsertPoint(call);
  arguments = sourceArguments(*entry, table->parameters);
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    const PointerBounds &parameter = table->parameters[i];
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
  std::vector<llvm::IntrinsicInst *> ends;
  for (llvm::AllocaInst *alloca : outliving)
    for (llvm::User *user : alloca->users())
      if (auto *intrinsic = llvm::dyn_cast<llvm::IntrinsicInst>(user);
          intrinsic != nullptr &&
          intrinsic->getIntrinsicID() == llvm::Intrinsic::lifetime_end)
        ends.push_back(intrinsic);
  for (llvm::IntrinsicInst *end : ends)
    endAtReturns(*end);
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

/// The steps that are looked through from a pointer to its root.
constexpr std::size_t MaxSteps = 32;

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
    std::vector<llvm::CallBase *> calls;
    std::vector<llvm::CallBase *> linked;
    std::vector<llvm::StoreInst *> stores;
    std::vector<llvm::ReturnInst *> returns;
    for (llvm::Instruction &instruction : llvm::instructions(function)) {
      if (auto *call = llvm::dyn_cast<llvm::CallInst>(&instruction)) {
        const auto marker = ModuleContext::markerOf(*call);
        if (marker == MarkerGuard || marker == MarkerRange)
          markers.push_back(call);
        else if (marker == MarkerString)
          strings.push_back(call);
      }
      // (A call that may throw into a cleanup is an invoke.)
      if (auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction);
          call != nullptr && !llvm::isa<llvm::CallBrInst>(call))
        if (const llvm::Function *callee = call->getCalledFunction();
            callee != nullptr) {
          if (callee->hasFnAttribute(EntryAttribute) || typedElsewhere(*callee))
            calls.push_back(call);
          else if (linkedElsewhere(*callee, *call))
            linked.push_back(call);
        }
      if (auto *store = llvm::dyn_cast<llvm::StoreInst>(&instruction))
        stores.push_back(store);
      if (auto *ret = llvm::dyn_cast<llvm::ReturnInst>(&instruction))
        returns.push_back(ret);
    }
    findFills();
    // RFC 0056 §2: the arrivals whose bound is needed are roots.
    findArrivals();
    validateParameters();
    findElements(markers);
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
    callPlain();
    if (!module.verify())
      guardLarge();
    {
      for (llvm::CallInst *marker : strings)
        boundString(*marker);
      for (llvm::StoreInst *store : stores)
        convertStore(*store);
      for (llvm::ReturnInst *ret : returns)
        convertReturn(*ret);
    }
    // RFC 0056 §5: what the library's calls access through found pointers.
    boundLibraryCalls();
    // (B3): before the calls are redirected.
    leaveCalls();
    for (llvm::CallBase *call : calls)
      callBody(*call);
    for (llvm::CallBase *call : linked)
      callLinked(*call);
    inHand();
    placeQuestions();
  }

  /// RFC 0050, amendment 13: a function that is not safe, of a fast unit (an
  /// inline function of `<ctype.h>`, which safe code calls): an index into a
  /// table of the library's is compared with the table's extent, and the
  /// pointer to the table is there.
  void runTables() {
    std::vector<llvm::CallInst *> markers;
    for (llvm::Instruction &instruction : llvm::instructions(function))
      if (auto *call = llvm::dyn_cast<llvm::CallInst>(&instruction);
          call != nullptr && ModuleContext::markerOf(*call) == MarkerGuard)
        markers.push_back(call);
    for (llvm::CallInst *marker : markers) {
      const llvm::Value *pointer = marker->getArgOperand(0);
      if (libraryTable(llvm::getUnderlyingObject(pointer)))
        bound(*marker);
      else if (tableNamed(pointer))
        removeMarker(*marker,
                     *llvm::cast<llvm::ConstantInt>(marker->getArgOperand(2)),
                     *llvm::cast<llvm::ConstantInt>(marker->getArgOperand(4)));
    }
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
        held =
            (param.access == core::LibraryParam::Access::Read ||
             param.access == core::LibraryParam::Access::None) &&
            param.effect == core::LibraryParam::Effect::Borrow &&
            (param.string || (param.bytes && measures(*param.bytes, i))) &&
            (stringLike(call->getArgOperand(i)) || scanned.contains({call, i}));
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
  /// Amendment 29: the calls of a header's own definition of a function that
  /// copies or fills bytes, each with its row and the guards before it.
  struct Fill {
    llvm::CallInst *call = nullptr;
    const core::LibraryEntry *row = nullptr;
    unsigned length = 0;
    llvm::SmallVector<llvm::WeakTrackingVH, 2> guards;
  };
  std::vector<Fill> fills;

  /// RFC 0048 amendment 29: glibc's fortified `memcpy` is a function in its
  /// header, whose own guards would stand in the caller beside the caller's
  /// comparisons.
  void findFills() {
    if (!shadowless(module) || module.verify() || module.options.safe->full)
      return;
    llvm::SmallVector<llvm::WeakTrackingVH, 2> before;
    for (llvm::Instruction &instruction : llvm::instructions(function)) {
      if (&instruction == &instruction.getParent()->front())
        before.clear();
      auto *call = llvm::dyn_cast<llvm::CallInst>(&instruction);
      const llvm::Function *callee =
          call == nullptr ? nullptr : call->getCalledFunction();
      if (callee == nullptr || llvm::isa<llvm::IntrinsicInst>(call))
        continue;
      if (ModuleContext::markerOf(*call)) {
        before.emplace_back(call);
        continue;
      }
      if (std::optional<Fill> fill = fillOf(*call)) {
        fill->guards = before;
        fills.push_back(std::move(*fill));
      }
      before.clear();
    }
  }

  /// `call`, if it writes as many bytes as an argument says into its first
  /// argument, which it returns, and those are copies or one value.
  std::optional<Fill> fillOf(llvm::CallInst &call) const {
    const llvm::Function &callee = *call.getCalledFunction();
    llvm::StringRef name = libraryName(callee.getName());
    if (!name.consume_back(".inline") || callee.isDeclaration())
      return std::nullopt;
    const std::optional<core::LibraryMatch> match =
        libraryRow(module, name, call.arg_size());
    if (!match || match->entry == nullptr || match->alias != nullptr)
      return std::nullopt;
    const core::LibraryEntry &row = *match->entry;
    const std::optional<core::LibTerm> bytes =
        row.params.empty() ? std::nullopt : row.params.front().bytes;
    if (row.wrapper || !row.resultIsArgument || !(row.copies || row.fills) ||
        !bytes || bytes->kind != core::LibTerm::Kind::Argument ||
        (row.fills && row.fills->kind != core::LibTerm::Kind::Argument))
      return std::nullopt;
    return Fill{.call = &call, .row = &row, .length = bytes->arg, .guards = {}};
  }

  /// Those whose guards all became comparisons are the operation itself.
  void callPlain() {
    for (const Fill &fill : fills) {
      if (llvm::any_of(fill.guards, [](const llvm::WeakTrackingVH &guard) {
            const auto *left = llvm::dyn_cast_or_null<llvm::CallInst>(
                static_cast<llvm::Value *>(guard));
            const auto marker =
                left == nullptr ? std::nullopt : ModuleContext::markerOf(*left);
            return marker == MarkerGuard || marker == MarkerRange;
          }))
        continue;
      llvm::IRBuilder<> builder(fill.call);
      llvm::Value *into = fill.call->getArgOperand(0);
      llvm::Value *length = fill.call->getArgOperand(fill.length);
      const llvm::MaybeAlign unknown;
      if (fill.row->fills)
        builder.CreateMemSet(
            into,
            builder.CreateTrunc(fill.call->getArgOperand(fill.row->fills->arg),
                                module.i8),
            length, unknown);
      else if (llvm::Value *from = fill.call->getArgOperand(*fill.row->copies);
               fill.row->disjoint.empty())
        builder.CreateMemMove(into, unknown, from, unknown, length);
      else
        builder.CreateMemCpy(into, unknown, from, unknown, length);
      fill.call->replaceAllUsesWith(into);
      fill.call->eraseFromParent();
    }
  }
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
  /// Guards of an element of an array in an object that is believed.
  llvm::DenseSet<const llvm::CallInst *> inObjects;
  llvm::MapVector<llvm::CallInst *, llvm::Value *> inLarge;
  /// Accesses through a string that `strlen` measured where they are.
  llvm::DenseMap<const llvm::CallInst *, llvm::CallInst *> measured;
  llvm::DenseMap<const llvm::CallInst *, Bounds> lengths;
  /// The branches on an `i1` phi (a `&&` or `||`).
  llvm::SmallVector<const llvm::CondBrInst *, 8> phiBranches;
  /// RFC 0056 §2: the function's arrivals (a parameter, a load, a call's
  /// result with no declared bound) with the index of their record in
  /// SafeUnit::arrivals, in the function's order; those whose bound is
  /// needed, which are roots (isRoot); and each question asked, with the
  /// values made of its answer.
  llvm::DenseMap<const llvm::Value *, unsigned> arrivalOf;
  std::vector<llvm::Value *> arrived;
  llvm::DenseSet<const llvm::Value *> foundRoots;
  /// The question records, by the arrival's index in the unit's table (and
  /// whether it is declared a string).
  llvm::DenseMap<unsigned, llvm::Constant *> records;
  struct Question {
    llvm::CallInst *call = nullptr;
    llvm::SmallVector<llvm::Instruction *, 4> answer;
    /// Where the pointer arrived: the question stays inside the loops that
    /// contain it.
    llvm::BasicBlock *arrival = nullptr;
  };
  std::vector<Question> questions;
  /// The question's record, by the low bound of its answer: a failed
  /// comparison names it.
  llvm::DenseMap<const llvm::Value *, llvm::Constant *> questionOf;
  /// Amendment 64: the size of the elements it was asked for, by the same.
  llvm::DenseMap<const llvm::Value *, std::uint64_t> foundElements;
  /// The pointers given the bounds of the one object they are believed to
  /// point to (singleBounds): not bounds a callee is passed (§6).
  llvm::DenseSet<const llvm::Value *> singles;
  /// §5: the string arguments of library calls that were found to end
  /// inside their found bounds before the call.
  llvm::DenseSet<std::pair<const llvm::CallBase *, unsigned>> scanned;
  /// §6: the elements of this body's `held` array that it read.
  llvm::DenseMap<const llvm::Value *, std::pair<llvm::Value *, llvm::Value *>>
      heldOf;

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

  /// RFC 0056 amendment 60: a function that another file defines, safe or not.
  bool linkedElsewhere(const llvm::Function &callee,
                       const llvm::CallBase &call) const {
    if (!linksBodies(module) || !callee.isDeclaration() || callee.isVarArg() ||
        callee.isIntrinsic() ||
        ModuleContext::isRuntimeName(callee.getName()) ||
        call.isMustTailCall() ||
        call.hasFnAttr(llvm::Attribute::ReturnsTwice) ||
        call.getFunctionType() != callee.getFunctionType() ||
        libraryRow(module, libraryName(callee.getName()), call.arg_size()))
      return false;
    const FunctionBounds *bounds = module.options.safe->find(callee.getName());
    return bounds != nullptr && hasTypedBody(*bounds);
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
        sourceArguments(function, table->parameters);
    llvm::IRBuilder<> builder(entryPoint());
    builder.SetCurrentDebugLocation(location);
    const bool body = function.hasFnAttribute(BodyAttribute);
    for (std::size_t i = 0; i < arguments.size(); ++i) {
      const PointerBounds &bounds = table->parameters[i];
      llvm::Value *pointer = arguments[i];
      if (!pointer->getType()->isPointerTy())
        continue;
      // RFC 0056 §2: a parameter whose bound is needed is asked about.
      if (foundRoots.contains(pointer))
        continue;
      // RFC 0042: a typed body believes what its entry or its typed
      // callers checked: a single pointer's object, a string.
      if (body && believedSingle(bounds)) {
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
    singles.insert(pointer);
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

  /// RFC 0056 amendment 49: whether a member with no count is not believed
  /// to point to an object.
  static bool isPosition(const FieldBounds &field) {
    return field.kind == FieldBounds::Kind::Single &&
           (field.flags & FieldBounds::Position) != 0;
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
      return field->field.elementSize > 0 && !isPosition(field->field)
                 ? field
                 : nullptr;
    if (field->field.kind == FieldBounds::Kind::Counted &&
        module.typedState.countAt.contains(load))
      return field;
    return nullptr;
  }

  /// RFC 0057 §4.2: the extent of the library's table `value`, a pointer
  /// loaded from what a row's `ptr:table(M, N)` result points to, is into.
  static std::optional<core::LibTable> libraryTable(const llvm::Value *value) {
    const auto *load = llvm::dyn_cast<llvm::LoadInst>(value);
    return load != nullptr && load->getType()->isPointerTy()
               ? tableNamed(load->getPointerOperand())
               : std::nullopt;
  }

  /// The table that what `value`, a call's result, points to points into.
  static std::optional<core::LibTable> tableNamed(const llvm::Value *value) {
    const auto *call = llvm::dyn_cast<llvm::CallInst>(value);
    const llvm::Function *callee =
        call != nullptr ? call->getCalledFunction() : nullptr;
    if (callee == nullptr || !callee->isDeclarationForLinker())
      return std::nullopt;
    const std::optional<core::LibraryMatch> match =
        core::LibrarySpec::shipped().lookup(libraryName(callee->getName()),
                                            call->arg_size());
    return match && match->entry != nullptr ? match->entry->resultTable
                                            : std::nullopt;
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
    if (known.contains(value) || foundRoots.contains(value) ||
        llvm::isa<llvm::ConstantPointerNull, llvm::UndefValue>(value))
      return true;
    if (const auto *alloca = llvm::dyn_cast<llvm::AllocaInst>(value))
      return alloca->getAllocatedType()->isSized();
    if (llvm::isa<llvm::GlobalVariable>(value))
      return globalSize(value).has_value();
    if (boundedField(value) != nullptr || libraryTable(value))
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
          sourceArguments(*call, callee->parameters).size() !=
              callee->parameters.size())
        return false;
      return callee->result.kind == PointerBounds::Kind::Counted ||
             believedSingle(callee->result);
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
    if (foundRoots.contains(value))
      return known[value] = ask(value);
    if (auto *global = llvm::dyn_cast<llvm::GlobalVariable>(value)) {
      const std::uint64_t size = globalSize(global).value_or(0);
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
    if (const std::optional<core::LibTable> extent = libraryTable(value)) {
      llvm::IRBuilder<> builder(
          llvm::cast<llvm::LoadInst>(value)->getNextNode());
      return known[value] = {
                 .lo = builder.CreateGEP(
                     module.i8, value,
                     llvm::ConstantInt::getSigned(
                         module.i64,
                         -static_cast<std::int64_t>(extent->below))),
                 .hi = builder.CreateGEP(
                     module.i8, value,
                     llvm::ConstantInt::get(module.i64, extent->from))};
    }
    if (const TypedField *field = boundedField(value))
      return known[value] =
                 fieldBounds(*llvm::cast<llvm::LoadInst>(value), field->field);
    if (!isRoot(value)) {
      if (auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(value)) {
        // RFC 0056: a member of the first object of a pointer whose bound
        // was found is inside that object, which is believed as it is with
        // no found bound: an index of the member stays in the struct.
        llvm::Value *from = gep->getPointerOperand();
        if (const auto first = constantSizes.find(from); entersFound(*gep)) {
          auto *at = llvm::dyn_cast<llvm::Instruction>(from);
          llvm::IRBuilder<> builder(at != nullptr ? at->getNextNode()
                                                  : entryPoint());
          llvm::Value *hi = builder.CreateGEP(
              module.i8, from,
              llvm::ConstantInt::get(module.i64, first->second.bytes));
          if (first->second.bytes > NullPage)
            hi = builder.CreateSelect(builder.CreateIsNull(from), from, hi);
          return known[value] = {.lo = from, .hi = hi};
        }
        return known[value] = boundsOf(from);
      }
      if (auto *phi = llvm::dyn_cast<llvm::PHINode>(value)) {
        // RFC 0056: a pointer stepped in a loop has its one root's bound,
        // which a failed comparison names, and which its elements are
        // compared with (amendment 64).
        if (llvm::Value *only = onlyRoot(phi))
          return known[value] = boundsOf(only);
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
      if (*size != 0)
        constantSizes[value] = {.bytes = *size, .mayBeNull = true};
      return known[value] = {.lo = call,
                             .hi = builder.CreateGEP(module.i8, call,
                                                     checkedExtent(*call))};
    }
    llvm::Value *bytes = nullptr;
    const FunctionBounds *callee = calleeBounds(module, *call);
    const llvm::SmallVector<llvm::Value *, 8> arguments =
        callee != nullptr ? sourceArguments(*call, callee->parameters)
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
    } else if (callee == nullptr) {
      // (`rooted` accepts no other call: it would have no bytes.)
      bytes = llvm::ConstantInt::get(module.i64, 0);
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
  /// s++)`), or by what a library call says of the same string. A step
  /// whose use no test covers is not one: the accesses through it keep
  /// their guards. Also the accesses that `strlen` of their string measured.
  void findStrings(llvm::ArrayRef<llvm::CallInst *> markers) {
    for (llvm::Instruction &instruction : llvm::instructions(function)) {
      if (auto *load = llvm::dyn_cast<llvm::LoadInst>(&instruction)) {
        const TypedField *field =
            load->getType()->isPointerTy()
                ? typedFieldOf(module, load->getPointerOperand())
                : nullptr;
        if (field != nullptr && !field->count &&
            field->field.kind == FieldBounds::Kind::NullTerminated &&
            !foundRoots.contains(load))
          stringRoots.insert(load);
      } else if (auto *call = llvm::dyn_cast<llvm::CallInst>(&instruction)) {
        const llvm::Function *callee = call->getCalledFunction();
        const FunctionBounds *bounds = calleeBounds(module, *call);
        if (callee != nullptr && bounds != nullptr && typedCallee(*callee) &&
            bounds->result.kind == PointerBounds::Kind::NullTerminated &&
            !foundRoots.contains(call))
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
          if (gep->getPointerOperand() != value)
            continue;
          if (!stepsWithin(*gep)) {
            if (!gep->accumulateConstantOffset(module.layout, offset) ||
                offset.isNegative() ||
                offset.getZExtValue() > (shadowless(module) ? 32U : 8U))
              continue;
            steps[gep] = offset.getZExtValue();
          }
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
      if (ModuleContext::markerOf(*marker) == MarkerGuard &&
          stringValues.contains(marker->getArgOperand(0)))
        continue;
      if (llvm::CallInst *length = measurement(*marker, info, tree))
        measured[marker] = length;
    }
    // (Last: the checks split blocks.)
    for (llvm::GetElementPtrInst *gep : unchecked)
      if (stringValues.contains(gep))
        checkStep(*gep, steps.lookup(gep));
  }

  /// Whether `call` is the length of the string at `pointer`: `strlen`
  /// itself, or the string marker GuardInsert made of it.
  static bool lengthOf(const llvm::CallInst &call, const llvm::Value *pointer,
                       const llvm::TargetLibraryInfo &info) {
    if (call.arg_size() == 0 || call.getArgOperand(0) != pointer)
      return false;
    if (ModuleContext::markerOf(call) == MarkerString) {
      const auto *max =
          llvm::dyn_cast<llvm::ConstantInt>(call.getArgOperand(1));
      return max != nullptr && max->isAllOnesValue();
    }
    llvm::LibFunc function{};
    return call.getCalledFunction() != nullptr &&
           info.getLibFunc(*call.getCalledFunction(), function) &&
           function == llvm::LibFunc_strlen;
  }

  /// The `strlen` before `marker` of the one string position its pointer is
  /// made from, by any steps, phis and selects; null if there is none. A
  /// phi's value is made from the position's last value only where the
  /// position dominates the phi.
  llvm::CallInst *measurement(const llvm::CallInst &marker,
                              const llvm::TargetLibraryInfo &info,
                              const llvm::DominatorTree &tree) const {
    llvm::CallInst *length = nullptr;
    llvm::SmallVector<const llvm::Instruction *, 4> joins;
    llvm::SmallVector<llvm::Value *, 8> work{marker.getArgOperand(0)};
    llvm::SmallPtrSet<const llvm::Value *, 8> seen{work.front()};
    while (!work.empty()) {
      llvm::Value *next = work.pop_back_val();
      if (length != nullptr && next == length->getArgOperand(0))
        continue;
      if (stringValues.contains(next)) {
        llvm::CallInst *found = nullptr;
        for (llvm::User *user : next->users())
          if (auto *call = llvm::dyn_cast<llvm::CallInst>(user);
              call != nullptr && lengthOf(*call, next, info) &&
              tree.dominates(call, &marker))
            found = call;
        if (found != nullptr) {
          if (length != nullptr)
            return nullptr;
          length = found;
          continue;
        }
      }
      llvm::SmallVector<llvm::Value *, 4> from;
      if (auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(next)) {
        from.push_back(gep->getPointerOperand());
      } else if (auto *phi = llvm::dyn_cast<llvm::PHINode>(next)) {
        from.append(phi->value_op_begin(), phi->value_op_end());
        joins.push_back(phi);
      } else if (auto *select = llvm::dyn_cast<llvm::SelectInst>(next)) {
        from.append({select->getTrueValue(), select->getFalseValue()});
      } else {
        return nullptr;
      }
      for (llvm::Value *each : from)
        if (seen.insert(each).second)
          work.push_back(each);
    }
    if (length == nullptr ||
        !llvm::all_of(joins, [&](const llvm::Instruction *join) {
          return tree.dominates(length->getArgOperand(0), join);
        }))
      return nullptr;
    return length;
  }

  /// Whether `gep` steps from its string position by what a library call
  /// says of that very string (`s + strcspn(s, ",")`): not past its
  /// terminator, by the call's row.
  static bool stepsWithin(const llvm::GetElementPtrInst &gep) {
    const auto *call =
        gep.getNumIndices() == 1 && gep.getSourceElementType()->isIntegerTy(8)
            ? llvm::dyn_cast<llvm::CallInst>(gep.getOperand(1))
            : nullptr;
    if (call == nullptr || call->getCalledFunction() == nullptr)
      return false;
    if (ModuleContext::markerOf(*call) == MarkerString)
      return call->getArgOperand(0) == gep.getPointerOperand();
    if (!call->getCalledFunction()->isDeclarationForLinker())
      return false;
    const std::optional<core::LibraryMatch> match =
        core::LibrarySpec::shipped().lookup(
            libraryName(call->getCalledFunction()->getName()),
            call->arg_size());
    const std::optional<unsigned> string = match && match->entry != nullptr
                                               ? match->entry->stopsWithin()
                                               : std::nullopt;
    if (!string)
      return false;
    const int argument = match->callArgument(*string);
    return argument >= 0 &&
           call->getArgOperand(static_cast<unsigned>(argument)) ==
               gep.getPointerOperand();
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
    if (!stringLike(pointer) && fromFound(pointer)) {
      foundString(marker);
      return;
    }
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
  void callBody(llvm::CallBase &call) {
    const llvm::Function *callee = call.getCalledFunction();
    const FunctionBounds *bounds = tableOf(module, *callee);
    llvm::Function *body = nullptr;
    const std::string name = (callee->getName() + ".weavec.safe").str();
    const llvm::SmallVector<unsigned, 4> slots =
        bounds != nullptr ? heldParameters(*bounds)
                          : llvm::SmallVector<unsigned, 4>{};
    if (callee->hasFnAttribute(EntryAttribute)) {
      body = module.module.getFunction(name);
    } else {
      // RFC 0056 §6: another unit's body takes `held` by the same rule.
      const bool declared = module.module.getFunction(name) != nullptr;
      body = llvm::dyn_cast<llvm::Function>(
          module.module
              .getOrInsertFunction(
                  name,
                  slots.empty()
                      ? callee->getFunctionType()
                      : heldBodyType(module, callee->getFunctionType()),
                  callee->getAttributes())
              .getCallee());
      if (body != nullptr && !declared && !slots.empty())
        describeHeld(module, *body, slots.size());
    }
    if (body == nullptr || bounds == nullptr ||
        body->hasFnAttribute(HeldAttribute) != !slots.empty())
      return;
    // (A `musttail` call stays the caller's tail call: a body that takes
    // `held` has one more parameter than its caller, which has none, so the
    // call keeps the entry, and the callee asks the records.)
    if (call.isMustTailCall() && !slots.empty())
      return;
    const llvm::SmallVector<llvm::Value *, 8> arguments =
        sourceArguments(call, bounds->parameters);
    if (arguments.empty() && !bounds->parameters.empty())
      return;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
      const PointerBounds &parameter = bounds->parameters[i];
      const bool single = believedSingle(parameter);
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
      if (believedSingle(parameter)) {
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
    if (slots.empty()) {
      call.setCalledFunction(body);
      return;
    }
    // RFC 0056 §6: the bounds this function holds for the arguments with
    // no declared bound go with them.
    llvm::SmallVector<llvm::Value *, 8> passed(call.args());
    passed.push_back(heldArray(call, slots, arguments));
    // (A result whose bound is found keeps it: its question is asked after
    // the call it replaces, and what the function knows of it moves.)
    if (foundRoots.contains(&call))
      (void)boundsOf(&call);
    replaceCall(call, *body, passed, nullptr);
  }

  /// A call of `body` with `passed` that does the rest as `call` does, before
  /// `before`.
  static llvm::CallBase *callLike(const llvm::CallBase &call,
                                  llvm::Function &body,
                                  llvm::ArrayRef<llvm::Value *> passed,
                                  llvm::BasicBlock::iterator before) {
    llvm::CallBase *made = nullptr;
    if (const auto *invoke = llvm::dyn_cast<llvm::InvokeInst>(&call)) {
      made = llvm::InvokeInst::Create(
          body.getFunctionType(), &body, invoke->getNormalDest(),
          invoke->getUnwindDest(), passed, "", before);
    } else {
      auto *plain = llvm::CallInst::Create(body.getFunctionType(), &body,
                                           passed, "", before);
      const auto kind = llvm::cast<llvm::CallInst>(call).getTailCallKind();
      // (`held` is in this function's frame.)
      plain->setTailCallKind(passed.size() != call.arg_size() &&
                                     kind == llvm::CallInst::TCK_Tail
                                 ? llvm::CallInst::TCK_None
                                 : kind);
      made = plain;
    }
    made->setCallingConv(call.getCallingConv());
    made->setAttributes(call.getAttributes());
    made->copyMetadata(call);
    made->setDebugLoc(call.getDebugLoc());
    return made;
  }

  /// Makes `call` a call of `body` with `passed`, except where `bad` holds.
  void replaceCall(llvm::CallBase &call, llvm::Function &body,
                   llvm::ArrayRef<llvm::Value *> passed, llvm::Value *bad) {
    llvm::Value *result = nullptr;
    if (bad == nullptr) {
      result = callLike(call, body, passed, call.getIterator());
    } else {
      llvm::MDNode *weights =
          llvm::MDBuilder(module.context).createUnlikelyBranchWeights();
      llvm::CallBase *direct = nullptr;
      auto *own = llvm::cast<llvm::CallBase>(call.clone());
      llvm::BasicBlock *after = nullptr;
      if (auto *invoke = llvm::dyn_cast<llvm::InvokeInst>(&call)) {
        // Both go on to one block, which goes on to where the call did.
        llvm::BasicBlock *from = invoke->getParent();
        llvm::BasicBlock *normal = invoke->getNormalDest();
        after = llvm::BasicBlock::Create(module.context, "", &function, normal);
        llvm::UncondBrInst::Create(normal, after)
            ->setDebugLoc(call.getDebugLoc());
        normal->replacePhiUsesWith(from, after);
        invoke->setNormalDest(after);
        llvm::cast<llvm::InvokeInst>(own)->setNormalDest(after);
        llvm::BasicBlock *first =
            llvm::BasicBlock::Create(module.context, "", &function, after);
        llvm::BasicBlock *second =
            llvm::BasicBlock::Create(module.context, "", &function, after);
        for (llvm::PHINode &phi : invoke->getUnwindDest()->phis()) {
          llvm::Value *value = phi.getIncomingValueForBlock(from);
          phi.replaceIncomingBlockWith(from, first);
          phi.addIncoming(value, second);
        }
        own->insertInto(first, first->end());
        direct = callLike(call, body, passed, second->end());
        llvm::CondBrInst::Create(bad, first, second, from)
            ->setMetadata(llvm::LLVMContext::MD_prof, weights);
      } else {
        llvm::Instruction *otherwise = nullptr;
        llvm::Instruction *at = nullptr;
        llvm::SplitBlockAndInsertIfThenElse(bad, call.getIterator(), &otherwise,
                                            &at, weights);
        own->insertBefore(otherwise->getIterator());
        direct = callLike(call, body, passed, at->getIterator());
        after = call.getParent();
      }
      if (!call.getType()->isVoidTy()) {
        llvm::PHINode *both =
            llvm::PHINode::Create(call.getType(), 2, "", after->begin());
        both->setDebugLoc(call.getDebugLoc());
        both->addIncoming(own, own->getParent());
        both->addIncoming(direct, direct->getParent());
        result = both;
      }
    }
    if (!call.getType()->isVoidTy()) {
      result->takeName(&call);
      call.replaceAllUsesWith(result);
      renamed(&call, result);
    }
    call.eraseFromParent();
  }

  /// RFC 0056 amendment 60: the function that the linker keeps where no file
  /// defines the body of `callee` under `name`: it calls `callee`.
  llvm::Function *forwarder(const llvm::StringRef name, llvm::Function &callee,
                            std::size_t held) {
    if (llvm::Function *made = module.module.getFunction(name))
      return made;
    llvm::FunctionType *type =
        held == 0 ? callee.getFunctionType()
                  : heldBodyType(module, callee.getFunctionType());
    llvm::Function *forward =
        llvm::Function::Create(type, llvm::GlobalValue::WeakAnyLinkage,
                               callee.getAddressSpace(), name, &module.module);
    forward->setVisibility(llvm::GlobalValue::HiddenVisibility);
    forward->setCallingConv(callee.getCallingConv());
    forward->setAttributes(callee.getAttributes());
    forward->addFnAttr(EntryAttribute);
    llvm::IRBuilder<> builder(
        llvm::BasicBlock::Create(module.context, "entry", forward));
    llvm::SmallVector<llvm::Value *, 8> arguments;
    for (llvm::Argument &argument : forward->args())
      if (arguments.size() < callee.arg_size())
        arguments.push_back(&argument);
    llvm::CallInst *call = builder.CreateCall(&callee, arguments);
    call->setCallingConv(callee.getCallingConv());
    call->setAttributes(callee.getAttributes());
    call->setTailCallKind(llvm::CallInst::TCK_Tail);
    if (call->getType()->isVoidTy())
      builder.CreateRetVoid();
    else
      builder.CreateRet(call);
    if (held != 0)
      describeHeld(module, *forward, held);
    return forward;
  }

  /// Whether `value`, passed where a pointer to `bytes` bytes is declared, does
  /// not cover them (and is not null): a condition before `before`, or null
  /// when it does.
  llvm::Value *misses(llvm::Instruction &before, llvm::Value *value,
                      llvm::Value *bytes) {
    if (llvm::isa<llvm::ConstantPointerNull, llvm::UndefValue>(value))
      return nullptr;
    llvm::Value *condition = outside(before, value, bytes, boundsOf(value));
    if (condition == nullptr)
      return nullptr;
    llvm::IRBuilder<> builder(&before);
    builder.SetCurrentDebugLocation(before.getDebugLoc());
    return builder.CreateAnd(condition, builder.CreateIsNotNull(value));
  }

  /// RFC 0056 amendment 60: a call of a function that another file defines goes
  /// to its body, with the bounds held here, where every argument covers what
  /// the declaration says of it; the body is found when the program is linked
  /// (`linkName`). Where one does not, and where this function cannot tell, the
  /// call is the function's own, whose entry looks at the shadow.
  void callLinked(llvm::CallBase &call) {
    llvm::Function *callee = call.getCalledFunction();
    const FunctionBounds *bounds = tableOf(module, *callee);
    const llvm::SmallVector<llvm::Value *, 8> arguments =
        sourceArguments(call, bounds->parameters);
    if (arguments.size() != bounds->parameters.size())
      return;
    const bool cxx = module.options.safe->cxx;
    // (RFC 0048 §2.1: a reference, or what typed memory gave.)
    const auto believed = [&](llvm::Value *pointer) {
      llvm::APInt offset(64, 0);
      const llvm::Value *root = pointer->stripAndAccumulateConstantOffsets(
          module.layout, offset, /*AllowNonInbounds=*/true);
      return cxx && offset.isZero() &&
             (referents.contains(root) ||
              (!rooted(root) && typedPointer(root)));
    };
    for (std::size_t i = 0; i < arguments.size(); ++i) {
      const PointerBounds &parameter = bounds->parameters[i];
      llvm::Value *pointer = arguments[i];
      if (parameter.kind == PointerBounds::Kind::NullTerminated
              ? !stringLike(pointer) && !madeString(pointer, call)
              : (believedSingle(parameter) || validated(parameter)) &&
                    !rooted(pointer) &&
                    !(believedSingle(parameter) && believed(pointer)))
        return;
    }
    llvm::Value *bad = nullptr;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
      const PointerBounds &parameter = bounds->parameters[i];
      llvm::Value *pointer = arguments[i];
      llvm::Value *condition = nullptr;
      if (believedSingle(parameter)) {
        if (!believed(pointer))
          condition =
              misses(call, pointer,
                     llvm::ConstantInt::get(module.i64, parameter.pointeeSize));
      } else if (validated(parameter)) {
        llvm::IRBuilder<> builder(&call);
        builder.SetCurrentDebugLocation(call.getDebugLoc());
        llvm::Value *bytes = bytesOf(parameter, pointer, builder, arguments);
        if (bytes == nullptr)
          return;
        condition = outside(call, pointer, bytes, boundsOf(pointer));
      } else if (parameter.kind == PointerBounds::Kind::NullTerminated) {
        // (The entry says that a string was null.)
        if (!parameter.orNull &&
            !llvm::isKnownNonZero(pointer,
                                  llvm::SimplifyQuery(module.layout, &call)))
          condition = llvm::IRBuilder<>(&call).CreateIsNull(pointer);
      } else if (pointer->getType()->isPointerTy() && stepped(pointer) &&
                 rooted(pointer)) {
        // (Amendment 49: a position stays with its object.)
        condition =
            misses(call, pointer, llvm::ConstantInt::get(module.i64, 0));
      }
      if (condition != nullptr)
        bad = bad == nullptr
                  ? condition
                  : llvm::IRBuilder<>(&call).CreateOr(bad, condition);
    }
    const llvm::SmallVector<unsigned, 4> slots = heldParameters(*bounds);
    llvm::Function *body = forwarder(
        linkName(callee->getName(), *bounds, *callee->getFunctionType()),
        *callee, slots.size());
    llvm::SmallVector<llvm::Value *, 8> passed(call.args());
    if (!slots.empty())
      passed.push_back(heldArray(call, slots, arguments));
    // (What the function knows of the result is known of what replaces it.)
    if (call.getType()->isPointerTy() && rooted(&call))
      (void)boundsOf(&call);
    replaceCall(call, *body, passed, bad);
  }

  /// What the function knows of `from`, which `to` replaces.
  void renamed(llvm::Value *from, llvm::Value *to) {
    const auto set = [&](llvm::DenseSet<const llvm::Value *> &values) {
      if (values.erase(from))
        values.insert(to);
    };
    const auto map = [&](auto &values) {
      if (const auto found = values.find(from); found != values.end()) {
        const auto value = found->second;
        values.erase(found);
        values[to] = value;
      }
    };
    set(foundRoots);
    set(singles);
    set(stringValues);
    set(stringRoots);
    set(referents);
    map(known);
    map(rootable);
    map(constantSizes);
    map(counts);
    map(arrivalOf);
    // (Bounds made from it, a single result's own, name it too.)
    for (auto &[value, bounds] : known) {
      if (bounds.lo == from)
        bounds.lo = to;
      if (bounds.hi == from)
        bounds.hi = to;
    }
  }

  /// §6: whether the function holds a bound for `value` that says how many
  /// objects it points into: declared, known, or found and asked. A pointer
  /// only believed to point to one object is not one (its caller, or the
  /// records, may know more).
  bool holds(llvm::Value *value) {
    if (!value->getType()->isPointerTy() ||
        llvm::isa<llvm::ConstantPointerNull, llvm::UndefValue>(value) ||
        !rooted(value))
      return false;
    (void)boundsOf(value);
    llvm::SmallVector<const llvm::Value *, 8> work{value};
    llvm::SmallPtrSet<const llvm::Value *, 8> seen{value};
    while (!work.empty()) {
      const llvm::Value *next = work.pop_back_val();
      if (singles.contains(next))
        return false;
      if (const auto *made = llvm::dyn_cast<llvm::Instruction>(next);
          made != nullptr && made->getMetadata(BegunBlock) != nullptr)
        return false;
      // (Not isRoot: what it derives from has bounds by now, which it takes
      // from pointers believed to point to one object, on one path or all.)
      if (foundRoots.contains(next))
        continue;
      if (const auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(next);
          gep != nullptr && entersFound(*gep))
        return false;
      for (const llvm::Value *each : derivedFrom(next))
        if (seen.insert(each).second)
          work.push_back(each);
    }
    return true;
  }

  /// The type of the member whose address `value` is, by a GEP that ends at a
  /// field of a structure; null for anything else.
  static llvm::Type *memberType(const llvm::Value *value) {
    const auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(value);
    if (gep == nullptr || gep->getNumIndices() < 2 ||
        !gep->hasAllConstantIndices())
      return nullptr;
    llvm::SmallVector<llvm::Value *, 4> before(gep->idx_begin(),
                                               std::prev(gep->idx_end()));
    const llvm::Type *in = llvm::GetElementPtrInst::getIndexedType(
        gep->getSourceElementType(), before);
    return in != nullptr && in->isStructTy() ? gep->getResultElementType()
                                             : nullptr;
  }

  /// RFC 0056 amendment 60: whether `value` is the address of a member that is
  /// one scalar (no array, nor a structure, whose first member may be one), of
  /// an object that is there: nobody knows of more elements.
  bool oneMember(const llvm::Value *value) const {
    llvm::Type *type = memberType(value);
    if (type == nullptr || !type->isSingleValueType() || type->isVectorTy())
      return false;
    llvm::APInt offset(64, 0);
    const auto found =
        constantSizes.find(value->stripAndAccumulateConstantOffsets(
            module.layout, offset, /*AllowNonInbounds=*/true));
    return found != constantSizes.end() && !offset.isNegative() &&
           offset.getZExtValue() +
                   module.layout.getTypeStoreSize(type).getFixedValue() <=
               std::min(found->second.bytes, NullPage);
  }

  /// §6: the element of this body's own `held` array for its parameter
  /// `value`, read at the function's start; nothing for a parameter with no
  /// element.
  std::optional<std::pair<llvm::Value *, llvm::Value *>>
  ownHeld(const llvm::Value *value) {
    if (const auto found = heldOf.find(value); found != heldOf.end())
      return found->second;
    if (table == nullptr || !function.hasFnAttribute(HeldAttribute) ||
        !llvm::isa<llvm::Argument>(value))
      return std::nullopt;
    const llvm::SmallVector<unsigned, 4> slots = heldParameters(*table);
    const llvm::SmallVector<llvm::Value *, 8> arguments =
        sourceArguments(function, table->parameters);
    for (unsigned slot = 0; slot < slots.size(); ++slot) {
      if (slots[slot] >= arguments.size() || arguments[slots[slot]] != value)
        continue;
      llvm::IRBuilder<> builder(entryPoint());
      builder.SetCurrentDebugLocation(location);
      llvm::ArrayType *type = heldType(module, slots.size());
      llvm::Value *array = std::prev(function.arg_end());
      std::pair<llvm::Value *, llvm::Value *> element;
      element.first = builder.CreateLoad(
          module.i64, builder.CreateConstInBoundsGEP2_32(type, array, 0, slot),
          "weavec.held.low");
      element.second =
          builder.CreateLoad(module.i64,
                             builder.CreateInBoundsGEP(type, array,
                                                       {builder.getInt32(0),
                                                        builder.getInt32(slot),
                                                        builder.getInt32(1)}),
                             "weavec.held.high");
      return heldOf[value] = element;
    }
    return std::nullopt;
  }

  /// §6: the array of the bounds held for the arguments `slots` names of
  /// the call `call`, in this function's frame; the array of zeros when it
  /// holds none.
  llvm::Value *heldArray(llvm::CallBase &call, llvm::ArrayRef<unsigned> slots,
                         llvm::ArrayRef<llvm::Value *> arguments) {
    llvm::SmallVector<std::optional<std::pair<llvm::Value *, llvm::Value *>>, 4>
        elements;
    bool any = false;
    llvm::BasicBlock &start = function.getEntryBlock();
    // What every element is made of is there at the function's start: the
    // array is written once, and not at each call in a loop.
    bool early = call.getParent() != &start;
    const auto atStart = [&](const llvm::Value *value) {
      const auto *made = llvm::dyn_cast<llvm::Instruction>(value);
      return made == nullptr || made->getParent() == &start;
    };
    for (const unsigned slot : slots) {
      llvm::Value *argument =
          slot < arguments.size() ? arguments[slot] : nullptr;
      elements.emplace_back();
      if (argument == nullptr)
        continue;
      if (holds(argument)) {
        const Bounds bounds = boundsOf(argument);
        elements.back() = {bounds.lo, bounds.hi};
      } else if (oneMember(argument)) {
        elements.back() = {argument,
                           llvm::IRBuilder<>(&call).CreateGEP(
                               memberType(argument), argument,
                               llvm::ConstantInt::get(module.i64, 1))};
      } else if (!foundRoots.contains(argument)) {
        // What this function's own caller held for the parameter it passes
        // on as it is.
        elements.back() = ownHeld(argument);
      }
      any = any || elements.back().has_value();
      early = early && (!elements.back() || (atStart(elements.back()->first) &&
                                             atStart(elements.back()->second)));
    }
    if (!any)
      return noneHeld(module, slots.size());
    llvm::ArrayType *type = heldType(module, slots.size());
    llvm::IRBuilder<> entry(&*function.getEntryBlock().getFirstInsertionPt());
    llvm::AllocaInst *array = entry.CreateAlloca(type, nullptr, "weavec.held");
    array->setMetadata(HeldMetadata, llvm::MDNode::get(module.context, {}));
    llvm::IRBuilder<> builder(early ? start.getTerminator() : &call);
    builder.SetCurrentDebugLocation(call.getDebugLoc());
    llvm::Constant *none = llvm::ConstantInt::get(module.i64, 0);
    const auto word = [&](llvm::Value *value) {
      return value->getType()->isPointerTy()
                 ? builder.CreatePtrToInt(value, module.i64)
                 : value;
    };
    for (unsigned slot = 0; slot < slots.size(); ++slot) {
      const auto &element = elements[slot];
      builder.CreateStore(
          element ? word(element->first) : none,
          builder.CreateConstInBoundsGEP2_32(type, array, 0, slot));
      builder.CreateStore(element ? word(element->second) : none,
                          builder.CreateInBoundsGEP(type, array,
                                                    {builder.getInt32(0),
                                                     builder.getInt32(slot),
                                                     builder.getInt32(1)}));
    }
    return array;
  }

  /// An element of an array: `offset` bytes from `from`.
  struct WholeElement {
    llvm::Value *from = nullptr;
    std::int64_t offset = 0;
    std::uint64_t size = 0;
  };

  /// RFC 0056 amendment 64: the element that `width` bytes at `pointer` lie
  /// in, where the pointer steps by whole elements from the root that `low`
  /// is the low bound of: what is asked of one member of `b[i]` is then what
  /// is asked of the next. None for the object at the root itself, whose
  /// block may be shorter than its type.
  std::optional<WholeElement> elementAt(llvm::Value *pointer,
                                        std::uint64_t width,
                                        const llvm::Value *low) const {
    const bool counted = counts.contains(low);
    const std::uint64_t size =
        counted ? counts.lookup(low).elementSize : foundElements.lookup(low);
    if (width == 0 || size <= width ||
        size > std::numeric_limits<std::int32_t>::max())
      return std::nullopt;
    const auto each = static_cast<std::int64_t>(size);
    llvm::APInt constant(64, 0);
    llvm::Value *from = pointer->stripAndAccumulateConstantOffsets(
        module.layout, constant, /*AllowNonInbounds=*/true);
    const std::int64_t offset = constant.getSExtValue();
    const std::int64_t inside = ((offset % each) + each) % each;
    if (static_cast<std::uint64_t>(inside) + width > size)
      return std::nullopt;
    const auto isRoot = [&](const llvm::Value *value) {
      return counted
                 ? value == low
                 : foundRoots.contains(value) && known.lookup(value).lo == low;
    };
    if (isRoot(from) && offset == inside)
      return std::nullopt;
    llvm::SmallVector<const llvm::Value *, 8> work{from};
    llvm::SmallPtrSet<const llvm::Value *, 8> seen{from};
    while (!work.empty()) {
      const llvm::Value *next = work.pop_back_val();
      if (isRoot(next))
        continue;
      if (const auto *step = llvm::dyn_cast<llvm::GEPOperator>(next)) {
        llvm::SmallMapVector<llvm::Value *, llvm::APInt, 4> variable;
        llvm::APInt fixed(64, 0);
        if (!step->collectOffset(module.layout, 64, variable, fixed) ||
            fixed.srem(each) != 0 ||
            llvm::any_of(variable, [&](const auto &one) {
              return one.second.srem(each) != 0;
            }))
          return std::nullopt;
      } else if (!llvm::isa<llvm::PHINode, llvm::SelectInst>(next)) {
        return std::nullopt;
      }
      for (const llvm::Value *base : derivedFrom(next))
        if (seen.insert(base).second)
          work.push_back(base);
      if (seen.size() > MaxSteps)
        return std::nullopt;
    }
    return WholeElement{.from = from, .offset = offset - inside, .size = size};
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
      // (RFC 0056 §2: also inside the first object of a pointer whose
      // bound was found, which is believed as it is with no found bound.)
      if (const auto found = constantSizes.find(base);
          found != constantSizes.end() &&
          (bounds.lo == base || foundRoots.contains(base))) {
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
          gep != nullptr && w != 0 && gep->getNumIndices() >= 1 &&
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
      if (const auto element = elementAt(pointer, w, bounds.lo))
        return builder.CreateICmpUGE(
            builder.CreateAdd(
                builder.CreateSub(
                    builder.CreatePtrToInt(element->from, module.i64), lo),
                llvm::ConstantInt::getSigned(module.i64, element->offset)),
            builder.CreateBinaryIntrinsic(
                llvm::Intrinsic::usub_sat, size,
                llvm::ConstantInt::get(module.i64, element->size - 1)));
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
                llvm::Value *bytes, const Bounds &bounds, bool write,
                bool copied = false) {
    // (A pointer that is copied may be to a released block.)
    const bool trap =
        !copied && module.options.mode != GuardOptions::Mode::Report;
    llvm::Instruction *then = llvm::SplitBlockAndInsertIfThen(
        condition, before.getIterator(), /*Unreachable=*/trap,
        llvm::MDBuilder(module.context).createUnlikelyBranchWeights());
    llvm::IRBuilder<> builder(then);
    builder.SetCurrentDebugLocation(before.getDebugLoc());
    // RFC 0056 §5: outside a found bound, the report says where the bound
    // came from.
    if (llvm::Constant *question = questionOf.lookup(bounds.lo)) {
      const bool conversion =
          fail.getCallee() == module.convertFailFunction().getCallee();
      ModuleContext::callSlow(
          builder, module.foundFailFunction(),
          {builder.CreatePtrToInt(pointer, module.i64),
           builder.CreateZExtOrTrunc(bytes, module.i64),
           builder.CreatePtrToInt(bounds.lo, module.i64),
           builder.CreatePtrToInt(bounds.hi, module.i64),
           module.site(before.getDebugLoc(),
                       (write ? SiteWrite : 0) | (copied ? SiteBelieved : 0) |
                           (conversion ? SiteConvert : 0)),
           question});
      return;
    }
    ModuleContext::callSlow(
        builder, fail,
        {builder.CreatePtrToInt(pointer, module.i64),
         builder.CreateZExtOrTrunc(bytes, module.i64),
         builder.CreatePtrToInt(bounds.lo, module.i64),
         builder.CreatePtrToInt(bounds.hi, module.i64),
         module.site(before.getDebugLoc(), write ? SiteWrite : 0)});
  }

  /// Traps (`pointer-out-of-bounds`) before `before` unless `bytes` bytes at
  /// `pointer` lie inside `bounds`.
  void check(llvm::Instruction &before, llvm::Value *pointer,
             llvm::Value *bytes, const Bounds &bounds, bool write) {
    if (llvm::Value *condition = outside(before, pointer, bytes, bounds))
      failWhen(before, condition, module.boundsFailFunction(), pointer, bytes,
               bounds, write);
  }

  /// RFC 0048 §2.1: whether `value` is a reference parameter or `this`, or what
  /// typed memory gave: an object of its type.
  bool holdsObject(const llvm::Value *value) {
    if (!shadowless(module) || !module.options.safe->cxx)
      return false;
    llvm::APInt offset(64, 0);
    const llvm::Value *root = value->stripAndAccumulateConstantOffsets(
        module.layout, offset, /*AllowNonInbounds=*/true);
    return offset.isZero() &&
           (referents.contains(root) || (!rooted(root) && typedPointer(root)));
  }

  /// The same where the bound of what `value` points to was found, for another
  /// access, and the pointer is no position.
  bool holdsFound(const llvm::Value *value) {
    if (!shadowless(module) || !module.options.safe->cxx || !fromFound(value) ||
        stepped(value) || !typedPointer(value))
      return false;
    llvm::SmallVector<const llvm::Value *, 8> work{value};
    llvm::SmallPtrSet<const llvm::Value *, 8> seen{value};
    while (!work.empty()) {
      const llvm::Value *next = work.pop_back_val();
      if (foundRoots.contains(next) && positionLeaf(next))
        return false;
      for (const llvm::Value *each : derivedFrom(next))
        if (seen.insert(each).second)
          work.push_back(each);
    }
    return true;
  }

  /// RFC 0042 §6: `value`, about to be stored, passed or returned where a
  /// pointer to `bytes` bytes is declared, covers them or is null
  /// (`bounds-conversion`); a value without bounds here is checked against
  /// the shadow.
  void convert(llvm::Instruction &before, llvm::Value *value,
               llvm::Value *bytes) {
    if (value == nullptr || llvm::isa<llvm::ConstantPointerNull>(value) ||
        llvm::isa<llvm::UndefValue>(value))
      return;
    // (RFC 0058 amendment 22: what is stored is in the block it is made from.)
    auto *store = llvm::dyn_cast<llvm::StoreInst>(&before);
    if (store != nullptr &&
        (store->getValueOperand() != value || module.options.safe->cxx))
      store = nullptr;
    // RFC 0048 §3: a string position has its current byte.
    if (const auto *one = llvm::dyn_cast<llvm::ConstantInt>(bytes);
        one != nullptr && one->getZExtValue() <= 1 && stringLike(value)) {
      if (store != nullptr)
        staysInBlock(*store);
      return;
    }
    // RFC 0048 §2.1: a reference parameter or `this` is an object of its
    // type, as is what typed memory gave (a pointer loaded or a project
    // function's result), converted to a pointer to it.
    if (holdsObject(value))
      return;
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
    if (store != nullptr)
      staysInBlock(*store);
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

  /// RFC 0042 amendment 35: whether `value` is a string that a function of the
  /// library made for its caller (`strdup`), or one of several, or null, and
  /// nothing can have changed it on the way to `at`: until then the function
  /// only compared it and read it.
  bool madeString(const llvm::Value *value, const llvm::Instruction &at) {
    llvm::SmallVector<const llvm::Value *, 4> work{value};
    llvm::SmallPtrSet<const llvm::Value *, 4> joined;
    const llvm::CallInst *only = nullptr;
    bool several = false;
    while (!work.empty()) {
      const llvm::Value *next = work.pop_back_val();
      if (stringLike(next) || !joined.insert(next).second)
        continue;
      if (const auto *phi = llvm::dyn_cast<llvm::PHINode>(next)) {
        work.append(phi->value_op_begin(), phi->value_op_end());
      } else if (const auto *select = llvm::dyn_cast<llvm::SelectInst>(next)) {
        work.append({select->getTrueValue(), select->getFalseValue()});
      } else {
        const std::optional<core::LibraryMatch> match = resultRow(next);
        if (!match || !match->entry->owned || !match->entry->resultString)
          return false;
        several = several || only != nullptr;
        only = llvm::cast<llvm::CallInst>(next);
      }
    }
    // (In the call's own block, what comes after `at` meets the call again
    // before it.)
    const bool sameBlock =
        !several && only != nullptr && only->getParent() == at.getParent();
    // (The passes' own markers write nothing, and safe code makes no pointer
    // from an integer: what the comparisons with a bound use.)
    const auto reads = [](const llvm::User *user) {
      const auto *call = llvm::dyn_cast<llvm::CallInst>(user);
      return llvm::isa<llvm::ICmpInst, llvm::LoadInst, llvm::PtrToIntInst>(
                 user) ||
             (call != nullptr && call->getCalledFunction() != nullptr &&
              call->getCalledFunction()->getName().starts_with("__weavec."));
    };
    const auto keeps = [&](const llvm::User *each) {
      const auto *user = llvm::cast<llvm::Instruction>(each);
      if (user == &at || joined.contains(user) || reads(user) ||
          (llvm::isa<llvm::GetElementPtrInst>(user) &&
           llvm::all_of(user->users(), reads)))
        return true;
      return sameBlock
                 ? user->getParent() != at.getParent() || at.comesBefore(user)
                 : !llvm::isPotentiallyReachable(user, &at);
    };
    return !joined.empty() &&
           llvm::all_of(joined, [&](const llvm::Value *each) {
             return llvm::all_of(each->users(), keeps);
           });
  }

  /// RFC 0042 §6: `value` goes where a string is declared: a string or a
  /// literal as it is; a bounded value is searched for its zero byte; a
  /// value without bounds is scanned against the shadow.
  void convertString(llvm::Instruction &before, llvm::Value *value) {
    if (stringLike(value) || llvm::isa<llvm::UndefValue>(value))
      return;
    if (!module.options.safe->full && madeString(value, before))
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

  /// Whether `place`, in `local`, is an element of an array of pointers.
  [[nodiscard]] bool inArray(const llvm::AllocaInst &local,
                             const llvm::Value *place) const {
    llvm::Type *type = local.getAllocatedType();
    llvm::APInt offset(64, 0);
    if (local.isArrayAllocation())
      return true;
    const llvm::Value *base = place->stripAndAccumulateConstantOffsets(
        module.layout, offset, /*AllowNonInbounds=*/true);
    // (An index that is no constant.)
    if (base != &local)
      return true;
    std::uint64_t at = offset.getZExtValue();
    while (true) {
      if (const auto *array = llvm::dyn_cast<llvm::ArrayType>(type)) {
        const std::uint64_t size =
            module.layout.getTypeAllocSize(array->getElementType())
                .getFixedValue();
        if (array->getElementType()->isPointerTy() || size == 0)
          return size != 0;
        at %= size;
        type = array->getElementType();
      } else if (auto *record = llvm::dyn_cast<llvm::StructType>(type);
                 record != nullptr && record->getNumElements() != 0) {
        const llvm::StructLayout *layout =
            module.layout.getStructLayout(record);
        if (at >= layout->getSizeInBytes())
          return false;
        const unsigned field = layout->getElementContainingOffset(at);
        at -= layout->getElementOffset(field).getFixedValue();
        type = record->getElementType(field);
      } else {
        return false;
      }
    }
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
    // RFC 0056 (B3): a stepped pointer stored where no declaration bounds
    // it (the function's own locals are not memory another reads as typed).
    const bool typed = llvm::any_of(
        fields, [](const TypedField *field) { return !field->count; });
    if (!typed) {
      // (A local whose address the function gives away is read there.)
      const auto *local = llvm::dyn_cast<llvm::AllocaInst>(
          llvm::getUnderlyingObject(store.getPointerOperand()));
      // (Amendment 74: the elements of an array are declared to be objects.)
      const bool position = store.getMetadata(PositionMetadata) != nullptr;
      const bool element =
          local != nullptr && inArray(*local, store.getPointerOperand());
      if (!position && (element || local == nullptr))
        leaves(store, value);
      else if (position || !llvm::isAllocaPromotable(local))
        staysInside(store, value);
    }
    for (const TypedField *field : fields) {
      llvm::IRBuilder<> builder(&store);
      builder.SetCurrentDebugLocation(store.getDebugLoc());
      if (field->count) {
        if (!value->getType()->isIntegerTy())
          continue;
        llvm::Value *old = state.oldCount.lookup(&store);
        if (old == nullptr)
          continue;
        // A count that grows alone: each pointer it bounds must have the
        // bytes in its object, which the shadow says (amendment 2); one that
        // shrinks needs nothing more.
        const auto covers = state.covers.find(&store);
        for (const CountBounds &count : field->counts) {
          if (covers != state.covers.end() &&
              llvm::is_contained(covers->second, count.pointerOffset))
            continue;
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
        if (isPosition(bounds))
          staysInside(store, value);
        else if (bounds.elementSize > 0)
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
              state.seconds.contains(&store) ? store : *count;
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
    if (result.position) {
      staysInside(ret, value);
      return;
    }
    if (believedSingle(result)) {
      convert(ret, value,
              llvm::ConstantInt::get(module.i64, result.pointeeSize));
      return;
    }
    if (result.kind == PointerBounds::Kind::NullTerminated) {
      convertString(ret, value);
      return;
    }
    // RFC 0056 (B3): a stepped pointer returned with no declared bound.
    if (!result.bounded()) {
      leaves(ret, value, function.getAttributes().getRetDereferenceableBytes());
      return;
    }
    const llvm::SmallVector<llvm::Value *, 8> arguments =
        sourceArguments(function, table->parameters);
    llvm::IRBuilder<> builder(&ret);
    builder.SetCurrentDebugLocation(ret.getDebugLoc());
    if (llvm::Value *bytes = bytesOf(result, value, builder, arguments))
      convert(ret, value, bytes);
  }

  //===--- RFC 0056: found bounds
  //------------------------------------------===//

  /// The table's entry for the parameter `value` is, or null.
  const PointerBounds *parameterOf(const llvm::Value *value) {
    if (table == nullptr || !llvm::isa<llvm::Argument>(value))
      return nullptr;
    const llvm::SmallVector<llvm::Value *, 8> arguments =
        sourceArguments(function, table->parameters);
    for (std::size_t i = 0; i < arguments.size(); ++i)
      if (arguments[i] == value)
        return &table->parameters[i];
    return nullptr;
  }

  /// §1: a pointer the function gets with no declared and no known bound: a
  /// parameter, a pointer loaded from memory, the result of a call.
  bool arrives(const llvm::Value *value) {
    if (!value->getType()->isPointerTy())
      return false;
    if (const auto *argument = llvm::dyn_cast<llvm::Argument>(value)) {
      // (A reference and `this` are marked only where a pointer into their
      // object is made of them: amendment 40.)
      if (argument->hasStructRetAttr())
        return false;
      const PointerBounds *bounds = parameterOf(argument);
      return bounds == nullptr || declaredString(value) ||
             (!bounds->bounded() && !bounds->guarded);
    }
    if (const auto *load = llvm::dyn_cast<llvm::LoadInst>(value)) {
      if (libraryTable(value))
        return false;
      const TypedField *field = typedFieldOf(module, load->getPointerOperand());
      return field == nullptr || declaredString(value) ||
             (!field->count && field->field.kind == FieldBounds::Kind::Single);
    }
    if (const auto *call = llvm::dyn_cast<llvm::CallInst>(value)) {
      if (llvm::isa<llvm::IntrinsicInst>(call) ||
          ModuleContext::markerOf(*call) || checkedObject(*call) ||
          allocationSize(*call).has_value())
        return false;
      const llvm::Function *callee = call->getCalledFunction();
      if (callee != nullptr && ModuleContext::isRuntimeName(callee->getName()))
        return false;
      const FunctionBounds *bounds = calleeBounds(module, *call);
      return bounds == nullptr || declaredString(value) ||
             (!bounds->result.bounded() && !bounds->result.guarded);
    }
    return false;
  }

  /// Whether the declaration that `value` (a parameter, a load, a call's
  /// result) comes from says that it points into a string.
  bool declaredString(const llvm::Value *value) {
    if (const PointerBounds *bounds = parameterOf(value))
      return bounds->kind == PointerBounds::Kind::NullTerminated;
    if (const auto *load = llvm::dyn_cast<llvm::LoadInst>(value)) {
      const TypedField *field = typedFieldOf(module, load->getPointerOperand());
      return field != nullptr && !field->count &&
             field->field.kind == FieldBounds::Kind::NullTerminated;
    }
    if (const auto *call = llvm::dyn_cast<llvm::CallInst>(value))
      if (const FunctionBounds *callee = calleeBounds(module, *call))
        return callee->result.kind == PointerBounds::Kind::NullTerminated;
    const std::optional<core::LibraryMatch> match = resultRow(value);
    return match && match->entry->resultString;
  }

  /// The row of the library's function whose result `value` is.
  std::optional<core::LibraryMatch> resultRow(const llvm::Value *value) const {
    const auto *call = llvm::dyn_cast<llvm::CallInst>(value);
    const llvm::Function *callee =
        call == nullptr ? nullptr : call->getCalledFunction();
    if (callee == nullptr || !callee->isDeclarationForLinker())
      return std::nullopt;
    std::optional<core::LibraryMatch> match =
        libraryRow(module, libraryName(callee->getName()), call->arg_size());
    if (match && match->entry == nullptr)
      return std::nullopt;
    return match;
  }

  /// Amendment 40: whether the function indexes or steps `leaf`, a declared
  /// string, by a variable or backward, where no `strlen` of it measured the
  /// string before. A string read at constant offsets and stepped forward by
  /// constants, or to where a library call stopped in it, stays one
  /// (findStrings).
  bool neededString(const llvm::Value *leaf) {
    const llvm::TargetLibraryInfoImpl library(module.module.getTargetTriple());
    const llvm::TargetLibraryInfo info(library);
    llvm::SmallVector<const llvm::CallInst *, 2> measuredAt;
    for (const llvm::User *user : leaf->users())
      if (const auto *call = llvm::dyn_cast<llvm::CallInst>(user);
          call != nullptr && lengthOf(*call, leaf, info))
        measuredAt.push_back(call);
    std::optional<llvm::DominatorTree> tree;
    llvm::SmallVector<std::pair<const llvm::Value *, bool>, 16> work{
        {leaf, true}};
    llvm::SmallPtrSet<const llvm::Value *, 16> seen{leaf};
    while (!work.empty()) {
      // (`plain`: made from the leaf by arithmetic alone.)
      const auto [value, plain] = work.pop_back_val();
      for (const llvm::Use &use : value->uses()) {
        const auto *user = llvm::dyn_cast<llvm::Instruction>(use.getUser());
        const auto *gep = llvm::dyn_cast_or_null<llvm::GetElementPtrInst>(user);
        if (gep != nullptr && gep->getPointerOperand() == value) {
          llvm::APInt offset(64, 0);
          if ((!gep->accumulateConstantOffset(module.layout, offset) ||
               offset.isNegative()) &&
              !stepsWithin(*gep)) {
            if (!measuredAt.empty() && !tree)
              tree.emplace(function);
            if (!plain ||
                llvm::none_of(measuredAt, [&](const llvm::CallInst *length) {
                  return tree->dominates(length, gep);
                }))
              return true;
          }
        } else if (!llvm::isa_and_nonnull<llvm::PHINode>(user) &&
                   (!llvm::isa_and_nonnull<llvm::SelectInst>(user) ||
                    use.getOperandNo() == 0)) {
          continue;
        }
        if (seen.insert(user).second)
          work.emplace_back(user, plain && gep != nullptr);
      }
    }
    return false;
  }

  /// The bytes of the one object `value`, an arrival, is believed to point
  /// to where its bound is not found (what `singleBounds` is given): 0 when
  /// nothing is believed and its accesses keep their guards.
  std::uint64_t believedObject(const llvm::Value *value) {
    if (referents.contains(value))
      return llvm::cast<llvm::Argument>(value)->getDereferenceableBytes();
    if (const PointerBounds *bounds = parameterOf(value))
      return function.hasFnAttribute(BodyAttribute) && believedSingle(*bounds)
                 ? bounds->pointeeSize
                 : 0;
    if (const TypedField *field = boundedField(value))
      return field->field.kind == FieldBounds::Kind::Single
                 ? static_cast<std::uint64_t>(field->field.elementSize)
                 : 0;
    if (const auto *call = llvm::dyn_cast<llvm::CallInst>(value)) {
      const FunctionBounds *callee = calleeBounds(module, *call);
      if (callee != nullptr && believedSingle(callee->result) &&
          sourceArguments(*call, callee->parameters).size() ==
              callee->parameters.size())
        return callee->result.pointeeSize;
    }
    return 0;
  }

  /// Whether `gep` steps its pointer, to `size` bytes, off its first object
  /// (an index, a constant of one or more or below zero); selecting a member
  /// or an element of the object does not.
  bool steps(const llvm::GetElementPtrInst &gep, std::uint64_t size) const {
    llvm::APInt offset(64, 0);
    if (gep.accumulateConstantOffset(module.layout, offset))
      return offset.isNegative() || offset.uge(size);
    const auto *first = llvm::dyn_cast<llvm::ConstantInt>(gep.getOperand(1));
    if (first == nullptr || !first->isZero())
      return true;
    // An index into a member: inside the object unless the pointer was
    // converted to a type larger than what it is believed to point to
    // (`(struct header *)bytes`), whose members lie past it.
    return module.layout.getTypeAllocSize(gep.getSourceElementType())
               .getFixedValue() > size;
  }

  /// Whether `gep` is its pointer (`&p[0]`), which reaches what the pointer
  /// does: it selects no member of the object (RFC 0056 amendment 47).
  static bool restates(const llvm::GetElementPtrInst &gep) {
    const auto *first = llvm::dyn_cast<llvm::ConstantInt>(gep.getOperand(1));
    return gep.getNumIndices() == 1 && first != nullptr && first->isZero();
  }

  /// Whether `gep` selects a member of the first object of a pointer whose
  /// bound was found and which is believed to point to one.
  bool entersFound(const llvm::GetElementPtrInst &gep) const {
    const llvm::Value *from = gep.getPointerOperand();
    const auto first = constantSizes.find(from);
    return first != constantSizes.end() && foundRoots.contains(from) &&
           !restates(gep) && !steps(gep, first->second.bytes);
  }

  /// The one root whose bound was found or counted that `value`, a phi, derives
  /// from by steps alone (through phis, selects and arithmetic); null when it
  /// has another root, or a member of the root's first object, or where a
  /// path that leaves `value` undefined does not pass the root.
  llvm::Value *onlyRoot(llvm::PHINode *value) {
    llvm::Value *root = nullptr;
    bool undefined = false;
    llvm::SmallVector<llvm::Value *, 8> work{value};
    llvm::SmallPtrSet<const llvm::Value *, 8> seen{value};
    while (!work.empty()) {
      llvm::Value *next = work.pop_back_val();
      if (llvm::isa<llvm::UndefValue>(next)) {
        undefined = true;
        continue;
      }
      if (next != value && isRoot(next)) {
        if (root != nullptr && root != next)
          return nullptr;
        if (!foundRoots.contains(next) &&
            (boundsOf(next).lo != next || !counts.contains(next)))
          return nullptr;
        root = next;
        continue;
      }
      if (const auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(next);
          gep != nullptr && entersFound(*gep))
        return nullptr;
      const llvm::SmallVector<const llvm::Value *, 4> from = derivedFrom(next);
      if (from.empty())
        return nullptr;
      for (const llvm::Value *each : from)
        if (seen.insert(each).second)
          // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
          work.push_back(const_cast<llvm::Value *>(each));
    }
    // (`return &m->entries[i];` in a loop joins the slot of the result that
    // the loop's end leaves as it was.)
    if (const auto *made = llvm::dyn_cast_or_null<llvm::Instruction>(root);
        undefined && made != nullptr &&
        !llvm::DominatorTree(function).dominates(made, value))
      return nullptr;
    return root;
  }

  /// §2: whether the bound of the arrival `leaf`, a pointer to objects of
  /// `size` bytes, is needed: the function steps it, hands it to a library
  /// call that reads past its first object, or passes, stores or returns it
  /// where a declaration gives a bound. A member of its first object, and
  /// what is made of one, needs nothing (its bound is the object's).
  bool needed(const llvm::Value *leaf, std::uint64_t size,
              bool position = false) {
    llvm::SmallVector<const llvm::Value *, 16> work{leaf};
    llvm::SmallPtrSet<const llvm::Value *, 16> seen{leaf};
    llvm::SmallPtrSet<const llvm::Value *, 16> inside;
    // Where a value is in the first object, when that is a constant.
    llvm::SmallDenseMap<const llvm::Value *, std::uint64_t, 16> offsets;
    offsets[leaf] = 0;
    const bool given = position && unsaid(leaf) != 0;
    // An access of `type` at `value` that ends past the first object (the
    // pointer was converted to a larger type): its bytes are the bound's.
    const auto past = [&](const llvm::Value *value, llvm::Type *type) {
      const auto at = offsets.find(value);
      return at != offsets.end() && type->isSized() &&
             at->second + module.layout.getTypeStoreSize(type).getFixedValue() >
                 size;
    };
    while (!work.empty()) {
      const llvm::Value *value = work.pop_back_val();
      const bool member = inside.contains(value);
      for (const llvm::Use &use : value->uses()) {
        const auto *user = llvm::dyn_cast<llvm::Instruction>(use.getUser());
        if (user == nullptr)
          continue;
        if (const auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(user)) {
          // (A flexible last member's elements keep their guards.)
          if (gep->getPointerOperand() != value || !isDerived(gep))
            continue;
          const bool stepped = steps(*gep, size);
          if (!member && stepped)
            return true;
          if (seen.insert(gep).second) {
            if (member || !(stepped || restates(*gep)))
              inside.insert(gep);
            llvm::APInt offset(64, 0);
            if (const auto at = offsets.find(value);
                at != offsets.end() && !stepped &&
                gep->accumulateConstantOffset(module.layout, offset))
              offsets[gep] = at->second + offset.getZExtValue();
            work.push_back(gep);
          }
          continue;
        }
        if (const auto *load = llvm::dyn_cast<llvm::LoadInst>(user);
            load != nullptr && past(value, load->getType()))
          return true;
        if (const auto *store = llvm::dyn_cast<llvm::StoreInst>(user);
            store != nullptr && store->getPointerOperand() == value &&
            past(value, store->getValueOperand()->getType()))
          return true;
        if (llvm::isa<llvm::PHINode>(user) ||
            (llvm::isa<llvm::SelectInst>(user) && use.getOperandNo() != 0)) {
          // (Amendment 49: joined with a position made of another pointer,
          // whose bound goes with it only if both are known: a local may
          // start where another ends.)
          if (position &&
              llvm::any_of(derivedFrom(user), [&](const llvm::Value *each) {
                return !seen.contains(each) && !llvm::isa<llvm::Constant>(each);
              }))
            return true;
          if (seen.insert(user).second) {
            if (member)
              inside.insert(user);
            work.push_back(user);
          }
          continue;
        }
        if (member)
          continue;
        if (const auto *call = llvm::dyn_cast<llvm::CallBase>(user)) {
          const auto marker = ModuleContext::markerOf(*call);
          if (marker == MarkerString && use.getOperandNo() == 0)
            return true;
          // (A guard as wide as a memory intrinsic's length: amendment
          // 34.)
          if ((marker == MarkerRange || marker == MarkerGuard) &&
              use.getOperandNo() == 0) {
            const auto *length =
                llvm::dyn_cast<llvm::ConstantInt>(call->getArgOperand(1));
            if ((value != leaf && marker == MarkerRange) || length == nullptr ||
                length->getZExtValue() > size)
              return true;
          }
          if (marker || call->isCallee(&use) ||
              llvm::isa<llvm::IntrinsicInst>(call))
            continue;
          // §5: a library call that accesses a range or a string through
          // it.
          if (const std::optional<LibraryUse> library = libraryUse(*call)) {
            for (unsigned i = 0; i < library->arguments.size(); ++i)
              if (std::cmp_equal(library->arguments[i], use.getOperandNo()) &&
                  libraryAccess(*library, i) != LibraryAccess::None)
                return true;
            continue;
          }
          const FunctionBounds *callee = calleeBounds(module, *call);
          if (given &&
              (call->getCalledFunction() == nullptr ||
               (callee != nullptr && (callee->safe || callee->declaredTyped))))
            return true;
          if (callee == nullptr)
            continue;
          const llvm::SmallVector<llvm::Value *, 8> arguments =
              sourceArguments(*call, callee->parameters);
          for (std::size_t i = 0; i < arguments.size(); ++i)
            if (arguments[i] == value &&
                (callee->parameters[i].bounded() ||
                 (position && refersThrough(*call, use.getOperandNo()) != 0)))
              return true;
          continue;
        }
        if (const auto *store = llvm::dyn_cast<llvm::StoreInst>(user)) {
          if (store->getValueOperand() != value)
            continue;
          llvm::SmallVector<const TypedField *, 2> fields;
          bool other = false;
          typedFieldsOf(module, store->getPointerOperand(), fields, other);
          if (llvm::any_of(fields, [](const TypedField *field) {
                return !field->count &&
                       field->field.kind != FieldBounds::Kind::Single;
              }))
            return true;
          const auto *local = llvm::dyn_cast<llvm::AllocaInst>(
              llvm::getUnderlyingObject(store->getPointerOperand()));
          if (given && (local == nullptr || !fields.empty() ||
                        inArray(*local, store->getPointerOperand())))
            return true;
          continue;
        }
        if (llvm::isa<llvm::ReturnInst>(user) && table != nullptr &&
            (table->result.bounded() || given ||
             (position &&
              function.hasRetAttribute(llvm::Attribute::Dereferenceable))))
          return true;
      }
    }
    return false;
  }

  /// The bytes of the object that the callee of `call` believes its argument
  /// `index`, a reference, to be; 0 for a pointer.
  static std::uint64_t refersThrough(const llvm::CallBase &call,
                                     unsigned index) {
    return index < call.arg_size() ? call.getParamDereferenceableBytes(index)
                                   : 0;
  }

  /// The declared member that `value` is loaded from, or null.
  const TypedField *memberOf(const llvm::Value *value) const {
    const auto *load = llvm::dyn_cast<llvm::LoadInst>(value);
    return load != nullptr ? typedFieldOf(module, load->getPointerOperand())
                           : nullptr;
  }

  /// Amendment 74: the bytes of the struct that the arrival `leaf` would point
  /// to, if no declaration says that it does; 0 for any other value.
  std::uint64_t unsaid(const llvm::Value *leaf) const {
    const auto found = arrivalOf.find(leaf);
    if (found == arrivalOf.end())
      return 0;
    const SafeUnit &safe = *module.options.safe;
    const SafeUnit::Arrival &arrival = safe.arrivals[found->second];
    const auto layout = safe.layouts.find(arrival.layout);
    const TypedField *field = memberOf(leaf);
    return (field != nullptr ? isPosition(field->field) : arrival.unsaid) &&
                   layout != safe.layouts.end()
               ? layout->second.size
               : 0;
  }

  /// The same of `value`, which may be one of several such.
  std::uint64_t unsaidIn(const llvm::Value *value) const {
    std::uint64_t bytes = 0;
    llvm::SmallVector<const llvm::Value *, 4> work{value};
    llvm::SmallPtrSet<const llvm::Value *, 8> seen;
    while (!work.empty()) {
      const llvm::Value *next = work.pop_back_val();
      if (!seen.insert(next).second)
        continue;
      if (const auto *phi = llvm::dyn_cast<llvm::PHINode>(next))
        work.append(phi->value_op_begin(), phi->value_op_end());
      else if (const auto *select = llvm::dyn_cast<llvm::SelectInst>(next))
        work.append({select->getTrueValue(), select->getFalseValue()});
      else
        bytes = std::max(bytes, unsaid(next));
    }
    return bytes;
  }

  /// Amendment 49: whether the arrival `leaf` may be where its object's
  /// elements end: a parameter, a member or a result that its declaration
  /// makes a position, or what the program keeps in a variable or through a
  /// pointer. (What a library function returns is what its row says.)
  bool positionLeaf(const llvm::Value *leaf) {
    if (declaredString(leaf) || referents.contains(leaf))
      return false;
    if (const PointerBounds *bounds = parameterOf(leaf))
      return bounds->position;
    if (const auto *load = llvm::dyn_cast<llvm::LoadInst>(leaf);
        load != nullptr)
      if (const TypedField *field =
              typedFieldOf(module, load->getPointerOperand()))
        return isPosition(field->field);
    if (const auto *call = llvm::dyn_cast<llvm::CallInst>(leaf);
        call != nullptr && call->getCalledFunction() != nullptr) {
      const FunctionBounds *callee = calleeBounds(module, *call);
      return callee != nullptr && callee->result.position;
    }
    const auto found = arrivalOf.find(leaf);
    if (found == arrivalOf.end())
      return false;
    // (Amendment 74: of an array in no larger object, the shadow tells.)
    const SafeUnit::Arrival &arrival =
        module.options.safe->arrivals[found->second];
    return arrival.position || (arrival.unsaid && arrival.inside);
  }

  /// §2: gives each arrival the type the checker marked a read of it (or of
  /// what the function made of it) with, and finds those whose bound is
  /// needed.
  void findArrivals() {
    const SafeUnit &safe = *module.options.safe;
    if (module.arrivals.empty())
      return;
    const auto note = [&](llvm::Value *marked) {
      const auto found = module.arrivals.find(marked);
      if (found == module.arrivals.end())
        return;
      llvm::SmallVector<const llvm::Value *, 8> work{marked};
      llvm::SmallPtrSet<const llvm::Value *, 8> seen{marked};
      while (!work.empty()) {
        const llvm::Value *next = work.pop_back_val();
        // The type is that of a member (`part = &cases.back().text`): it says
        // nothing of the object that the member is in.
        if (const auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(next);
            gep != nullptr && gep->getNumIndices() > 1 &&
            gep->getSourceElementType()->isStructTy())
          continue;
        const llvm::SmallVector<const llvm::Value *, 4> from =
            derivedFrom(next);
        if (from.empty()) {
          // The pass asks about the values it names; they are its own.
          // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
          auto *leaf = const_cast<llvm::Value *>(next);
          if (arrives(leaf) &&
              arrivalOf.try_emplace(leaf, found->second).second)
            arrived.push_back(leaf);
          continue;
        }
        for (const llvm::Value *each : from)
          if (seen.insert(each).second)
            work.push_back(each);
      }
    };
    for (llvm::Argument &argument : function.args())
      note(&argument);
    for (llvm::Instruction &instruction : llvm::instructions(function))
      note(&instruction);
    if (!safe.foundBounds)
      return;
    for (const llvm::Value *leaf : arrived) {
      const auto layout =
          safe.layouts.find(safe.arrivals[arrivalOf.lookup(leaf)].layout);
      if (layout == safe.layouts.end())
        continue;
      const bool position = positionLeaf(leaf);
      if (declaredString(leaf)
              ? !neededString(leaf)
              : !needed(leaf, position ? 0 : layout->second.size, position))
        continue;
      foundRoots.insert(leaf);
      // The pointer is still believed to point to one object of its type
      // where it is today: an access inside it at a constant offset asks
      // nothing of the bound.
      if (const std::uint64_t size = believedObject(leaf))
        constantSizes[leaf] = {.bytes = size, .mayBeNull = true};
    }
  }

  /// §8: the record of a question, which the runtime counts and the
  /// reports name: the site, the element's type as the runtime resolved it,
  /// the function and the declaration.
  llvm::Constant *questionRecord(const SafeUnit::Arrival &arrival,
                                 const llvm::DebugLoc &at) {
    llvm::Type *i16 = llvm::Type::getInt16Ty(module.context);
    llvm::StructType *site = llvm::StructType::get(
        module.context, {module.i64, module.i32, i16, i16});
    llvm::StructType *type = llvm::StructType::get(
        module.context, {site, module.i32, module.i32, module.i64, module.i64,
                         module.i64, module.ptr, module.i64});
    auto *record = new llvm::GlobalVariable(
        module.module, type, /*isConstant=*/false,
        llvm::GlobalValue::PrivateLinkage, nullptr, "__weavec.question");
    llvm::Constant *file = llvm::ConstantInt::get(module.i64, 0);
    unsigned line = 0;
    unsigned column = 0;
    if (at) {
      const ModuleContext::Position position = module.positionOf(at);
      line = position.line;
      column = position.column;
      if (!position.file.empty())
        file = module.relative(module.text(position.file), record, {0, 0, 0});
    }
    llvm::StringRef name = function.getName();
    if (function.hasFnAttribute(BodyAttribute))
      name = function.getFnAttribute(BodyAttribute).getValueAsString();
    record->setInitializer(llvm::ConstantStruct::get(
        type,
        {llvm::ConstantStruct::get(
             site, {file, llvm::ConstantInt::get(module.i32, line),
                    llvm::ConstantInt::get(i16, std::min(column, 0xFFFFU)),
                    llvm::ConstantInt::get(i16, 0)}),
         llvm::ConstantInt::get(module.i32, 0),
         llvm::ConstantInt::get(module.i32, 0),
         module.relative(module.text(name), record, {0, 3}),
         module.relative(module.text(arrival.text), record, {0, 4}),
         llvm::ConstantInt::get(module.i64, 0),
         llvm::ConstantPointerNull::get(module.ptr),
         llvm::ConstantInt::get(module.i64, 0)}));
    return record;
  }

  /// §2: the question about the arrival `value`, placed where it arrives
  /// (placeQuestions moves it to where its answer is used); its bound.
  Bounds ask(llvm::Value *value) {
    const SafeUnit &safe = *module.options.safe;
    const SafeUnit::Arrival &arrival = safe.arrivals[arrivalOf.lookup(value)];
    auto *instruction = llvm::dyn_cast<llvm::Instruction>(value);
    llvm::Instruction *at =
        instruction != nullptr ? instruction->getNextNode() : entryPoint();
    const llvm::DebugLoc where =
        instruction != nullptr && instruction->getDebugLoc()
            ? instruction->getDebugLoc()
            : location;
    llvm::IRBuilder<> builder(at);
    builder.SetCurrentDebugLocation(where);
    llvm::Constant *layout = layoutGlobal(module, arrival.layout);
    // One record for a declaration in a function: two questions about one
    // pointer are then the same call, which the optimizer merges.
    llvm::Constant *&record = records[arrivalOf.lookup(value)];
    if (record == nullptr)
      record = questionRecord(arrival, where);
    // §6: the bound a safe caller held, when it held one.
    llvm::Value *heldLow = llvm::ConstantInt::get(module.i64, 0);
    llvm::Value *heldHigh = heldLow;
    if (const auto held = ownHeld(value)) {
      heldLow = held->first;
      heldHigh = held->second;
    }
    Question question;
    question.call = builder.CreateCall(
        module.markerBound(),
        {value,
         layout != nullptr ? layout
                           : llvm::ConstantPointerNull::get(module.ptr),
         record, heldLow, heldHigh},
        "weavec.bound");
    question.arrival = at->getParent();
    for (const unsigned part : {0U, 1U}) {
      auto *word = llvm::cast<llvm::Instruction>(
          builder.CreateExtractValue(question.call, part));
      question.answer.push_back(word);
      question.answer.push_back(
          llvm::cast<llvm::Instruction>(builder.CreateIntToPtr(
              word, module.ptr, part == 0 ? "weavec.low" : "weavec.high")));
    }
    Bounds bounds{.lo = question.answer[1], .hi = question.answer[3]};
    questions.push_back(std::move(question));
    questionOf[bounds.lo] = record;
    if (const auto asked = safe.layouts.find(arrival.layout);
        asked != safe.layouts.end())
      foundElements[bounds.lo] = asked->second.size;
    llvm::OptimizationRemark remark("weavec-safe", "FoundBound", where,
                                    at->getParent());
    remark << "the bound of '" << arrival.text << "' is found when '"
           << llvm::demangle(function.hasFnAttribute(BodyAttribute)
                                 ? function.getFnAttribute(BodyAttribute)
                                       .getValueAsString()
                                       .str()
                                 : function.getName().str())
           << "' runs; " << proposalOf(arrival)
           << " compares with a count instead";
    module.context.diagnose(remark);
    if (module.options.ledger)
      ++module.options.ledger->foundBounds;
    return bounds;
  }

  /// RFC 0056 §8: what the unit's list proposes to declare for the
  /// declaration `arrival` is read from, quoted; "a declared bound" when it
  /// proposes nothing the compiler would write.
  std::string proposalOf(const SafeUnit::Arrival &arrival) {
    if (!arrival.declared.empty())
      for (const FoundBound &found : module.options.safe->boundsFound)
        if (!found.fixes.empty() && found.fixes.front().level != "choice" &&
            !found.fixes.front().text.empty() &&
            found.file + ":" + std::to_string(found.line) + ":" +
                    std::to_string(found.column) ==
                arrival.declared)
          return "'" + found.fixes.front().text + "'";
    return "a declared bound";
  }

  /// Whether `value` is made from a pointer whose bound was found, or (with
  /// `members`) from a member the checker bounded (amendment 29), whose end
  /// is the next member's start.
  bool fromFound(const llvm::Value *value, bool members = false) const {
    llvm::SmallVector<const llvm::Value *, 8> work{value};
    llvm::SmallPtrSet<const llvm::Value *, 8> seen{value};
    while (!work.empty()) {
      const llvm::Value *next = work.pop_back_val();
      if (foundRoots.contains(next) ||
          (members && checkedObject(*next).has_value()))
        return true;
      for (const llvm::Value *each : derivedFrom(next))
        if (seen.insert(each).second)
          work.push_back(each);
    }
    return false;
  }

  /// The bytes of one element of what `value`, made by arithmetic, points
  /// to: the element its last step selects.
  std::uint64_t elementOf(const llvm::Value *value) const {
    std::uint64_t least = 0;
    llvm::SmallVector<const llvm::Value *, 8> work{value};
    llvm::SmallPtrSet<const llvm::Value *, 8> seen{value};
    while (!work.empty()) {
      const llvm::Value *next = work.pop_back_val();
      if (const auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(next)) {
        llvm::Type *element = gep->getResultElementType();
        const std::uint64_t size =
            element->isSized()
                ? module.layout.getTypeAllocSize(element).getFixedValue()
                : 1;
        least = least == 0 ? size : std::min(least, size);
        continue;
      }
      if (llvm::isa<llvm::PHINode, llvm::SelectInst>(next))
        for (const llvm::Value *each : derivedFrom(next))
          if (seen.insert(each).second)
            work.push_back(each);
    }
    return std::max<std::uint64_t>(least, 1);
  }

  /// §5: a call of the library table as this pass sees it: the program's
  /// call of a row with a checked version (which GuardExpand redirects or
  /// guards after the optimizer), or the checked version GuardLibrary made
  /// of one (WrappedMetadata).
  struct LibraryUse {
    const core::LibraryEntry *entry = nullptr;
    /// The call's argument for each of the row's, or -1.
    llvm::SmallVector<int, 8> arguments;
    /// The call's argument that limits what the row writes first, or -1.
    int limit = -1;
  };

  static std::optional<LibraryUse> libraryUse(const llvm::CallBase &call) {
    const llvm::Function *callee = call.getCalledFunction();
    if (callee == nullptr)
      return std::nullopt;
    const core::LibrarySpec &spec = core::LibrarySpec::shipped();
    LibraryUse use;
    if (const llvm::MDNode *wrapped = call.getMetadata(WrappedMetadata)) {
      const auto number = [&](unsigned operand) {
        return llvm::mdconst::extract<llvm::ConstantInt>(
                   wrapped->getOperand(operand))
            ->getSExtValue();
      };
      const auto named = static_cast<unsigned>(number(1));
      const std::optional<core::LibraryMatch> match = spec.lookup(
          llvm::cast<llvm::MDString>(wrapped->getOperand(0))->getString(),
          named);
      if (!match || match->entry == nullptr ||
          match->entry->params.size() != named)
        return std::nullopt;
      use.entry = match->entry;
      for (unsigned i = 0; i < named; ++i)
        use.arguments.push_back(static_cast<int>(number(2)) +
                                static_cast<int>(i));
      use.limit = static_cast<int>(number(3));
      return use;
    }
    if (!callee->isDeclarationForLinker() ||
        ModuleContext::isRuntimeName(callee->getName()))
      return std::nullopt;
    llvm::StringRef name = libraryName(callee->getName());
    name.consume_back(".inline");
    const std::optional<core::LibraryMatch> match =
        spec.lookup(name, call.arg_size());
    // (A row with no checked version is guarded inline, by markers.)
    if (!match || match->entry == nullptr || !match->entry->wrapper)
      return std::nullopt;
    use.entry = match->entry;
    for (unsigned i = 0; i < match->entry->params.size(); ++i) {
      const int at = match->callArgument(i);
      use.arguments.push_back(
          at >= 0 && static_cast<unsigned>(at) < call.arg_size() ? at : -1);
    }
    return use;
  }

  /// What a row does through its argument `index` that a found bound is
  /// compared with: it writes there what the call's limit bounds, reads a
  /// string, accesses a number of bytes the call's other arguments give, or
  /// nothing the pass can say before the call (the checked version's own
  /// guards remain).
  enum class LibraryAccess : std::uint8_t { None, Limited, String, Bytes };

  static bool hasLength(const core::LibTerm &term) {
    return term.kind == core::LibTerm::Kind::StringLength ||
           llvm::any_of(term.operands, hasLength);
  }

  static LibraryAccess libraryAccess(const LibraryUse &use, unsigned index) {
    using Param = core::LibraryParam;
    const Param &param = use.entry->params[index];
    if (use.entry->wide || param.type != Param::Type::Pointer ||
        param.access == Param::Access::None ||
        param.effect != Param::Effect::Borrow || param.owner || param.scan)
      return LibraryAccess::None;
    const bool writes = param.access != Param::Access::Read;
    if (writes && use.limit >= 0) {
      // (The limit is of the first argument the row writes.)
      for (unsigned i = 0; i < index; ++i)
        if (use.entry->params[i].type == Param::Type::Pointer &&
            use.entry->params[i].access != Param::Access::Read &&
            use.entry->params[i].access != Param::Access::None)
          return LibraryAccess::None;
      return LibraryAccess::Limited;
    }
    if (param.string || (param.bytes && measures(*param.bytes, index)))
      return writes ? LibraryAccess::None : LibraryAccess::String;
    if (param.bytes && !hasLength(*param.bytes))
      return LibraryAccess::Bytes;
    return LibraryAccess::None;
  }

  /// The most `term` can be over the call's arguments, as an unsigned
  /// 64-bit integer that saturates: a string's length is taken as
  /// unbounded. Null when an argument it names is no integer.
  llvm::Value *mostOf(const core::LibTerm &term, const LibraryUse &use,
                      llvm::CallBase &call, llvm::IRBuilder<> &builder) {
    using Kind = core::LibTerm::Kind;
    llvm::Value *all = llvm::ConstantInt::getAllOnesValue(module.i64);
    const auto operand = [&](unsigned i) {
      return mostOf(term.operands[i], use, call, builder);
    };
    switch (term.kind) {
    case Kind::Constant:
      return llvm::ConstantInt::get(
          module.i64,
          static_cast<std::uint64_t>(std::max<std::int64_t>(term.value, 0)));
    case Kind::Argument: {
      const int at =
          term.arg < use.arguments.size() ? use.arguments[term.arg] : -1;
      if (at < 0 || !call.getArgOperand(static_cast<unsigned>(at))
                         ->getType()
                         ->isIntegerTy())
        return nullptr;
      return builder.CreateSExtOrTrunc(
          call.getArgOperand(static_cast<unsigned>(at)), module.i64);
    }
    case Kind::StringLength:
      return all;
    // RFC 0057 §4.2: read where the call's own guards are made.
    case Kind::Pointee:
      return nullptr;
    // RFC 0057 amendment 4: an end before its start is more than any
    // bound.
    case Kind::Distance: {
      const auto pointerAt = [&](std::uint64_t index) -> llvm::Value * {
        const int at = index < use.arguments.size() ? use.arguments[index] : -1;
        if (at < 0)
          return nullptr;
        llvm::Value *value = call.getArgOperand(static_cast<unsigned>(at));
        return value->getType()->isPointerTy()
                   ? builder.CreatePtrToInt(value, module.i64)
                   : nullptr;
      };
      llvm::Value *end = pointerAt(term.arg);
      llvm::Value *start = pointerAt(static_cast<std::uint64_t>(term.value));
      if (end == nullptr || start == nullptr)
        return nullptr;
      return builder.CreateSelect(builder.CreateICmpULT(end, start), all,
                                  builder.CreateSub(end, start));
    }
    case Kind::Sum: {
      llvm::Value *left = operand(0);
      llvm::Value *right = operand(1);
      return left != nullptr && right != nullptr
                 ? builder.CreateBinaryIntrinsic(llvm::Intrinsic::uadd_sat,
                                                 left, right)
                 : nullptr;
    }
    case Kind::Product: {
      llvm::Value *left = operand(0);
      llvm::Value *right = operand(1);
      if (left == nullptr || right == nullptr)
        return nullptr;
      llvm::Value *product = builder.CreateBinaryIntrinsic(
          llvm::Intrinsic::umul_with_overflow, left, right);
      return builder.CreateSelect(builder.CreateExtractValue(product, 1), all,
                                  builder.CreateExtractValue(product, 0));
    }
    case Kind::Min: {
      llvm::Value *left = operand(0);
      llvm::Value *right = operand(1);
      return left != nullptr && right != nullptr
                 ? builder.CreateBinaryIntrinsic(llvm::Intrinsic::umin, left,
                                                 right)
                 : nullptr;
    }
    case Kind::Difference: {
      llvm::Value *left = operand(0);
      return left != nullptr
                 ? builder.CreateBinaryIntrinsic(
                       llvm::Intrinsic::usub_sat, left,
                       llvm::ConstantInt::get(
                           module.i64,
                           static_cast<std::uint64_t>(
                               std::max<std::int64_t>(term.value, 0))))
                 : nullptr;
    }
    case Kind::Quotient: {
      llvm::Value *left = operand(0);
      return left != nullptr && term.value > 0
                 ? builder.CreateUDiv(
                       left,
                       llvm::ConstantInt::get(
                           module.i64, static_cast<std::uint64_t>(term.value)))
                 : nullptr;
    }
    }
    return nullptr;
  }

  /// §5: before a call of the library table, what its row accesses through
  /// a pointer whose bound was found is compared with the bound: bytes the
  /// call's arguments count (`pointer-out-of-bounds`), a string that ends
  /// inside it (`unterminated-string`), and what a checked version writes
  /// by the limit it is given (`intra-object-overflow`, as a field's).
  void boundLibraryCalls() {
    if (foundRoots.empty())
      return;
    std::vector<llvm::CallBase *> calls;
    for (llvm::Instruction &instruction : llvm::instructions(function))
      if (auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction);
          call != nullptr && !llvm::isa<llvm::IntrinsicInst>(call) &&
          !ModuleContext::markerOf(*call))
        calls.push_back(call);
    for (llvm::CallBase *call : calls) {
      const std::optional<LibraryUse> use = libraryUse(*call);
      if (!use)
        continue;
      for (unsigned index = 0; index < use->arguments.size(); ++index) {
        const LibraryAccess access = libraryAccess(*use, index);
        if (access == LibraryAccess::None || use->arguments[index] < 0)
          continue;
        llvm::Value *pointer =
            call->getArgOperand(static_cast<unsigned>(use->arguments[index]));
        if (!pointer->getType()->isPointerTy() || !fromFound(pointer) ||
            !rooted(pointer))
          continue;
        boundLibraryAccess(*call, *use, index, access, pointer);
      }
    }
  }

  void boundLibraryAccess(llvm::CallBase &call, const LibraryUse &use,
                          unsigned index, LibraryAccess access,
                          llvm::Value *pointer) {
    using Param = core::LibraryParam;
    const Param &param = use.entry->params[index];
    const Bounds bounds = boundsOf(pointer);
    llvm::Value *zero = llvm::ConstantInt::get(module.i64, 0);
    const bool writes = param.access != Param::Access::Read;
    if (access == LibraryAccess::Limited) {
      // The pointer is inside its bound (or null, whose bound is empty),
      // and the call writes no more than the bound has from there.
      check(call, pointer, zero, bounds, /*write=*/true);
      llvm::IRBuilder<> builder(&call);
      builder.SetCurrentDebugLocation(call.getDebugLoc());
      llvm::Value *room =
          builder.CreateSub(builder.CreatePtrToInt(bounds.hi, module.i64),
                            builder.CreatePtrToInt(pointer, module.i64));
      const auto at = static_cast<unsigned>(use.limit);
      call.setArgOperand(
          at, builder.CreateBinaryIntrinsic(llvm::Intrinsic::umin,
                                            call.getArgOperand(at), room));
      // A string the call appends to ends inside the bound too.
      if (!param.string || param.access != Param::Access::ReadWrite)
        return;
      access = LibraryAccess::String;
    }
    if (access == LibraryAccess::Bytes) {
      llvm::IRBuilder<> builder(&call);
      builder.SetCurrentDebugLocation(call.getDebugLoc());
      llvm::Value *bytes = mostOf(*param.bytes, use, call, builder);
      if (bytes == nullptr)
        return;
      // (A null pointer the row allows is not accessed.)
      if (param.null != Param::Null::Forbidden)
        bytes =
            builder.CreateSelect(builder.CreateIsNull(pointer), zero, bytes);
      check(call, pointer, bytes, bounds, writes);
      return;
    }
    // A string: inside the bound, and a zero byte is too, unless the call
    // reads no more bytes than the bound has.
    check(call, pointer, zero, bounds, /*write=*/false);
    llvm::IRBuilder<> builder(&call);
    builder.SetCurrentDebugLocation(call.getDebugLoc());
    llvm::Value *address = builder.CreatePtrToInt(pointer, module.i64);
    llvm::Value *high = builder.CreatePtrToInt(bounds.hi, module.i64);
    llvm::Instruction *scan = &call;
    if (param.bytes && !param.string) {
      llvm::Value *most = mostOf(*param.bytes, use, call, builder);
      if (most == nullptr)
        return;
      scan = llvm::SplitBlockAndInsertIfThen(
          builder.CreateICmpUGT(most, builder.CreateSub(high, address)),
          call.getIterator(), /*Unreachable=*/false);
    }
    llvm::IRBuilder<> scanner(scan);
    scanner.SetCurrentDebugLocation(call.getDebugLoc());
    scanner.CreateCall(module.convertStringFunction(),
                       {address, high, module.site(call.getDebugLoc(), 0)});
    scanned.insert({&call, static_cast<unsigned>(use.arguments[index])});
  }

  /// Amendment 54: whether arithmetic made `value`, or one of the pointers it
  /// may be (`c ? p : q`); a merge of pointers that each arrived is a pointer
  /// that arrived.
  static bool stepped(const llvm::Value *value) {
    llvm::SmallVector<const llvm::Value *, 8> work{value};
    llvm::SmallPtrSet<const llvm::Value *, 8> seen;
    while (!work.empty()) {
      const llvm::Value *next = work.pop_back_val();
      if (!seen.insert(next).second)
        continue;
      if (llvm::isa<llvm::GetElementPtrInst>(next))
        return true;
      if (const auto *phi = llvm::dyn_cast<llvm::PHINode>(next))
        work.append(phi->value_op_begin(), phi->value_op_end());
      else if (const auto *select = llvm::dyn_cast<llvm::SelectInst>(next))
        work.append({select->getTrueValue(), select->getFalseValue()});
    }
    return false;
  }

  /// Amendment 74: `value`, a pointer that is stored, passed or returned as it
  /// was read, is null or points to an object of `bytes` bytes. One of a block
  /// that was released passes: nothing is read through it here
  /// (`items[i] = items[--n]` after `free(items[i])`).
  void copies(llvm::Instruction &before, llvm::Value *value,
              std::uint64_t bytes) {
    if (holdsObject(value))
      return;
    llvm::Constant *size = llvm::ConstantInt::get(module.i64, bytes);
    llvm::IRBuilder<> builder(&before);
    builder.SetCurrentDebugLocation(before.getDebugLoc());
    if (!rooted(value)) {
      const unsigned row =
          module.row(function, before.getDebugLoc(), "convert", bytes,
                     LedgerRow::Outcome::Guarded, "typed-unbounded");
      llvm::Instruction *then = llvm::SplitBlockAndInsertIfThen(
          builder.CreateIsNotNull(value), before.getIterator(),
          /*Unreachable=*/false);
      then->setDebugLoc(before.getDebugLoc());
      module.insertGuard(then, value, bytes, llvm::Align(1),
                         MarkerBelieved | MarkerKeep, nullptr, row);
      return;
    }
    const Bounds bounds = boundsOf(value);
    llvm::Value *condition = outside(before, value, size, bounds);
    if (condition == nullptr)
      return;
    builder.SetInsertPoint(&before);
    failWhen(before,
             builder.CreateAnd(condition, builder.CreateIsNotNull(value)),
             module.convertFailFunction(), value, size, bounds,
             /*write=*/false, /*copied=*/true);
  }

  /// (B3): `value`, made by arithmetic from a pointer whose bound was
  /// found, is about to be stored, passed or returned where no declaration
  /// bounds it: it points to one element inside the bound, or is null
  /// (`bounds-conversion`), so that what receives it may believe it.
  /// What receives it is a reference to `reference` bytes, if not 0: a
  /// position as it arrived may not go there either (amendment 49).
  void leaves(llvm::Instruction &before, llvm::Value *value,
              std::uint64_t reference = 0) {
    // (Amendment 74: what is stored, passed or returned as it was read.)
    if (const std::uint64_t bytes = unsaidIn(value);
        bytes != 0 && !stepped(value)) {
      copies(before, value, bytes);
      return;
    }
    if (!value->getType()->isPointerTy() ||
        (!stepped(value) && (reference == 0 || !foundRoots.contains(value) ||
                             !positionLeaf(value))) ||
        !fromFound(value, /*members=*/true) || !rooted(value))
      return;
    convert(before, value,
            llvm::ConstantInt::get(module.i64,
                                   std::max(elementOf(value), reference)));
  }

  /// Amendment 49: `value` is about to be stored, passed or returned as a
  /// position: it is inside its object or where the object's elements end
  /// (or null), so that the bound found where it is used next is that
  /// object's. (One that arrived is already.)
  void staysInside(llvm::Instruction &before, llvm::Value *value) {
    if (value->getType()->isPointerTy() && stepped(value) && rooted(value))
      convert(before, value, llvm::ConstantInt::get(module.i64, 0));
  }

  /// Whether the checker marked the argument `index` of `call` as one that
  /// may be a position (PositionMarker).
  static bool markedPosition(const llvm::CallBase &call, unsigned index) {
    const llvm::MDNode *marked = call.getMetadata(PositionMetadata);
    return marked != nullptr &&
           llvm::any_of(marked->operands(), [&](const llvm::MDOperand &each) {
             return llvm::mdconst::extract<llvm::ConstantInt>(each)
                        ->getZExtValue() == index;
           });
  }

  /// (B3) for the arguments of the function's calls: those of the program's
  /// own functions and of functions the unit knows nothing of (a library
  /// function's row guards what it accesses), invokes too; and of a call
  /// through a pointer (a function pointer, a virtual function), which may
  /// be safe code that believes what it is passed (amendment 31).
  void leaveCalls() {
    std::vector<llvm::CallBase *> calls;
    for (llvm::Instruction &instruction : llvm::instructions(function))
      if (auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction);
          call != nullptr && !llvm::isa<llvm::IntrinsicInst>(call) &&
          !ModuleContext::markerOf(*call))
        calls.push_back(call);
    for (llvm::CallBase *call : calls) {
      const llvm::Function *callee = call->getCalledFunction();
      if (callee == nullptr && !call->isInlineAsm()) {
        for (unsigned i = 0; i < call->arg_size(); ++i)
          if (markedPosition(*call, i))
            staysInside(*call, call->getArgOperand(i));
          else
            leaves(*call, call->getArgOperand(i), refersThrough(*call, i));
        continue;
      }
      if (callee != nullptr &&
          (ModuleContext::isRuntimeName(callee->getName()) ||
           (callee->isDeclarationForLinker() &&
            libraryRow(module, libraryName(callee->getName()), call->arg_size())
                .has_value())))
        continue;
      const FunctionBounds *bounds = calleeBounds(module, *call);
      // A safe callee believes what it is passed points to an object; code
      // that is not safe checks its own accesses (and a trusted library
      // function is given its range as the library says: an end is one).
      if (bounds == nullptr || !(bounds->safe || bounds->declaredTyped))
        continue;
      const llvm::SmallVector<llvm::Value *, 8> arguments =
          sourceArguments(*call, bounds->parameters);
      for (unsigned i = 0; i < call->arg_size(); ++i) {
        llvm::Value *argument = call->getArgOperand(i);
        // (A declared bound is checked where it is: an end may be one.)
        if (const auto *found = llvm::find(arguments, argument);
            found != arguments.end()) {
          const PointerBounds &parameter =
              bounds->parameters[static_cast<std::size_t>(found -
                                                          arguments.begin())];
          if (parameter.position)
            staysInside(*call, argument);
          if (parameter.bounded() || parameter.position)
            continue;
        }
        if (markedPosition(*call, i))
          staysInside(*call, argument);
        else
          leaves(*call, argument, refersThrough(*call, i));
      }
    }
  }

  /// §5: a library call reads the string at a pointer whose bound was
  /// found: the pointer is inside the bound and a zero byte is too, unless
  /// the call reads at most as many bytes as the bound has
  /// (`unterminated-string`).
  void foundString(llvm::CallInst &marker) {
    llvm::Value *pointer = marker.getArgOperand(0);
    const auto *flags = llvm::cast<llvm::ConstantInt>(marker.getArgOperand(2));
    // (A call that takes a null string and uses its length keeps its scan.)
    if (!rooted(pointer) ||
        ((flags->getZExtValue() & MarkerNullOk) != 0 && !marker.use_empty()))
      return;
    const auto *row = llvm::cast<llvm::ConstantInt>(marker.getArgOperand(3));
    llvm::Value *max = marker.getArgOperand(1);
    const Bounds bounds = boundsOf(pointer);
    // (A null string, where the call takes one, is not read.)
    llvm::Instruction *at = &marker;
    if ((flags->getZExtValue() & MarkerNullOk) != 0) {
      llvm::IRBuilder<> builder(&marker);
      at = llvm::SplitBlockAndInsertIfThen(builder.CreateIsNotNull(pointer),
                                           marker.getIterator(),
                                           /*Unreachable=*/false);
      at->setDebugLoc(marker.getDebugLoc());
    }
    check(*at, pointer, llvm::ConstantInt::get(module.i64, 0), bounds,
          /*write=*/false);
    {
      llvm::IRBuilder<> builder(at);
      builder.SetCurrentDebugLocation(marker.getDebugLoc());
      llvm::Value *address = builder.CreatePtrToInt(pointer, module.i64);
      llvm::Value *high = builder.CreatePtrToInt(bounds.hi, module.i64);
      const auto *limit = llvm::dyn_cast<llvm::ConstantInt>(max);
      llvm::Instruction *scan = at;
      if (limit == nullptr || !limit->isAllOnesValue())
        scan = llvm::SplitBlockAndInsertIfThen(
            builder.CreateICmpUGT(max, builder.CreateSub(high, address)),
            at->getIterator(), /*Unreachable=*/false);
      llvm::IRBuilder<> scanner(scan);
      scanner.SetCurrentDebugLocation(marker.getDebugLoc());
      scanner.CreateCall(module.convertStringFunction(),
                         {address, high, module.site(marker.getDebugLoc(), 0)});
    }
    if (module.options.safe->full)
      return;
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
          llvm::Intrinsic::umin, builder.CreateCall(length, {pointer}), max));
    }
    marker.eraseFromParent();
  }

  /// §2: moves each question from where its pointer arrived to the nearest
  /// point that dominates every use of its answer and is inside no loop
  /// that does not contain the arrival; one nothing uses is removed.
  void placeQuestions() {
    if (questions.empty())
      return;
    llvm::DominatorTree tree(function);
    llvm::LoopInfo loops(tree);
    for (Question &question : questions) {
      llvm::SmallPtrSet<const llvm::Instruction *, 8> own(
          question.answer.begin(), question.answer.end());
      llvm::BasicBlock *nearest = nullptr;
      bool used = false;
      for (llvm::Instruction *part : question.answer)
        for (const llvm::Use &use : part->uses()) {
          auto *user = llvm::cast<llvm::Instruction>(use.getUser());
          if (own.contains(user))
            continue;
          used = true;
          llvm::BasicBlock *block = user->getParent();
          if (const auto *phi = llvm::dyn_cast<llvm::PHINode>(user))
            block = phi->getIncomingBlock(use);
          // (Unreachable code has no place in the tree, and needs none.)
          if (!tree.isReachableFromEntry(block))
            continue;
          nearest = nearest == nullptr
                        ? block
                        : tree.findNearestCommonDominator(nearest, block);
        }
      if (!used) {
        for (llvm::Instruction *part : llvm::reverse(question.answer))
          part->eraseFromParent();
        question.call->eraseFromParent();
        continue;
      }
      if (nearest == nullptr || !tree.isReachableFromEntry(question.arrival))
        continue;
      // Out of the loops the arrival is not in: asked once, before them.
      for (const llvm::Loop *loop = loops.getLoopFor(nearest);
           loop != nullptr && !loop->contains(question.arrival);
           loop = loops.getLoopFor(nearest)) {
        const llvm::DomTreeNode *above =
            tree.getNode(loop->getHeader())->getIDom();
        if (above == nullptr)
          break;
        nearest = above->getBlock();
      }
      if (nearest == question.call->getParent() ||
          !tree.dominates(question.call->getParent(), nearest))
        continue;
      // Before the block's first use of the answer: its first instruction
      // that is no phi (the pointer is defined above the block).
      const llvm::BasicBlock::iterator at = nearest->getFirstInsertionPt();
      if (at == nearest->end())
        continue;
      question.call->moveBefore(at);
      for (llvm::Instruction *part : question.answer)
        part->moveBefore(at);
    }
  }

  /// The bounds of the string that `length` measured, made after it.
  Bounds measuredBounds(llvm::CallInst &length) {
    const auto [at, inserted] = lengths.try_emplace(&length);
    if (inserted) {
      llvm::Value *string = length.getArgOperand(0);
      llvm::IRBuilder<> builder(length.getNextNode());
      at->second = {.lo = string,
                    .hi = builder.CreateGEP(
                        module.i8, string,
                        builder.CreateAdd(
                            &length, llvm::ConstantInt::get(module.i64, 1)))};
    }
    return at->second;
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
    if (inLarge.contains(&marker) && !module.verify())
      return;
    if (marker.hasMetadata(RefersMetadata) &&
        (holdsObject(pointer) || holdsFound(pointer))) {
      removeMarker(marker, *flags, *row);
      return;
    }
    // (RFC 0056: a pointer whose bound is found is believed where it would
    // be with no found bound.)
    if ((!rooted(pointer) || fromFound(pointer)) && typedAccess(marker)) {
      removeMarker(marker, *flags, *row);
      return;
    }
    // (The bounds are this access's: another through the same pointer may
    // not come after the call that measured it.)
    std::optional<Bounds> length;
    if (!rooted(pointer)) {
      if (const auto found = measured.find(&marker); found != measured.end()) {
        length = measuredBounds(*found->second);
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
    if (!length && !rooted(pointer))
      return;
    const Bounds bounds = length ? *length : boundsOf(pointer);
    llvm::IRBuilder<> builder(&marker);
    builder.SetCurrentDebugLocation(marker.getDebugLoc());
    llvm::Value *width =
        builder.CreateZExtOrTrunc(marker.getArgOperand(1), module.i64);
    // One comparison against a loop-invariant limit (amendment 3).
    const bool write = (flags->getZExtValue() & MarkerWrite) != 0;
    llvm::Value *condition = outside(marker, pointer, width, bounds);
    // (`outside` puts its comparison before the marker, as does this.)
    if (condition != nullptr && (flags->getZExtValue() & MarkerLane) != 0)
      condition = llvm::IRBuilder<>(&marker).CreateAnd(
          condition, llvm::IRBuilder<>(&marker).CreateIsNotNull(width));
    if (condition != nullptr)
      failWhen(marker, condition, module.boundsFailFunction(), pointer, width,
               bounds, write);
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
      // Nor is what no declaration of the program says.
      if (const auto *load = llvm::dyn_cast<llvm::LoadInst>(next)) {
        // (A reference that a local struct holds was made to an object.)
        if (module.options.safe->cxx && guard::heldReference(module, *load))
          continue;
        const auto found = arrivalOf.find(load);
        if (const TypedField *field = memberOf(load);
            field != nullptr && isPosition(field->field))
          return false;
        if (llvm::isa<llvm::AllocaInst>(
                llvm::getUnderlyingObject(load->getPointerOperand())) ||
            (found != arrivalOf.end() &&
             module.options.safe->arrivals[found->second].unsaid))
          return false;
        continue;
      }
      // (The result's slot is not defined on a path that leaves a loop and
      // returns something else; any other local is zero.)
      if (llvm::isa<llvm::ConstantPointerNull, llvm::UndefValue>(next) ||
          known.contains(next) ||
          (llvm::isa<llvm::Argument>(next) && foundRoots.contains(next)) ||
          checkedObject(*next))
        continue;
      const auto *call = llvm::dyn_cast<llvm::CallBase>(next);
      if (call == nullptr || llvm::isa<llvm::IntrinsicInst>(call))
        return false;
      // (Amendment 34: or what a reference names that a trusted function
      // returned, `best = &cells_[i];`.)
      if (call->hasMetadata(MadeMetadata) ||
          guard::believedObject(module, function, call) != 0)
        continue;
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
      llvm::StringRef plainName = name;
      plainName.consume_back(TrustedSuffix);
      const SafeUnit &safe = *module.options.safe;
      if (fastCodeOf(module, *callee) == FastCode::Safe ||
          safe.cxxOther.contains(name) || safe.find(name) != nullptr ||
          safe.cxxObjects.contains(plainName) ||
          guard::heldReference(module, *call))
        continue;
      return false;
    }
    return true;
  }

  /// Amendment 27: finds the guards of an element of an array that is a member
  /// of an object of a class (`p.rows[i]`), whose type tag names no member:
  /// the address is steps by Clang's own types from the object, and each index
  /// that is no constant was compared with its array's length on the way there.
  void findElements(const std::vector<llvm::CallInst *> &markers) {
    if (!shadowless(module) || !module.options.safe->cxx)
      return;
    std::optional<llvm::DominatorTree> tree;
    for (llvm::CallInst *marker : markers) {
      if (ModuleContext::markerOf(*marker) != MarkerGuard)
        continue;
      const Element element = elementOf(*marker, tree);
      if (element.object == nullptr)
        continue;
      if (element.end <= NullPage) {
        if (guard::believedObject(module, function, element.object) >=
                element.end ||
            typedPointer(element.object))
          inObjects.insert(marker);
      } else if (referents.contains(element.object) ||
                 typedPointer(element.object)) {
        inLarge.insert({marker, element.object});
      }
    }
  }

  /// The guards of elements beyond what a null pointer's fault covers: each
  /// runs only where the object's address is null.
  void guardLarge() {
    for (const auto &[marker, object] : inLarge) {
      llvm::IRBuilder<> builder(marker);
      llvm::Instruction *cold = llvm::SplitBlockAndInsertIfThen(
          builder.CreateIsNull(object), marker->getIterator(),
          /*Unreachable=*/false,
          llvm::MDBuilder(module.context).createUnlikelyBranchWeights());
      marker->moveBefore(cold->getIterator());
    }
  }

  /// The object that a guard of an element is inside of, and the end, from the
  /// object's start, of the last byte that it may be of; null for anything
  /// else.
  struct Element {
    llvm::Value *object = nullptr;
    std::uint64_t end = 0;
  };
  [[nodiscard]] Element
  elementOf(const llvm::CallInst &marker,
            std::optional<llvm::DominatorTree> &tree) const {
    const auto *width =
        llvm::dyn_cast<llvm::ConstantInt>(marker.getArgOperand(1));
    std::uint64_t end = width != nullptr ? width->getZExtValue() : 0;
    const auto *step =
        llvm::dyn_cast<llvm::GEPOperator>(marker.getArgOperand(0));
    if (width == nullptr || step == nullptr ||
        !step->getResultElementType()->isSized() ||
        module.layout.getTypeStoreSize(step->getResultElementType()) !=
            width->getZExtValue())
      return {};
    while (true) {
      auto indices = llvm::make_range(step->idx_begin(), step->idx_end());
      const auto *first = llvm::dyn_cast<llvm::ConstantInt>(*indices.begin());
      if (first == nullptr || !first->isZero())
        return {};
      llvm::Type *type = step->getSourceElementType();
      for (const llvm::Use &index : llvm::drop_begin(indices)) {
        if (const auto *array = llvm::dyn_cast<llvm::ArrayType>(type)) {
          if (!below(*index, array->getNumElements(), marker, tree))
            return {};
          type = array->getElementType();
          const auto *at = llvm::dyn_cast<llvm::ConstantInt>(index);
          end += module.layout.getTypeAllocSize(type).getFixedValue() *
                 (at != nullptr ? at->getZExtValue()
                                : array->getNumElements() - 1);
        } else if (auto *record = llvm::dyn_cast<llvm::StructType>(type)) {
          const auto field = static_cast<unsigned>(
              llvm::cast<llvm::ConstantInt>(index)->getZExtValue());
          end += module.layout.getStructLayout(record)
                     ->getElementOffset(field)
                     .getFixedValue();
          type = record->getElementType(field);
        } else {
          return {};
        }
      }
      const auto *next =
          llvm::dyn_cast<llvm::GEPOperator>(step->getPointerOperand());
      if (next == nullptr)
        break;
      if (next->getResultElementType() != step->getSourceElementType())
        return {};
      step = next;
    }
    const auto *object =
        llvm::dyn_cast<llvm::StructType>(step->getSourceElementType());
    if (object == nullptr || !object->hasName() ||
        !(object->getName().starts_with("class.") ||
          object->getName().starts_with("struct.")))
      return {};
    return {.object = step->getOperand(0), .end = end};
  }

  /// `index` is less than `length` where `at` is: a constant, or compared on
  /// every way there (Clang's check of an array's subscript).
  [[nodiscard]] bool below(const llvm::Value &index, std::uint64_t length,
                           const llvm::Instruction &at,
                           std::optional<llvm::DominatorTree> &tree) const {
    if (const auto *constant = llvm::dyn_cast<llvm::ConstantInt>(&index))
      return constant->getValue().ult(length);
    const auto compared = [&](const llvm::Value &value) {
      return llvm::any_of(value.users(), [&](const llvm::User *user) {
        const auto *compare = llvm::dyn_cast<llvm::ICmpInst>(user);
        const auto *limit =
            compare == nullptr
                ? nullptr
                : llvm::dyn_cast<llvm::ConstantInt>(compare->getOperand(1));
        if (limit == nullptr || compare->getOperand(0) != &value ||
            compare->getPredicate() != llvm::CmpInst::ICMP_ULT ||
            limit->getValue().ugt(length))
          return false;
        return llvm::any_of(compare->users(), [&](const llvm::User *test) {
          const auto *branch = llvm::dyn_cast<llvm::CondBrInst>(test);
          if (branch == nullptr ||
              branch->getSuccessor(0) == branch->getSuccessor(1))
            return false;
          if (!tree.has_value())
            tree.emplace(function);
          return tree->dominates(llvm::BasicBlockEdge(branch->getParent(),
                                                      branch->getSuccessor(0)),
                                 at.getParent());
        });
      });
    };
    if (compared(index))
      return true;
    // (`zext i32 %i to i64`, made once for the check and once for the use.)
    const auto *cast = llvm::dyn_cast<llvm::CastInst>(&index);
    return cast != nullptr &&
           llvm::any_of(
               cast->getOperand(0)->users(), [&](const llvm::User *user) {
                 const auto *twin = llvm::dyn_cast<llvm::CastInst>(user);
                 return twin != nullptr && twin != cast &&
                        twin->getOpcode() == cast->getOpcode() &&
                        twin->getType() == cast->getType() && compared(*twin);
               });
  }

  /// RFC 0048 §2.1: whether the guard `marker` is of a load or store at a
  /// constant offset through a pointer the function did not compute, that
  /// the access's type tag places in a member of the class the tag names
  /// (or at the class's vtable pointer): such a pointer points to one
  /// object of its type, which holds the member. Within the null page.
  bool typedAccess(const llvm::CallInst &marker) {
    if (!shadowless(module) || !module.options.safe->cxx ||
        ModuleContext::markerOf(marker) != MarkerGuard ||
        marker.hasMetadata(MadeMetadata))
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
    if (inObjects.contains(&marker))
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

void boundTables(ModuleContext &module, llvm::Function &function) {
  if (fastUnit(module) && fastCodeOf(module, function) != FastCode::Trusted)
    SafeBounds(module, function).runTables();
}

/// The slot of a `held` array that `pointer`, the array or a constant step
/// into it, is in; nothing when it is anything else.
static std::optional<unsigned> heldSlot(const ModuleContext &module,
                                        const llvm::Value *array,
                                        const llvm::Value *pointer) {
  llvm::APInt offset(64, 0);
  if (pointer->stripAndAccumulateConstantOffsets(
          module.layout, offset, /*AllowNonInbounds=*/false) != array ||
      offset.isNegative())
    return std::nullopt;
  return static_cast<unsigned>(offset.getZExtValue() / 16);
}

/// Every instruction that reads or writes the array `array` through a
/// constant step, with its slot; false when something else uses it.
template <typename Callback>
static bool heldUses(const ModuleContext &module, llvm::Value *array,
                     const Callback &each) {
  llvm::SmallVector<llvm::Value *, 8> work{array};
  while (!work.empty()) {
    llvm::Value *next = work.pop_back_val();
    for (llvm::User *user : llvm::make_early_inc_range(next->users())) {
      if (auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(user)) {
        if (!heldSlot(module, array, gep))
          return false;
        work.push_back(gep);
        continue;
      }
      auto *instruction = llvm::dyn_cast<llvm::Instruction>(user);
      const auto slot = heldSlot(module, array, next);
      if (instruction == nullptr || !slot || !each(*instruction, *slot))
        return false;
    }
  }
  return true;
}

void pruneHeld(ModuleContext &module) {
  // A slot's bounds are often only passed on, from a caller's array to a
  // callee's (or to the function itself, when it recurses): a slot is live
  // when its body reads it for something else, or passes it to a live one.
  struct Body {
    unsigned count = 0;
    llvm::SmallBitVector live;
    // The loads of each slot.
    llvm::SmallVector<llvm::SmallVector<llvm::LoadInst *, 2>, 4> loads;
  };
  struct Passed {
    llvm::StoreInst *store;
    llvm::Function *callee;
    unsigned slot;
  };
  llvm::DenseMap<llvm::Function *, Body> bodies;
  for (llvm::Function &function : module.module) {
    unsigned count = 0;
    if (function.isDeclaration() || function.isInterposable() ||
        !function.hasFnAttribute(HeldAttribute) ||
        function.getFnAttribute(HeldAttribute)
            .getValueAsString()
            .getAsInteger(10, count) ||
        count == 0)
      continue;
    Body body;
    body.count = count;
    body.live.resize(count);
    body.loads.resize(count);
    if (heldUses(module, std::prev(function.arg_end()),
                 [&](llvm::Instruction &use, unsigned slot) {
                   auto *load = llvm::dyn_cast<llvm::LoadInst>(&use);
                   if (load == nullptr || slot >= count)
                     return false;
                   body.loads[slot].push_back(load);
                   return true;
                 }))
      bodies.try_emplace(&function, std::move(body));
  }
  // The stores that fill the arrays of the calls to those bodies.
  llvm::SmallVector<Passed, 32> passed;
  llvm::DenseSet<const llvm::StoreInst *> passing;
  llvm::SmallVector<std::pair<llvm::CallBase *, llvm::AllocaInst *>, 32> arrays;
  for (auto &[function, body] : bodies)
    for (const llvm::Use &use : function->uses()) {
      auto *call = llvm::dyn_cast<llvm::CallBase>(use.getUser());
      if (call == nullptr || !call->isCallee(&use) ||
          call->arg_size() != function->arg_size())
        continue;
      auto *array = llvm::dyn_cast<llvm::AllocaInst>(
          call->getArgOperand(call->arg_size() - 1));
      if (array == nullptr)
        continue;
      llvm::SmallVector<Passed, 8> stores;
      const unsigned count = body.count;
      llvm::Function *callee = function;
      if (!heldUses(module, array, [&](llvm::Instruction &user, unsigned slot) {
            if (&user == call)
              return true;
            auto *store = llvm::dyn_cast<llvm::StoreInst>(&user);
            if (store == nullptr || slot >= count ||
                heldSlot(module, array, store->getPointerOperand()) != slot ||
                heldSlot(module, array, store->getValueOperand()))
              return false;
            stores.push_back({.store = store, .callee = callee, .slot = slot});
            return true;
          }))
        continue;
      for (const Passed &each : stores) {
        passed.push_back(each);
        passing.insert(each.store);
      }
      arrays.emplace_back(call, array);
    }
  // What reads a slot for itself.
  for (auto &[function, body] : bodies)
    for (unsigned slot = 0; slot < body.count; ++slot)
      for (const llvm::LoadInst *load : body.loads[slot])
        for (const llvm::User *user : load->users()) {
          const auto *store = llvm::dyn_cast<llvm::StoreInst>(user);
          if (store == nullptr || !passing.contains(store))
            body.live.set(slot);
        }
  for (bool changed = true; changed;) {
    changed = false;
    for (const Passed &each : passed) {
      if (!bodies[each.callee].live.test(each.slot))
        continue;
      auto *load =
          llvm::dyn_cast<llvm::LoadInst>(each.store->getValueOperand());
      if (load == nullptr)
        continue;
      const auto from = bodies.find(load->getFunction());
      if (from == bodies.end())
        continue;
      for (unsigned slot = 0; slot < from->second.count; ++slot)
        if (!from->second.live.test(slot) &&
            llvm::is_contained(from->second.loads[slot], load)) {
          from->second.live.set(slot);
          changed = true;
        }
    }
  }
  for (const Passed &each : passed) {
    if (bodies[each.callee].live.test(each.slot))
      continue;
    llvm::Value *value = each.store->getValueOperand();
    llvm::Value *pointer = each.store->getPointerOperand();
    each.store->eraseFromParent();
    llvm::RecursivelyDeleteTriviallyDeadInstructions(value);
    if (!llvm::isa<llvm::AllocaInst>(pointer))
      llvm::RecursivelyDeleteTriviallyDeadInstructions(pointer);
  }
  for (auto &[call, array] : arrays) {
    if (!array->hasOneUse())
      continue;
    const unsigned count =
        bodies[llvm::cast<llvm::Function>(call->getCalledOperand())].count;
    call->setArgOperand(call->arg_size() - 1, noneHeld(module, count));
    array->eraseFromParent();
  }
}

} // namespace weavec::frontend::guard

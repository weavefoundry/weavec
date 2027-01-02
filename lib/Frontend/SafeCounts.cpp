//===- SafeCounts.cpp - Structs that count their owners -------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0064: the member of a struct that counts its owners, and what an
// expression does to it. What follows for the owners is SafeOwnership.cpp's.
//
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"

#include "clang/AST/ExprCXX.h"

namespace weavec::frontend {

template <typename... Parts>
static std::string cat(const Parts &...parts) {
  std::string out;
  ((out += parts), ...);
  return out;
}

static bool isCount(const clang::FieldDecl &field) {
  return hasAnnotateAttr(field, RefcountAnnotation);
}

const clang::FieldDecl *refcountOf(clang::QualType type) {
  if (type.isNull())
    return nullptr;
  const clang::RecordDecl *record = type->getAsRecordDecl();
  record = record == nullptr ? nullptr : record->getDefinition();
  if (record == nullptr || record->isUnion())
    return nullptr;
  for (const clang::FieldDecl *field : record->fields()) {
    if (isCount(*field))
      return field;
    if (field->getType()->isRecordType())
      if (const clang::FieldDecl *inside = refcountOf(field->getType()))
        return inside;
  }
  return nullptr;
}

const clang::Expr *countedObject(const clang::Expr *pointer) {
  while (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(
             pointer->IgnoreParenCasts())) {
    const auto *part = address->getOpcode() != clang::UO_AddrOf
                           ? nullptr
                           : llvm::dyn_cast<clang::MemberExpr>(
                                 address->getSubExpr()->IgnoreParens());
    while (part != nullptr && !part->isArrow())
      part = llvm::dyn_cast<clang::MemberExpr>(part->getBase()->IgnoreParens());
    if (part == nullptr)
      break;
    pointer = part->getBase();
  }
  return pointer;
}

std::optional<CountPlace> countPlace(const clang::Expr *lvalue, bool declared) {
  const auto *member =
      llvm::dyn_cast<clang::MemberExpr>(lvalue->IgnoreParenImpCasts());
  const auto *field =
      member == nullptr
          ? nullptr
          : llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
  if (field == nullptr || (declared && !isCount(*field)) || field->isBitField())
    return std::nullopt;
  if (const clang::QualType type = field->getType().getAtomicUnqualifiedType();
      !type->isIntegerType() || type->isBooleanType() ||
      type->isAnyCharacterType())
    return std::nullopt;
  while (!member->isArrow()) {
    const clang::Expr *base = member->getBase()->IgnoreParenImpCasts();
    if (const auto *star = llvm::dyn_cast<clang::UnaryOperator>(base);
        star != nullptr && star->getOpcode() == clang::UO_Deref)
      return CountPlace{.object = star->getSubExpr(), .field = field};
    member = llvm::dyn_cast<clang::MemberExpr>(base);
    if (member == nullptr)
      return std::nullopt;
  }
  // (`DROP(&list->base)`, a macro: `(&list->base)->refs` is a count of
  // `list`'s.)
  return CountPlace{.object = countedObject(member->getBase()), .field = field};
}

/// Amendment 9: no block has so many owners; a count that is told by a test
/// to be at least this belongs to an object that is never released.
constexpr std::uint64_t LeastImmortal = 0x7FFF;

bool onlyImmortal(clang::BinaryOperatorKind op, const llvm::APSInt &against) {
  const bool negative = against.isNegative();
  const std::uint64_t with = negative ? 0 : against.getLimitedValue();
  switch (op) {
  case clang::BO_EQ:
    return negative || with >= LeastImmortal;
  case clang::BO_LT:
    return negative || with == 0;
  case clang::BO_LE:
    return negative;
  case clang::BO_GT:
    return !negative && with >= LeastImmortal - 1;
  case clang::BO_GE:
    return !negative && with >= LeastImmortal;
  default:
    return false;
  }
}

/// The initializer of the first member of `type` that counts, of `init`.
static const clang::Expr *countInit(clang::QualType type,
                                    const clang::Expr *init) {
  const clang::RecordDecl *record = type->getAsRecordDecl();
  record = record == nullptr ? nullptr : record->getDefinition();
  const auto *list = llvm::dyn_cast_or_null<clang::InitListExpr>(init);
  if (record == nullptr || record->isUnion() || list == nullptr)
    return nullptr;
  if (const clang::InitListExpr *semantic = list->getSemanticForm())
    list = semantic;
  for (const clang::FieldDecl *field : record->fields()) {
    if (field->isUnnamedBitField())
      continue;
    const unsigned at = field->getFieldIndex();
    if (at >= list->getNumInits())
      return nullptr;
    if (isCount(*field))
      return list->getInit(at);
    if (field->getType()->isRecordType() && refcountOf(field->getType()))
      return countInit(field->getType(), list->getInit(at));
  }
  return nullptr;
}

bool immortalObject(const clang::Expr *address, const clang::ASTContext &ast) {
  const auto *of =
      llvm::dyn_cast<clang::UnaryOperator>(address->IgnoreParenImpCasts());
  if (of == nullptr || of->getOpcode() != clang::UO_AddrOf)
    return false;
  const clang::Expr *object = of->getSubExpr()->IgnoreParens();
  while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(object)) {
    if (member->isArrow())
      return false;
    object = member->getBase()->IgnoreParens();
  }
  const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(object);
  const auto *variable = name == nullptr
                             ? nullptr
                             : llvm::dyn_cast<clang::VarDecl>(name->getDecl());
  if (variable == nullptr || !variable->hasGlobalStorage() ||
      variable->getTLSKind() != clang::VarDecl::TLS_None)
    return false;
  const clang::Expr *count =
      countInit(variable->getType(), variable->getAnyInitializer());
  clang::Expr::EvalResult result;
  return count != nullptr && count->EvaluateAsInt(result, ast) &&
         onlyImmortal(clang::BO_EQ, result.Val.getInt());
}

/// The constant that `value` is, if it is a small one.
static std::optional<int> smallConstant(const clang::Expr *value,
                                        const clang::ASTContext &ast) {
  clang::Expr::EvalResult result;
  if (value == nullptr || !value->EvaluateAsInt(result, ast))
    return std::nullopt;
  const llvm::APSInt &number = result.Val.getInt();
  if (number.getSignificantBits() > 16)
    return std::nullopt;
  return static_cast<int>(number.getExtValue());
}

/// The parts of an atomic operation that adds to an object, or takes from it.
namespace {
struct AtomicStep {
  const clang::Expr *pointer = nullptr;
  const clang::Expr *value = nullptr;
  bool adds = false;
  bool before = false;
};
} // namespace

static std::optional<AtomicStep> atomicStep(const clang::Stmt &statement) {
  if (const auto *atomic = llvm::dyn_cast<clang::AtomicExpr>(&statement)) {
    AtomicStep step{.pointer = atomic->getPtr()};
    switch (atomic->getOp()) {
    case clang::AtomicExpr::AO__c11_atomic_fetch_add:
    case clang::AtomicExpr::AO__atomic_fetch_add:
      step.adds = true;
      [[fallthrough]];
    case clang::AtomicExpr::AO__c11_atomic_fetch_sub:
    case clang::AtomicExpr::AO__atomic_fetch_sub:
      step.before = true;
      break;
    case clang::AtomicExpr::AO__atomic_add_fetch:
      step.adds = true;
      [[fallthrough]];
    case clang::AtomicExpr::AO__atomic_sub_fetch:
      break;
    default:
      return std::nullopt;
    }
    step.value = atomic->getVal1();
    return step;
  }
  const auto *call = llvm::dyn_cast<clang::CallExpr>(&statement);
  const clang::FunctionDecl *callee =
      call == nullptr ? nullptr : call->getDirectCallee();
  if (callee == nullptr || call->getNumArgs() < 2)
    return std::nullopt;
  const unsigned id = builtinOf(*callee);
  const auto any = [&](unsigned first, unsigned last) {
    return id >= first && id <= last;
  };
  AtomicStep step{.pointer = call->getArg(0), .value = call->getArg(1)};
  if (any(clang::Builtin::BI__sync_fetch_and_add,
          clang::Builtin::BI__sync_fetch_and_add_16))
    step.adds = step.before = true;
  else if (any(clang::Builtin::BI__sync_fetch_and_sub,
               clang::Builtin::BI__sync_fetch_and_sub_16))
    step.before = true;
  else if (any(clang::Builtin::BI__sync_add_and_fetch,
               clang::Builtin::BI__sync_add_and_fetch_16))
    step.adds = true;
  else if (!any(clang::Builtin::BI__sync_sub_and_fetch,
                clang::Builtin::BI__sync_sub_and_fetch_16))
    return std::nullopt;
  return step;
}

/// `count + n`, `count - n`, where `count` is a read of the place `same` is.
static std::optional<int> stepFrom(const clang::Expr *value,
                                   const CountPlace &same,
                                   const clang::ASTContext &ast) {
  const auto *binary =
      llvm::dyn_cast<clang::BinaryOperator>(value->IgnoreParenImpCasts());
  if (binary == nullptr || !binary->isAdditiveOp())
    return std::nullopt;
  const std::optional<CountPlace> read = countPlace(binary->getLHS(), false);
  const std::optional<int> by = smallConstant(binary->getRHS(), ast);
  if (!read || !by || read->field != same.field)
    return std::nullopt;
  const std::optional<std::string> from = spelledPlace(read->object);
  if (!from || from != spelledPlace(same.object))
    return std::nullopt;
  return binary->getOpcode() == clang::BO_Add ? *by : -*by;
}

std::optional<CountStep> countStep(const clang::Stmt &statement,
                                   const clang::ASTContext &ast,
                                   bool declared) {
  const auto make = [&](const clang::Expr *lvalue, std::optional<int> by,
                        bool before, bool atomic) -> std::optional<CountStep> {
    const std::optional<CountPlace> place = countPlace(lvalue, declared);
    if (!place || !by || *by == 0)
      return std::nullopt;
    return CountStep{.at = llvm::cast<clang::Expr>(&statement),
                     .object = place->object,
                     .field = place->field,
                     .by = *by,
                     .before = before,
                     .atomic =
                         atomic || place->field->getType()->isAtomicType()};
  };
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(&statement)) {
    if (!unary->isIncrementDecrementOp())
      return std::nullopt;
    return make(unary->getSubExpr(), unary->isIncrementOp() ? 1 : -1,
                unary->isPostfix(), false);
  }
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(&statement)) {
    const std::optional<CountPlace> place =
        binary->isAssignmentOp() ? countPlace(binary->getLHS(), declared)
                                 : std::nullopt;
    if (!place)
      return std::nullopt;
    if (binary->getOpcode() == clang::BO_Assign)
      return make(binary->getLHS(), stepFrom(binary->getRHS(), *place, ast),
                  false, false);
    const std::optional<int> by = smallConstant(binary->getRHS(), ast);
    if (!by || (binary->getOpcode() != clang::BO_AddAssign &&
                binary->getOpcode() != clang::BO_SubAssign))
      return std::nullopt;
    return make(binary->getLHS(),
                binary->getOpcode() == clang::BO_AddAssign ? *by : -*by, false,
                false);
  }
  const std::optional<AtomicStep> atomic = atomicStep(statement);
  if (!atomic)
    return std::nullopt;
  const auto *address =
      llvm::dyn_cast<clang::UnaryOperator>(atomic->pointer->IgnoreParenCasts());
  if (address == nullptr || address->getOpcode() != clang::UO_AddrOf)
    return std::nullopt;
  std::optional<int> by = smallConstant(atomic->value, ast);
  if (by && !atomic->adds)
    by = -*by;
  return make(address->getSubExpr(), by, atomic->before, true);
}

const clang::Expr *countedUp(const clang::Stmt &statement,
                             const clang::ASTContext &ast, bool declared) {
  if (const auto step = countStep(statement, ast, declared))
    return step->by > 0 ? step->object : nullptr;
  const auto *call = llvm::dyn_cast<clang::CallExpr>(&statement);
  const clang::FunctionDecl *callee =
      call == nullptr ? nullptr : call->getDirectCallee();
  callee = callee == nullptr ? nullptr : callee->getDefinition();
  if (callee == nullptr || ast.getLangOpts().CPlusPlus)
    return nullptr;
  const clang::ParmVarDecl *counted = nullptr;
  forEachStatement(callee->getBody(), [&](const clang::Stmt *each) {
    const auto step = countStep(*each, ast, declared);
    const auto *named = !step || step->by < 0
                            ? nullptr
                            : llvm::dyn_cast<clang::DeclRefExpr>(
                                  step->object->IgnoreParenImpCasts());
    if (named != nullptr)
      counted = llvm::dyn_cast<clang::ParmVarDecl>(named->getDecl());
  });
  return counted == nullptr ||
                 counted->getFunctionScopeIndex() >= call->getNumArgs()
             ? nullptr
             : countedObject(call->getArg(counted->getFunctionScopeIndex()));
}

/// Whether the count that `step` changed is zero where `value` is not: null if
/// `value` says nothing of it.
static std::optional<bool> zeroWhere(const clang::Expr *value,
                                     const CountStep &step,
                                     const clang::ASTContext &ast) {
  value = value->IgnoreParenImpCasts();
  if (const auto *both = llvm::dyn_cast<clang::UnaryOperator>(value);
      both != nullptr && both->getOpcode() == clang::UO_LNot) {
    const std::optional<bool> inside = zeroWhere(both->getSubExpr(), step, ast);
    return inside ? std::optional(!*inside) : std::nullopt;
  }
  const clang::Expr *count = value;
  clang::BinaryOperatorKind op = clang::BO_NE;
  int against = 0;
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(value);
      binary != nullptr && binary->isComparisonOp()) {
    const clang::Expr *compared = binary->getLHS();
    std::optional<int> number = smallConstant(binary->getRHS(), ast);
    op = binary->getOpcode();
    if (!number) {
      compared = binary->getRHS();
      number = smallConstant(binary->getLHS(), ast);
      op = clang::BinaryOperator::reverseComparisonOp(op);
    }
    if (!number)
      return std::nullopt;
    against = *number;
    count = compared->IgnoreParenImpCasts();
  }
  // (The value of `c->refs--` is one more than what is left.)
  int more = 0;
  if (count == step.at) {
    more = step.before ? 1 : 0;
  } else {
    const std::optional<CountPlace> read = countPlace(count, false);
    if (!read || step.atomic || read->field != step.field ||
        !spelledPlace(read->object) ||
        spelledPlace(read->object) != spelledPlace(step.object))
      return std::nullopt;
  }
  const auto holds = [&](int left) {
    const int is = left + more;
    switch (op) {
    case clang::BO_EQ:
      return is == against;
    case clang::BO_NE:
      return is != against;
    case clang::BO_LT:
      return is < against;
    case clang::BO_LE:
      return is <= against;
    case clang::BO_GT:
      return is > against;
    default:
      return is >= against;
    }
  };
  const bool last = holds(0);
  if (last == holds(1) || last == holds(2) || last == holds(against + 2))
    return std::nullopt;
  return last;
}

std::optional<CountTold> countTold(const clang::FunctionDecl *function,
                                   const clang::ASTContext &ast,
                                   bool declared) {
  function = function == nullptr ? nullptr : function->getDefinition();
  const auto *body =
      function == nullptr
          ? nullptr
          : llvm::dyn_cast_or_null<clang::CompoundStmt>(function->getBody());
  if (body == nullptr || body->body_empty() || body->size() > 3 ||
      !function->getReturnType()->isIntegralOrEnumerationType() ||
      ast.getLangOpts().CPlusPlus)
    return std::nullopt;
  CountTold told;
  std::optional<bool> zero;
  const auto steps = [&](const clang::Expr *within) {
    within = within->IgnoreParenImpCasts();
    std::optional<CountStep> found = countStep(*within, ast, declared);
    if (const auto *not0 = llvm::dyn_cast<clang::UnaryOperator>(within);
        !found && not0 != nullptr && not0->getOpcode() == clang::UO_LNot)
      found =
          countStep(*not0->getSubExpr()->IgnoreParenImpCasts(), ast, declared);
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(within);
        !found && binary != nullptr)
      found =
          countStep(*binary->getLHS()->IgnoreParenImpCasts(), ast, declared);
    if (!found || found->by != -1 || told.step.at != nullptr)
      return false;
    told.step = *found;
    return true;
  };
  const auto constant =
      [&](const clang::Stmt *statement) -> std::optional<int> {
    if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(statement))
      statement = block->size() == 1 ? block->body_front() : nullptr;
    const auto *leaves = llvm::dyn_cast_or_null<clang::ReturnStmt>(statement);
    return leaves == nullptr ? std::nullopt
                             : smallConstant(leaves->getRetValue(), ast);
  };
  for (const clang::Stmt *each : body->body()) {
    if (zero)
      return std::nullopt;
    if (const auto *leaves = llvm::dyn_cast<clang::ReturnStmt>(each)) {
      if (told.step.at == nullptr && !steps(leaves->getRetValue()))
        return std::nullopt;
      zero = zeroWhere(leaves->getRetValue(), told.step, ast);
      if (!zero)
        return std::nullopt;
    } else if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(each)) {
      // (`if (--c->refs > 0) return false; return true;`.)
      if (each != *(body->body_end() - 2) || branch->getElse() != nullptr ||
          (told.step.at == nullptr && !steps(branch->getCond())))
        return std::nullopt;
      const std::optional<bool> under =
          zeroWhere(branch->getCond(), told.step, ast);
      const std::optional<int> first = constant(branch->getThen());
      const std::optional<int> second = constant(body->body_back());
      if (!under || !first || !second || (*first == 0) == (*second == 0))
        return std::nullopt;
      zero = *under == (*first != 0);
      break;
    } else if (const auto *expression = llvm::dyn_cast<clang::Expr>(each);
               expression == nullptr || !steps(expression)) {
      return std::nullopt;
    }
  }
  const auto *named = told.step.object == nullptr
                          ? nullptr
                          : llvm::dyn_cast<clang::DeclRefExpr>(
                                told.step.object->IgnoreParenImpCasts());
  told.parameter = named == nullptr
                       ? nullptr
                       : llvm::dyn_cast<clang::ParmVarDecl>(named->getDecl());
  if (!zero || told.parameter == nullptr)
    return std::nullopt;
  told.nonzero = *zero;
  return told;
}

std::optional<CountSet> countSet(const clang::Stmt &statement, bool declared) {
  const clang::Expr *lvalue = nullptr;
  const clang::Expr *value = nullptr;
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(&statement)) {
    if (binary->getOpcode() != clang::BO_Assign)
      return std::nullopt;
    lvalue = binary->getLHS();
    value = binary->getRHS();
  } else if (const auto *atomic =
                 llvm::dyn_cast<clang::AtomicExpr>(&statement)) {
    const auto *address = llvm::dyn_cast<clang::UnaryOperator>(
        atomic->getPtr()->IgnoreParenCasts());
    if (address == nullptr || address->getOpcode() != clang::UO_AddrOf ||
        (atomic->getOp() != clang::AtomicExpr::AO__c11_atomic_init &&
         atomic->getOp() != clang::AtomicExpr::AO__c11_atomic_store &&
         atomic->getOp() != clang::AtomicExpr::AO__atomic_store_n))
      return std::nullopt;
    lvalue = address->getSubExpr();
    value = atomic->getVal1();
  } else {
    return std::nullopt;
  }
  const std::optional<CountPlace> place = countPlace(lvalue, declared);
  if (!place)
    return std::nullopt;
  // (`_Atomic int refs;`: the value is converted to that.)
  return CountSet{.object = place->object,
                  .field = place->field,
                  .value = value->IgnoreParenImpCasts()};
}

std::string spelledOut(const clang::Expr *expression) {
  const clang::Expr *bare = expression->IgnoreParenImpCasts();
  if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(bare))
    return reference->getDecl()->getName().str();
  if (const auto *load = llvm::dyn_cast<clang::UnaryOperator>(bare);
      load != nullptr && load->getOpcode() == clang::UO_Deref) {
    const std::string pointer = spelledOut(load->getSubExpr());
    return pointer.empty() ? pointer : cat("*", pointer);
  }
  const auto *member = llvm::dyn_cast<clang::MemberExpr>(bare);
  if (member == nullptr)
    return {};
  const clang::Expr *base = member->getBase()->IgnoreParenImpCasts();
  const char *step = member->isArrow() ? "->" : ".";
  if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(base);
      address != nullptr && address->getOpcode() == clang::UO_AddrOf) {
    base = address->getSubExpr();
    step = ".";
  }
  std::string object = spelledOut(base);
  if (object.empty() || member->getMemberDecl()->getName().empty())
    return object;
  const bool star = object.front() == '*';
  return cat(star ? "(" : "", object, star ? ")" : "", step,
             member->getMemberDecl()->getName().str());
}

std::string spelledVariable(const clang::ValueDecl &variable) {
  return cat(variable.getName().str(), "@",
             std::to_string(
                 variable.getCanonicalDecl()->getLocation().getRawEncoding()));
}

std::optional<std::string> spelledPlace(const clang::Expr *expression) {
  const clang::Expr *e = expression->IgnoreParenCasts();
  if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
    if (!llvm::isa<clang::VarDecl>(named->getDecl()))
      return std::nullopt;
    return spelledVariable(*named->getDecl());
  }
  if (llvm::isa<clang::CXXThisExpr>(e))
    return "this";
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
    std::optional<std::string> base = spelledPlace(member->getBase());
    if (base)
      *base += cat(member->isArrow() ? "->" : ".",
                   member->getMemberDecl()->getNameAsString());
    return base;
  }
  if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
    const std::optional<std::string> base = spelledPlace(subscript->getBase());
    const std::optional<std::string> index = spelledPlace(subscript->getIdx());
    if (!base || !index)
      return std::nullopt;
    return cat(*base, "[", *index, "]");
  }
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
      unary != nullptr && (unary->getOpcode() == clang::UO_Deref ||
                           unary->getOpcode() == clang::UO_AddrOf)) {
    std::optional<std::string> inside = spelledPlace(unary->getSubExpr());
    if (inside)
      *inside = cat(unary->getOpcode() == clang::UO_Deref ? "*(" : "&(",
                    *inside, ")");
    return inside;
  }
  if (const auto *literal = llvm::dyn_cast<clang::IntegerLiteral>(e))
    return llvm::toString(literal->getValue(), 10, false);
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e);
      binary != nullptr && binary->isAdditiveOp()) {
    const std::optional<std::string> left = spelledPlace(binary->getLHS());
    const std::optional<std::string> right = spelledPlace(binary->getRHS());
    if (!left || !right)
      return std::nullopt;
    return cat("(", *left, binary->getOpcode() == clang::BO_Add ? "+" : "-",
               *right, ")");
  }
  return std::nullopt;
}

/// `h.refs`, and where it is, of the count in a struct of `type`.
static std::pair<std::string, std::uint64_t>
countWithin(clang::QualType type, const clang::ASTContext &ast) {
  const clang::RecordDecl *record = type->getAsRecordDecl()->getDefinition();
  for (const clang::FieldDecl *field : record->fields()) {
    const bool own = isCount(*field);
    if (!own && (!field->getType()->isRecordType() ||
                 refcountOf(field->getType()) == nullptr))
      continue;
    const std::uint64_t at = ast.getFieldOffset(field) / ast.getCharWidth();
    if (own)
      return {field->getName().str(), at};
    const auto [name, below] = countWithin(field->getType(), ast);
    return {cat(field->getName().str(), ".", name), at + below};
  }
  return {};
}

std::optional<CountReleased> countReleased(const clang::CallExpr &call,
                                           const clang::ASTContext &ast) {
  const clang::FunctionDecl *callee = call.getDirectCallee();
  if (ast.getLangOpts().CPlusPlus || callee == nullptr)
    return std::nullopt;
  const core::LibraryMatch row = rowOf(call);
  for (unsigned i = 0; i < call.getNumArgs() && i < callee->getNumParams();
       ++i) {
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(call.getArg(i)->IgnoreParenCasts());
    const auto *local = named == nullptr
                            ? nullptr
                            : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (local == nullptr || !local->hasLocalStorage() ||
        !local->getType()->isPointerType())
      continue;
    const clang::QualType pointee = local->getType()->getPointeeType();
    const clang::FieldDecl *field = refcountOf(pointee);
    const clang::QualType taken = callee->getParamDecl(i)->getType();
    if (field == nullptr || !taken->isVoidPointerType())
      continue;
    const int at = row.entry == nullptr ? -1 : row.rowArgument(i);
    const core::LibraryParam *param =
        at < 0 ? nullptr : row.entry->param(static_cast<unsigned>(at));
    if (param != nullptr
            ? param->effect == core::LibraryParam::Effect::Borrow
            : !hasAnnotation(annotationsOf(taken, ast), OwnedAnnotation))
      continue;
    const auto [name, offset] = countWithin(pointee, ast);
    return CountReleased{
        .argument = i, .field = field, .name = name, .offset = offset};
  }
  return std::nullopt;
}

} // namespace weavec::frontend

//===- SafeConst.cpp - A const parameter for a table's functions ----------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0061 amendment 11. A call through a function pointer may change every
// owner below an argument that is not a pointer to `const`. Where the
// functions the pointer is given only read what they are given, `const` in the
// pointer's type and in theirs says so. This file finds, for the call of an
// error, the declarations that must say it together: the pointer's, those of
// the pointers it is copied to and from, and those of every function given to
// one of them. It proposes nothing where one is not in sight (a function
// defined in another file, a pointer that comes from a call or is converted) or
// where a function's body does more with the parameter than read it.
//
//===----------------------------------------------------------------------===//

#include "CodeVisitor.h"
#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ParentMap.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/TypeLoc.h"
#include "clang/Basic/SourceManager.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace weavec::frontend {

/// The function type that `declaration`, or the typedef it is declared with,
/// spells: a pointer's, or a function's own.
static clang::FunctionTypeLoc spelledType(const clang::Decl *declaration) {
  const clang::TypeSourceInfo *info = nullptr;
  if (const auto *declared =
          llvm::dyn_cast_or_null<clang::DeclaratorDecl>(declaration))
    info = declared->getTypeSourceInfo();
  clang::TypeLoc at = info == nullptr ? clang::TypeLoc() : info->getTypeLoc();
  while (!at.isNull()) {
    if (const auto function = at.getAs<clang::FunctionTypeLoc>())
      return function;
    if (const auto name = at.getAs<clang::TypedefTypeLoc>())
      at = name.getDecl()->getTypeSourceInfo()->getTypeLoc();
    else if (const auto array = at.getAs<clang::ArrayTypeLoc>())
      at = array.getElementLoc();
    else
      at = at.getNextTypeLoc();
  }
  return {};
}

/// Parameter `index` of the function type that `declaration` spells: the same
/// one for every declaration made with one typedef.
static const clang::ParmVarDecl *
spelledParameter(const clang::Decl *declaration, unsigned index) {
  if (const auto *function =
          llvm::dyn_cast_or_null<clang::FunctionDecl>(declaration))
    return index < function->getNumParams() ? function->getParamDecl(index)
                                            : nullptr;
  const clang::FunctionTypeLoc type = spelledType(declaration);
  return !type.isNull() && index < type.getNumParams() ? type.getParam(index)
                                                       : nullptr;
}

/// Where `const` is written for what `parameter` points to; invalid where it
/// cannot be (a typedef's pointer, a macro's text, a system header).
static clang::SourceLocation constAt(const clang::ParmVarDecl &parameter,
                                     const clang::SourceManager &sources) {
  const clang::TypeSourceInfo *info = parameter.getTypeSourceInfo();
  if (info == nullptr)
    return {};
  clang::TypeLoc at = info->getTypeLoc();
  while (true) {
    if (const auto attributed = at.getAs<clang::AttributedTypeLoc>())
      at = attributed.getModifiedLoc();
    else if (const auto qualified = at.getAs<clang::QualifiedTypeLoc>())
      at = qualified.getUnqualifiedLoc();
    else if (const auto adjusted = at.getAs<clang::AdjustedTypeLoc>())
      at = adjusted.getOriginalLoc();
    else if (const auto parens = at.getAs<clang::ParenTypeLoc>())
      at = parens.getInnerLoc();
    else
      break;
  }
  const auto pointer = at.getAs<clang::PointerTypeLoc>();
  if (pointer.isNull() ||
      pointer.getPointeeLoc().getAs<clang::PointerTypeLoc>())
    return {};
  const clang::SourceLocation begin = parameter.getBeginLoc();
  return begin.isValid() && begin.isFileID() && !sources.isInSystemHeader(begin)
             ? begin
             : clang::SourceLocation();
}

static bool toConst(clang::QualType type) {
  return type->isPointerType() && type->getPointeeType().isConstQualified();
}

namespace {

/// Every function and function pointer of the unit that is given to another.
class Given : public CodeVisitor<Given> {
public:
  /// Where a value goes (null: somewhere this does not follow), and the
  /// declaration it is (a function, or a pointer to one).
  using Pair = std::pair<const clang::Decl *, const clang::Decl *>;
  std::vector<Pair> pairs;

  explicit Given(const clang::SourceManager &sourceManager)
      : sources(sourceManager) {}

  // The visitor's names.
  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool TraverseDecl(clang::Decl *declaration) {
    if (declaration != nullptr &&
        !llvm::isa<clang::TranslationUnitDecl>(declaration) &&
        sources.isInSystemHeader(declaration->getLocation()))
      return true;
    return RecursiveASTVisitor::TraverseDecl(declaration);
  }

  bool VisitVarDecl(clang::VarDecl *variable) {
    if (variable->hasInit())
      give(variable, variable->getInit());
    return true;
  }

  bool VisitBinaryOperator(clang::BinaryOperator *op) {
    if (op->getOpcode() == clang::BO_Assign)
      give(target(op->getLHS()), op->getRHS());
    return true;
  }

  bool VisitReturnStmt(clang::ReturnStmt *statement) {
    if (statement->getRetValue() != nullptr)
      give(nullptr, statement->getRetValue());
    return true;
  }

  bool VisitInitListExpr(clang::InitListExpr *list) {
    if (!list->isSemanticForm())
      return true;
    const clang::RecordDecl *record = list->getType()->getAsRecordDecl();
    if (record == nullptr)
      return true;
    unsigned index = 0;
    for (const clang::FieldDecl *field : record->fields())
      if (!record->isUnion() && !field->isUnnamedBitField() &&
          index < list->getNumInits())
        give(field, list->getInit(index++));
    return true;
  }

  bool VisitCallExpr(clang::CallExpr *call) {
    if (const clang::Expr *callee = call->getCallee()->IgnoreParenImpCasts();
        const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(callee))
      seen.insert(named);
    for (unsigned i = 0; i < call->getNumArgs(); ++i)
      give(spelledParameter(target(call->getCallee()), i), call->getArg(i));
    return true;
  }

  bool VisitDeclRefExpr(clang::DeclRefExpr *named) {
    if (llvm::isa<clang::FunctionDecl>(named->getDecl()) &&
        !seen.contains(named))
      pairs.emplace_back(nullptr, named->getDecl()->getCanonicalDecl());
    return true;
  }

  [[nodiscard]] static bool shouldVisitImplicitCode() { return true; }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

  /// The declaration that `expression` names, through elements and `*`.
  static const clang::Decl *target(const clang::Expr *expression) {
    while (true) {
      expression = expression->IgnoreParenImpCasts();
      if (const auto *subscript =
              llvm::dyn_cast<clang::ArraySubscriptExpr>(expression))
        expression = subscript->getBase();
      else if (const auto *unary =
                   llvm::dyn_cast<clang::UnaryOperator>(expression);
               unary != nullptr && (unary->getOpcode() == clang::UO_Deref ||
                                    unary->getOpcode() == clang::UO_AddrOf))
        expression = unary->getSubExpr();
      else
        break;
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(expression))
      return member->getMemberDecl();
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(expression);
    return named == nullptr ? nullptr : named->getDecl()->getCanonicalDecl();
  }

private:
  const clang::SourceManager &sources;
  llvm::SmallPtrSet<const clang::DeclRefExpr *, 32> seen;

  static bool ofFunctions(clang::QualType type) {
    while (const auto *pointer = type->getAs<clang::PointerType>())
      type = pointer->getPointeeType();
    return type->isFunctionType();
  }

  void give(const clang::Decl *to, const clang::Expr *value) {
    const clang::Expr *inner = value->IgnoreParenImpCasts();
    if (const auto *branch =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(inner)) {
      give(to, branch->getTrueExpr());
      give(to, branch->getFalseExpr());
      return;
    }
    // (An array's elements go where the array does.)
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(inner)) {
      if (list->getType()->isArrayType())
        for (const clang::Expr *each : list->inits())
          give(to, each);
      return;
    }
    if (!ofFunctions(value->getType()) && !ofFunctions(inner->getType()))
      return;
    const clang::Decl *from = target(inner);
    if (from == nullptr) {
      // (What a call returns, or a conversion makes, is not followed; null is
      // no function.)
      if (!llvm::isa<clang::ImplicitValueInitExpr, clang::IntegerLiteral>(
              inner->IgnoreParenCasts()))
        pairs.emplace_back(to, nullptr);
      return;
    }
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(inner))
      inner = unary->getSubExpr()->IgnoreParenImpCasts();
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(inner))
      seen.insert(named);
    pairs.emplace_back(to, from);
  }
};

/// Whether a function only reads what its parameter points to, so that the
/// parameter can be a pointer to `const`; `others` gets the functions it gives
/// the pointer to that must be so too.
class OnlyReads {
public:
  OnlyReads(const clang::FunctionDecl &definition, unsigned index,
            llvm::SetVector<std::pair<const clang::Decl *, unsigned>> &given)
      : parameter(definition.getParamDecl(index)), function(definition),
        // (ParentMap takes a mutable body, and does not change it.)
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        above(const_cast<clang::Stmt *>(definition.getBody())), others(given) {}

  [[nodiscard]] bool check() { return statement(function.getBody()); }

private:
  const clang::ParmVarDecl *parameter;
  const clang::FunctionDecl &function;
  clang::ParentMap above;
  llvm::SetVector<std::pair<const clang::Decl *, unsigned>> &others;

  bool statement(const clang::Stmt *each) {
    if (each == nullptr)
      return true;
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(each);
        named != nullptr && named->getDecl() == parameter) {
      const auto *load =
          llvm::dyn_cast_or_null<clang::ImplicitCastExpr>(parent(named));
      if (load != nullptr && load->getCastKind() == clang::CK_LValueToRValue)
        return pointer(*load);
      const auto *assign =
          llvm::dyn_cast_or_null<clang::BinaryOperator>(parent(named));
      return assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
             assign->getLHS()->IgnoreParens() == named &&
             !llvm::isa_and_nonnull<clang::Expr>(parent(assign));
    }
    return llvm::all_of(each->children(), [&](const clang::Stmt *child) {
      return statement(child);
    });
  }

  [[nodiscard]] const clang::Stmt *parent(const clang::Stmt *of) const {
    return above.getParentIgnoreParens(of);
  }

  /// A pointer to the object, or into it, or one read out of it.
  bool pointer(const clang::Expr &value) {
    const clang::Stmt *user = parent(&value);
    if (const auto *cast = llvm::dyn_cast_or_null<clang::CastExpr>(user)) {
      if (!cast->getType()->isPointerType() || toConst(cast->getType()))
        return cast->getCastKind() != clang::CK_PointerToIntegral;
      return cast->getCastKind() == clang::CK_NoOp && pointer(*cast);
    }
    if (const auto *member = llvm::dyn_cast_or_null<clang::MemberExpr>(user))
      return place(*member);
    if (const auto *subscript =
            llvm::dyn_cast_or_null<clang::ArraySubscriptExpr>(user))
      return place(*subscript);
    if (const auto *unary = llvm::dyn_cast_or_null<clang::UnaryOperator>(user))
      return unary->getOpcode() == clang::UO_LNot ||
             (unary->getOpcode() == clang::UO_Deref && place(*unary));
    if (const auto *op = llvm::dyn_cast_or_null<clang::BinaryOperator>(user)) {
      if (op->isComparisonOp() || op->isLogicalOp())
        return true;
      if (op->getOpcode() == clang::BO_Assign && op->getRHS() != nullptr &&
          op->getRHS()->IgnoreParens() == value.IgnoreParens())
        return toConst(op->getLHS()->getType()) || itself(*op->getLHS());
      return op->isAdditiveOp() && pointer(*op);
    }
    if (const auto *branch =
            llvm::dyn_cast_or_null<clang::ConditionalOperator>(user))
      return branch->getCond()->IgnoreParens() == value.IgnoreParens() ||
             pointer(*branch);
    if (const auto *declaration = llvm::dyn_cast_or_null<clang::DeclStmt>(user))
      return llvm::all_of(declaration->decls(), [&](const clang::Decl *each) {
        const auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
        return variable == nullptr || !variable->hasInit() ||
               variable->getInit()->IgnoreParens() != value.IgnoreParens() ||
               toConst(variable->getType());
      });
    if (llvm::isa_and_nonnull<clang::ReturnStmt>(user))
      return toConst(function.getReturnType());
    if (const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(user)) {
      for (unsigned i = 0; i < call->getNumArgs(); ++i)
        if (call->getArg(i)->IgnoreParens() == value.IgnoreParens() &&
            !argument(*call, i))
          return false;
      return true;
    }
    return llvm::isa_and_nonnull<clang::IfStmt, clang::WhileStmt,
                                 clang::ForStmt, clang::DoStmt,
                                 clang::CompoundStmt>(user);
  }

  /// Whether `expression` is the parameter, which may step on.
  [[nodiscard]] bool itself(const clang::Expr &expression) const {
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(expression.IgnoreParens());
    return named != nullptr && named->getDecl() == parameter;
  }

  bool argument(const clang::CallExpr &call, unsigned index) {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    if (callee == nullptr)
      return false;
    if (index >= callee->getNumParams())
      return callee->isVariadic();
    if (!toConst(callee->getParamDecl(index)->getType()))
      others.insert({callee->getCanonicalDecl(), index});
    return true;
  }

  /// An lvalue of the object's: read, or its address taken to read.
  bool place(const clang::Expr &at) {
    const clang::Stmt *user = parent(&at);
    if (const auto *member = llvm::dyn_cast_or_null<clang::MemberExpr>(user))
      return place(*member);
    if (const auto *subscript =
            llvm::dyn_cast_or_null<clang::ArraySubscriptExpr>(user))
      return place(*subscript);
    if (const auto *unary = llvm::dyn_cast_or_null<clang::UnaryOperator>(user))
      return unary->getOpcode() == clang::UO_AddrOf && pointer(*unary);
    const auto *cast = llvm::dyn_cast_or_null<clang::ImplicitCastExpr>(user);
    if (cast == nullptr)
      return llvm::isa_and_nonnull<clang::UnaryExprOrTypeTraitExpr>(user);
    if (cast->getCastKind() == clang::CK_LValueToRValue)
      return !cast->getType()->isPointerType() || pointer(*cast);
    return cast->getCastKind() == clang::CK_ArrayToPointerDecay &&
           pointer(*cast);
  }
};

} // namespace

std::optional<Want> constWant(const clang::CallExpr &call, unsigned index,
                              clang::ASTContext &ast) {
  // (A function that is called by its name is not one of a table's: its own
  // body says what it does.)
  if (call.getDirectCallee() != nullptr)
    return std::nullopt;
  const clang::Decl *called = Given::target(call.getCallee());
  const clang::ParmVarDecl *first = spelledParameter(called, index);
  if (first == nullptr || !first->getType()->isPointerType())
    return std::nullopt;
  const clang::SourceManager &sources = ast.getSourceManager();
  Given given(sources);
  given.TraverseDecl(ast.getTranslationUnitDecl());

  // The pointers' parameters, and the functions with theirs, that must be so
  // together.
  llvm::SetVector<const clang::ParmVarDecl *> pointers;
  llvm::SetVector<std::pair<const clang::Decl *, unsigned>> functions;
  pointers.insert(first);
  std::size_t checked = 0;
  bool any = false;
  for (bool more = true; more;) {
    more = false;
    for (const auto &[to, from] : given.pairs) {
      const clang::ParmVarDecl *taken =
          to == nullptr ? nullptr : spelledParameter(to, index);
      const auto *function = llvm::dyn_cast_or_null<clang::FunctionDecl>(from);
      const clang::ParmVarDecl *pointer = from == nullptr || function != nullptr
                                              ? nullptr
                                              : spelledParameter(from, index);
      const bool goes = taken != nullptr && pointers.contains(taken);
      const bool comes =
          (pointer != nullptr && pointers.contains(pointer)) ||
          (function != nullptr &&
           functions.contains({function->getCanonicalDecl(), index}));
      if (!goes && !comes)
        continue;
      if (taken == nullptr || (function == nullptr && pointer == nullptr))
        return std::nullopt;
      any = any || function != nullptr;
      more = pointers.insert(taken) || more;
      if (pointer != nullptr) {
        more = pointers.insert(pointer) || more;
      } else if (index >= function->getNumParams()) {
        return std::nullopt;
      } else if (!toConst(function->getParamDecl(index)->getType())) {
        more = functions.insert({function->getCanonicalDecl(), index}) || more;
      }
    }
    for (; checked < functions.size(); ++checked) {
      const auto [declared, which] = functions[checked];
      const clang::FunctionDecl *definition =
          llvm::cast<clang::FunctionDecl>(declared)->getDefinition();
      if (definition == nullptr || which >= definition->getNumParams() ||
          !OnlyReads(*definition, which, functions).check())
        return std::nullopt;
      more = true;
    }
  }

  // (A table that this unit gives no function: another does.)
  if (!any)
    return std::nullopt;
  Want wanted;
  wanted.kind = Want::Kind::Write;
  wanted.level = "likely";
  wanted.aspect = "table";
  wanted.fact = "const " + std::to_string(index);
  // (One fix, whichever of the pointers a call goes through.)
  wanted.declaration =
      *llvm::min_element(pointers, [&](const auto *a, const auto *b) {
        return sources.isBeforeInTranslationUnit(a->getLocation(),
                                                 b->getLocation());
      });
  bool every = true;
  const auto write = [&](const clang::ParmVarDecl *parameter) {
    if (toConst(parameter->getType()))
      return;
    const clang::SourceLocation at = constAt(*parameter, sources);
    every = every && at.isValid();
    if (llvm::none_of(wanted.insertions,
                      [&](const auto &other) { return other.first == at; }))
      wanted.insertions.emplace_back(at, "const ");
  };
  llvm::for_each(pointers, write);
  std::string names;
  for (const auto &[declared, which] : functions) {
    const auto *function = llvm::cast<clang::FunctionDecl>(declared);
    for (const clang::FunctionDecl *each : function->redecls())
      if (which < each->getNumParams())
        write(each->getParamDecl(which));
    names += names.empty() ? "" : ", ";
    names += "'" + function->getNameAsString() + "'";
  }
  if (!every || wanted.insertions.empty())
    return std::nullopt;
  wanted.description = "write 'const' for parameter " +
                       std::to_string(index + 1) + " in the type of '" +
                       llvm::cast<clang::NamedDecl>(called)->getNameAsString() +
                       "'" + (names.empty() ? "" : " and of " + names);
  return wanted;
}

} // namespace weavec::frontend

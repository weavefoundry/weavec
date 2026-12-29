//===- SafeIndexes.cpp - Accesses that are always out of bounds -----------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0071: `index-bound`. A comparison when the program runs checks each
// index of a safe function. Some of them can only fail, and a declaration
// says so already: `v->items[v->len++] = x`, where `len` is what `items` is
// counted by; `a[n]` for `n` elements; `p[n]` after `p = malloc(n)`; `v[i]` in
// a loop that goes on while `i <= v.size()`. The rule names those, and nothing
// that is right on some path.
//
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"
#include "SafeCxxKinds.h"
#include "weavec/Core/LibrarySpec.h"
#include "weavec/Frontend/SafeCheck.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Attr.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/Stmt.h"
#include "clang/AST/StmtCXX.h"
#include "clang/Basic/SourceManager.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringRef.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <tuple>
#include <utility>

namespace weavec::frontend {

namespace rule {
constexpr llvm::StringLiteral IndexBound = "index-bound";
} // namespace rule

/// `parts`, one after another.
template <typename... Parts>
static std::string cat(const Parts &...parts) {
  std::string out;
  ((out += parts), ...);
  return out;
}

using IndexReport = std::function<void(clang::SourceLocation, llvm::StringRef,
                                       llvm::StringRef, llvm::StringRef)>;
using ConstantNamed =
    std::function<std::optional<std::uint64_t>(llvm::StringRef)>;

namespace {

/// A place that holds a number, as `spelledPlace` names it (empty for none),
/// and what is added to it.
struct Sum {
  std::string place;
  std::int64_t plus = 0;
};

/// What a declaration says that a pointer points to: so many elements, or
/// (`bytes`) so many bytes.
struct Extent {
  Sum count;
  bool bytes = false;
  /// Where the count was read from.
  enum class From : std::uint8_t {
    Declared, ///< An annotation, or the size of an array.
    Made,     ///< The call that allocated the block, or a constructor.
    Object,   ///< `v.size()`.
  };
  From from = From::Declared;
  /// The declaration, a name for what it says this of if that is another one
  /// (`rows[i]`), and the text of the count.
  const clang::ValueDecl *declared = nullptr;
  std::string name;
  std::string text;
};

/// What a statement does with variables and members besides reading them.
// RecursiveASTVisitor's names.
// NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
class ReadOnly : public clang::RecursiveASTVisitor<ReadOnly> {
public:
  bool VisitImplicitCastExpr(clang::ImplicitCastExpr *cast) {
    if (cast->getCastKind() == clang::CK_LValueToRValue)
      loaded.insert(cast->getSubExpr()->IgnoreParens());
    return true;
  }
  bool VisitBinaryOperator(clang::BinaryOperator *op) {
    if (op->getOpcode() == clang::BO_Assign)
      if (const auto *named =
              llvm::dyn_cast<clang::DeclRefExpr>(op->getLHS()->IgnoreParens()))
        assigned[named->getDecl()->getCanonicalDecl()] = op->getRHS();
    return true;
  }
  bool VisitDeclRefExpr(clang::DeclRefExpr *named) {
    // (The conversion around it was seen first.)
    if (!loaded.contains(named))
      ++changed[named->getDecl()->getCanonicalDecl()];
    return true;
  }
  bool VisitMemberExpr(clang::MemberExpr *member) {
    if (!loaded.contains(member))
      ++changed[member->getMemberDecl()->getCanonicalDecl()];
    return true;
  }

  /// It is read, and no more: its value is that of the start.
  [[nodiscard]] bool only(const clang::ValueDecl &declaration) const {
    return !changed.contains(declaration.getCanonicalDecl());
  }
  /// What the one change of it assigns; null for none, or for several.
  [[nodiscard]] const clang::Expr *
  once(const clang::ValueDecl &declaration) const {
    const clang::Decl *key = declaration.getCanonicalDecl();
    return changed.lookup(key) == 1 ? assigned.lookup(key) : nullptr;
  }

private:
  llvm::DenseSet<const clang::Expr *> loaded;
  llvm::DenseMap<const clang::Decl *, unsigned> changed;
  llvm::DenseMap<const clang::Decl *, const clang::Expr *> assigned;
};

/// What the body of a loop, or of a function, does besides reading.
class LoopBody : public clang::RecursiveASTVisitor<LoopBody> {
public:
  /// It may end the loop, or the rest of a turn; or it calls what may change
  /// a member; or a function of the program.
  bool leaves = false;
  bool changesMembers = false;
  bool callsProgram = false;

  bool VisitStmt(clang::Stmt *statement) {
    leaves =
        leaves ||
        llvm::isa<clang::BreakStmt, clang::ContinueStmt, clang::ReturnStmt,
                  clang::GotoStmt, clang::IndirectGotoStmt, clang::LabelStmt,
                  clang::CXXThrowExpr, clang::StmtExpr, clang::LambdaExpr,
                  clang::CoreturnStmt, clang::CoawaitExpr>(statement);
    return true;
  }
  bool VisitCXXConstructExpr(clang::CXXConstructExpr *made) {
    callsProgram = callsProgram || !isLibrary(*made->getConstructor());
    return true;
  }
  bool VisitCallExpr(clang::CallExpr *call) {
    const clang::FunctionDecl *callee = call->getDirectCallee();
    if (callee != nullptr && callee->isNoReturn())
      leaves = true;
    const bool library = callee != nullptr &&
                         (isLibrary(*callee) || callee->getBuiltinID() != 0);
    callsProgram = callsProgram || !library;
    // (The C library changes no struct but one that it is given.)
    const auto mayChange = [&](const clang::Expr *argument) {
      const clang::QualType type = argument->IgnoreParenImpCasts()->getType();
      const clang::QualType pointee = type->getPointeeType();
      return !pointee.isNull() && !pointee.isConstQualified() &&
             !pointee->isArithmeticType() &&
             (!library || !pointee->isPointerType());
    };
    if (llvm::any_of(call->arguments(), mayChange) ||
        llvm::isa<clang::CXXMemberCallExpr, clang::CXXOperatorCallExpr>(call))
      changesMembers = true;
    return true;
  }
};

/// What a statement does with a container: whether it may have other elements
/// afterwards, and whether something keeps a way to change it.
class Contained : public clang::RecursiveASTVisitor<Contained> {
public:
  Contained(CxxKinds &kinds, const clang::ValueDecl &container)
      : kinds(kinds), container(container) {}

  bool resized = false;
  bool kept = false;
  /// The same of what its elements hold (`v[i].push_back(x)`).
  bool within = false;

  bool VisitCXXOperatorCallExpr(clang::CXXOperatorCallExpr *call) {
    if (call->getOperator() != clang::OO_Subscript || call->getNumArgs() == 0) {
      arguments(*call);
      return true;
    }
    read.insert(call->getArg(0)->IgnoreParenImpCasts());
    within =
        within || (call->getType()->isRecordType() && !read.contains(call));
    return true;
  }
  bool VisitCXXMemberCallExpr(clang::CXXMemberCallExpr *call) {
    const clang::CXXMethodDecl *method = call->getMethodDecl();
    const clang::Expr *object =
        call->getImplicitObjectArgument()->IgnoreParenImpCasts();
    if (method != nullptr && (method->isConst() || kinds.accessor(*method)))
      read.insert(object);
    else
      given.insert(object);
    return true;
  }
  bool VisitCallExpr(clang::CallExpr *call) {
    arguments(*call);
    return true;
  }
  /// (What takes it as `const`.)
  bool VisitImplicitCastExpr(clang::ImplicitCastExpr *cast) {
    if (cast->isGLValue() && cast->getType().isConstQualified())
      read.insert(cast->getSubExpr()->IgnoreParens());
    return true;
  }
  /// (`for (auto &each : v)`.)
  bool VisitCXXForRangeStmt(clang::CXXForRangeStmt *loop) {
    if (loop->getRangeInit() != nullptr)
      read.insert(loop->getRangeInit()->IgnoreParenImpCasts());
    return true;
  }
  bool VisitDeclRefExpr(clang::DeclRefExpr *named) {
    use(*named, *named->getDecl());
    return true;
  }
  bool VisitMemberExpr(clang::MemberExpr *member) {
    use(*member, *member->getMemberDecl());
    return true;
  }
  /// (A lambda has it, whatever it does.)
  bool TraverseLambdaExpr(clang::LambdaExpr *lambda) {
    for (const clang::LambdaCapture &capture : lambda->captures())
      if (capture.capturesThis() ||
          (capture.capturesVariable() &&
           capture.getCapturedVar()->getCanonicalDecl() ==
               container.getCanonicalDecl()))
        resized = kept = true;
    return true;
  }

private:
  CxxKinds &kinds;
  const clang::ValueDecl &container;
  /// Where it is only read, and where a call is given it.
  llvm::DenseSet<const clang::Expr *> read;
  llvm::DenseSet<const clang::Expr *> given;

  void arguments(const clang::CallExpr &call) {
    for (const clang::Expr *argument : call.arguments())
      given.insert(argument->IgnoreParenImpCasts());
  }
  void use(const clang::Expr &place, const clang::ValueDecl &declared) {
    if (declared.getCanonicalDecl() != container.getCanonicalDecl() ||
        place.getType().isConstQualified() || read.contains(&place))
      return;
    resized = true;
    kept = kept || !given.contains(&place);
  }
};
// NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

/// A loop with one variable that goes up or down.
struct Turns {
  const clang::VarDecl *index = nullptr;
  /// What each turn adds: 1 or -1, or 0 for anything else.
  int step = 0;
  /// The value before the first turn; null if it is not known.
  const clang::Expr *start = nullptr;
  const clang::BinaryOperator *condition = nullptr;
  llvm::SmallVector<clang::Stmt *, 4> body;
};

class IndexRules : public clang::RecursiveASTVisitor<IndexRules> {
  using Base = clang::RecursiveASTVisitor<IndexRules>;

public:
  IndexRules(clang::ASTContext &ast, const clang::FunctionDecl &function,
             const ConstantNamed &constantNamed, const IndexReport &report)
      : ast(ast), function(function), constantNamed(constantNamed),
        report(report) {}

  void run() {
    clang::Stmt *body = function.getBody();
    values.TraverseStmt(body);
    whole.TraverseStmt(body);
    TraverseStmt(body);
  }

  // RecursiveASTVisitor's names.
  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-convert-member-functions-to-static)
  /// (What is not evaluated; a lambda is checked as a function of its own.)
  bool TraverseUnaryExprOrTypeTraitExpr(
      clang::UnaryExprOrTypeTraitExpr * /*trait*/) {
    return true;
  }
  bool TraverseLambdaExpr(clang::LambdaExpr * /*lambda*/) { return true; }
  bool TraverseCXXNoexceptExpr(clang::CXXNoexceptExpr * /*asks*/) {
    return true;
  }
  bool TraverseTypeLoc(clang::TypeLoc /*type*/, bool /*qualifier*/ = true) {
    return true;
  }
  bool TraverseCallExpr(clang::CallExpr *call) {
    return asksObjectSize(*call) || Base::TraverseCallExpr(call);
  }
  bool VisitCallExpr(clang::CallExpr *call) {
    checkCall(*call);
    return true;
  }
  bool VisitCXXOperatorCallExpr(clang::CXXOperatorCallExpr *call) {
    checkElement(*call);
    return true;
  }
  /// (What never runs: `if (N > 4)`, by constants.)
  bool TraverseIfStmt(clang::IfStmt *statement) {
    const std::optional<bool> holds = known(statement->getCond());
    if (!holds)
      return Base::TraverseIfStmt(statement);
    return TraverseStmt(*holds ? statement->getThen() : statement->getElse());
  }
  bool TraverseConditionalOperator(clang::ConditionalOperator *choice) {
    const std::optional<bool> holds = known(choice->getCond());
    if (!holds)
      return Base::TraverseConditionalOperator(choice);
    return TraverseStmt(*holds ? choice->getTrueExpr()
                               : choice->getFalseExpr());
  }
  bool TraverseBinaryOperator(clang::BinaryOperator *op) {
    if (op->isLogicalOp())
      if (const std::optional<bool> left = known(op->getLHS());
          left && *left == (op->getOpcode() == clang::BO_LOr))
        return true;
    return Base::TraverseBinaryOperator(op);
  }

  bool VisitUnaryOperator(clang::UnaryOperator *op) {
    if (op->getOpcode() == clang::UO_AddrOf)
      addresses.insert(placed(op->getSubExpr()));
    else if (op->getOpcode() == clang::UO_Deref)
      first(*op, *op->getSubExpr());
    return true;
  }
  bool VisitImplicitCastExpr(clang::ImplicitCastExpr *cast) {
    if (cast->getCastKind() == clang::CK_ArrayToPointerDecay)
      addresses.insert(placed(cast->getSubExpr()));
    return true;
  }
  bool VisitMemberExpr(clang::MemberExpr *member) {
    if (member->isArrow())
      first(*member, *member->getBase());
    return true;
  }
  bool VisitArraySubscriptExpr(clang::ArraySubscriptExpr *subscript) {
    checkElement(*subscript);
    return true;
  }
  bool VisitForStmt(clang::ForStmt *loop) {
    if (const std::optional<Turns> turns = turnsOf(*loop))
      checkLoop(*turns);
    return true;
  }
  bool VisitWhileStmt(clang::WhileStmt *loop) {
    if (const std::optional<Turns> turns = turnsOf(*loop))
      checkLoop(*turns);
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-convert-member-functions-to-static)

private:
  clang::ASTContext &ast;
  const clang::FunctionDecl &function;
  const ConstantNamed &constantNamed;
  const IndexReport &report;
  /// The variables that hold what they were given, and what else the function
  /// does.
  ReadOnly values;
  LoopBody whole;
  CxxKinds kinds{ast};
  /// The elements of which only the address is taken.
  llvm::DenseSet<const clang::Expr *> addresses;

  [[nodiscard]] std::optional<bool> known(const clang::Expr *condition) const {
    bool holds = false;
    if (condition == nullptr || condition->isValueDependent() ||
        !condition->EvaluateAsBooleanCondition(holds, ast))
      return std::nullopt;
    return holds;
  }

  /// The element that a place is in: `a[i]` for `(a[i]).x.y`.
  [[nodiscard]] static const clang::Expr *placed(const clang::Expr *place) {
    place = place->IgnoreParens();
    while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(place)) {
      if (member->isArrow())
        break;
      place = member->getBase()->IgnoreParens();
    }
    return place;
  }

  [[nodiscard]] std::string text(const clang::Expr &expression) const {
    const llvm::StringRef spelled = sourceText(
        clang::CharSourceRange::getTokenRange(expression.getSourceRange()),
        ast.getSourceManager(), ast.getLangOpts());
    if (!spelled.empty() && spelled.size() <= 48 && !spelled.contains('\n'))
      return spelled.str();
    const std::string name = spelledOut(&expression);
    return name.empty() ? "the element" : name;
  }

  /// The bytes of one element; 0 if this is not known.
  [[nodiscard]] std::int64_t elementOf(const clang::Expr &element) const {
    return sizeOf(element.getType());
  }
  [[nodiscard]] std::int64_t sizeOf(clang::QualType type) const {
    return type->isIncompleteType() || type->isDependentType()
               ? 0
               : ast.getTypeSizeInChars(type).getQuantity();
  }

  /// `a[i]`, or `v[i]` for a container of the library: what is indexed, and
  /// with what.
  struct Element {
    const clang::Expr *base = nullptr;
    const clang::Expr *index = nullptr;
  };
  [[nodiscard]] static std::optional<Element>
  elementIn(const clang::Stmt &statement) {
    if (const auto *subscript =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(&statement))
      return Element{.base = subscript->getBase(),
                     .index = subscript->getIdx()};
    if (const auto *call =
            llvm::dyn_cast<clang::CXXOperatorCallExpr>(&statement);
        call != nullptr && call->getOperator() == clang::OO_Subscript &&
        call->getNumArgs() == 2)
      return Element{.base = call->getArg(0), .index = call->getArg(1)};
    return std::nullopt;
  }

  /// `v`, and `v[i]` for a container of containers.
  [[nodiscard]] static std::optional<std::string>
  containerPlace(const clang::Expr &object) {
    const clang::Expr *e = object.IgnoreParenImpCasts();
    const std::optional<Element> element = elementIn(*e);
    if (!element || !llvm::isa<clang::CXXOperatorCallExpr>(e))
      return spelledPlace(e);
    const std::optional<std::string> base = containerPlace(*element->base);
    const std::optional<std::string> index = spelledPlace(element->index);
    if (!base || !index || countedClass(element->base->getType()) == nullptr)
      return std::nullopt;
    return cat(*base, "[", *index, "]");
  }

  /// The place that `v.size()` is in the rule's sums, for a container whose
  /// elements are the first `size()` of it.
  [[nodiscard]] static std::optional<std::string>
  sizePlace(const clang::Expr &object) {
    const clang::QualType type = object.IgnoreParenImpCasts()->getType();
    std::optional<std::string> place = containerPlace(object);
    if (!place)
      return std::nullopt;
    return cat(type->isPointerType() ? cat("*(", *place, ")") : *place,
               ".size()");
  }
  [[nodiscard]] static const clang::CXXRecordDecl *
  countedClass(clang::QualType type) {
    if (type->isPointerType())
      type = type->getPointeeType();
    const clang::CXXRecordDecl *record =
        type.getNonReferenceType()->getAsCXXRecordDecl();
    if (record == nullptr || !isLibrary(*record))
      return nullptr;
    const std::string name = CxxKinds::qualifiedName(*record);
    // (A `std::string` has one more, which is zero.)
    const core::LibrarySpec &table = core::LibrarySpec::shipped();
    return table.countOf(name, "data") &&
                   !table.classMember(name, "strings", "c_str")
               ? record
               : nullptr;
  }

  /// `expression` as a place and what is added to it.
  [[nodiscard]] std::optional<Sum> sumOf(const clang::Expr &expression) const {
    constexpr std::int64_t Large = 1'000'000'000'000;
    const clang::Expr *e = expression.IgnoreParenImpCasts();
    if (e->isValueDependent() || !e->getType()->isIntegerType())
      return std::nullopt;
    while (const auto *cast = llvm::dyn_cast<clang::ExplicitCastExpr>(e)) {
      const clang::Expr *inner = cast->getSubExpr()->IgnoreParenImpCasts();
      // (`(int)v.size()` is taken to keep the value.)
      if (!inner->getType()->isIntegerType() ||
          ast.getTypeSize(cast->getType()) <
              std::min<std::uint64_t>(32, ast.getTypeSize(inner->getType())))
        return std::nullopt;
      e = inner;
    }
    clang::Expr::EvalResult value;
    if (e->EvaluateAsInt(value, ast)) {
      const std::int64_t constant = wordOf(value.Val.getInt());
      if (constant < -Large || constant > Large)
        return std::nullopt;
      return Sum{.place = {}, .plus = constant};
    }
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(e);
        op != nullptr && op->isAdditiveOp()) {
      std::optional<Sum> left = sumOf(*op->getLHS());
      std::optional<Sum> right = sumOf(*op->getRHS());
      const bool adds = op->getOpcode() == clang::BO_Add;
      if (!left || !right)
        return std::nullopt;
      if (adds && left->place.empty())
        std::swap(left, right);
      if (!right->place.empty())
        return std::nullopt;
      left->plus += adds ? right->plus : -right->plus;
      return left;
    }
    // (`n++` is `n`. The value of `++n` is not below `n`, read before or
    // after.)
    if (const auto *step = llvm::dyn_cast<clang::UnaryOperator>(e);
        step != nullptr && step->isIncrementDecrementOp()) {
      if (step->getOpcode() == clang::UO_PreDec)
        return std::nullopt;
      e = step->getSubExpr();
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e))
      return resultOf(*call);
    std::optional<std::string> place = spelledPlace(e);
    if (!place)
      return std::nullopt;
    return Sum{.place = std::move(*place), .plus = 0};
  }

  /// The number that a call gives, if it is a place of its own: `v.size()`,
  /// or `strlen(s)` for a text that the function only reads.
  [[nodiscard]] std::optional<Sum> resultOf(const clang::CallExpr &call) const {
    std::optional<std::string> place;
    if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(&call)) {
      const clang::CXXMethodDecl *method = member->getMethodDecl();
      if (method == nullptr || call.getNumArgs() != 0 ||
          countedClass(member->getObjectType()) == nullptr ||
          core::LibrarySpec::shipped().countOf(
              CxxKinds::qualifiedName(*method->getParent()), "data") !=
              method->getNameAsString())
        return std::nullopt;
      place = sizePlace(*member->getImplicitObjectArgument());
    } else if (const clang::FunctionDecl *callee = call.getDirectCallee();
               callee != nullptr && call.getNumArgs() == 1) {
      const auto row = libraryRowOf(*callee, 1);
      if (!row || row->entry == nullptr || !row->entry->value ||
          row->entry->value->kind != core::LibTerm::Kind::StringLength)
        return std::nullopt;
      place = lengthPlace(*call.getArg(0));
    }
    if (!place)
      return std::nullopt;
    return Sum{.place = std::move(*place), .plus = 0};
  }

  /// `strlen(s)`, where `s` points to `const` and is only read.
  [[nodiscard]] std::optional<std::string>
  lengthPlace(const clang::Expr &text) const {
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(text.IgnoreParenImpCasts());
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (variable == nullptr || variable->isFileVarDecl() ||
        !variable->getType()->isPointerType() ||
        !variable->getType()->getPointeeType().isConstQualified() ||
        !values.only(*variable))
      return std::nullopt;
    return cat("strlen(", spelledVariable(*variable), ")");
  }

  /// Whether what `count` reads is the same wherever `variable`, which was
  /// made with it, can be named.
  [[nodiscard]] bool stays(const clang::Expr &count,
                           const clang::VarDecl &variable) const {
    const clang::Expr *e = count.IgnoreParenImpCasts();
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
      const auto *read = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
      return read == nullptr ||
             (!read->isFileVarDecl() && values.only(*read) &&
              !read->getType()->isReferenceType() &&
              (llvm::isa<clang::ParmVarDecl>(read) ||
               ast.getSourceManager().isBeforeInTranslationUnit(
                   read->getLocation(), variable.getLocation())));
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
      return !whole.changesMembers && values.only(*member->getMemberDecl()) &&
             stays(*member->getBase(), variable);
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e);
        call != nullptr &&
        (call->getNumArgs() != 1 || !lengthPlace(*call->getArg(0))))
      return false;
    if (llvm::isa<clang::ArraySubscriptExpr, clang::AbstractConditionalOperator,
                  clang::StmtExpr>(e))
      return false;
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e);
        op != nullptr &&
        (op->isIncrementDecrementOp() || op->getOpcode() == clang::UO_Deref))
      return false;
    if (llvm::isa<clang::UnaryExprOrTypeTraitExpr>(e))
      return true;
    return llvm::all_of(e->children(), [&](const clang::Stmt *child) {
      const auto *part = llvm::dyn_cast_or_null<clang::Expr>(child);
      return part != nullptr && stays(*part, variable);
    });
  }

  /// `p` after `T *p = malloc(n * sizeof(T))`: how many elements the block
  /// has that a local was made to point to.
  [[nodiscard]] std::optional<Extent>
  allocated(const clang::VarDecl &variable) const {
    if (!variable.isLocalVarDecl() || !variable.hasLocalStorage() ||
        !variable.getType()->isPointerType())
      return std::nullopt;
    const clang::Expr *made = variable.getInit();
    if (!values.only(variable)) {
      if (made != nullptr &&
          made->isNullPointerConstant(
              ast, clang::Expr::NPC_ValueDependentIsNotNull) ==
              clang::Expr::NPCK_NotNull)
        return std::nullopt;
      made = values.once(variable);
    }
    const auto *call =
        made == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::CallExpr>(made->IgnoreParenCasts());
    const clang::FunctionDecl *callee =
        call == nullptr ? nullptr : call->getDirectCallee();
    const auto *size =
        callee == nullptr ? nullptr : callee->getAttr<clang::AllocSizeAttr>();
    if (size == nullptr)
      return std::nullopt;
    const auto argument = [&](clang::ParamIdx index) -> const clang::Expr * {
      return index.isValid() && index.getASTIndex() < call->getNumArgs()
                 ? call->getArg(index.getASTIndex())
                 : nullptr;
    };
    const clang::Expr *each = argument(size->getElemSizeParam());
    const clang::Expr *many = argument(size->getNumElemsParam());
    const std::int64_t element = sizeOf(variable.getType()->getPointeeType());
    if (each == nullptr || element <= 0 || !stays(*each, variable) ||
        (many != nullptr && !stays(*many, variable)))
      return std::nullopt;
    const auto is = [&](const clang::Expr *e, std::int64_t number) {
      const std::optional<Sum> sum = sumOf(*e);
      return sum && sum->place.empty() && sum->plus == number;
    };
    // `calloc(n, sizeof(T))`, `malloc(n * sizeof(T))`, `malloc(n)`.
    const auto *product =
        llvm::dyn_cast<clang::BinaryOperator>(each->IgnoreParenImpCasts());
    if (many != nullptr) {
      if (is(many, element))
        std::swap(each, many);
      if (!is(each, element))
        return std::nullopt;
    } else if (product != nullptr && product->getOpcode() == clang::BO_Mul &&
               !sumOf(*each)) {
      each = product->getLHS();
      many = product->getRHS();
      if (is(many, element))
        std::swap(each, many);
      if (!is(each, element))
        return std::nullopt;
    } else {
      many = each;
    }
    std::optional<Sum> count = sumOf(*many);
    if (!count)
      return std::nullopt;
    const bool bytes = many == each && element != 1;
    if (bytes && !count->place.empty())
      return std::nullopt;
    Extent extent{.count = *count,
                  .bytes = bytes,
                  .from = Extent::From::Made,
                  .declared = &variable,
                  .name = {},
                  .text = count->place.empty() ? std::to_string(count->plus)
                                               : text(*many)};
    if (bytes) {
      // (Some members of a struct may be in the block where others are not.)
      if (variable.getType()->getPointeeType()->isRecordType() &&
          extent.count.plus % element != 0)
        return std::nullopt;
      extent.bytes = false;
      extent.count.plus /= element;
      extent.text = std::to_string(extent.count.plus);
    }
    return extent;
  }

  /// What is known of the number of elements of a container of the library:
  /// `v.size()`, a template argument, and the number it was made with if
  /// nothing changes it.
  [[nodiscard]] llvm::SmallVector<Extent, 2>
  extentsOf(const clang::Expr &object) {
    const clang::Expr *e = object.IgnoreParenImpCasts();
    const clang::CXXRecordDecl *record =
        e->getType()->isPointerType() ? nullptr : countedClass(e->getType());
    if (record == nullptr)
      return {};
    const bool inside = elementIn(*e).has_value();
    const clang::Expr *outer = e;
    while (const std::optional<Element> element = elementIn(*outer))
      outer = element->base->IgnoreParenImpCasts();
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(outer);
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(outer);
    const clang::ValueDecl *declared = nullptr;
    if (member != nullptr)
      declared = member->getMemberDecl();
    else if (named != nullptr)
      declared = named->getDecl();
    if (declared == nullptr)
      return {};
    llvm::SmallVector<Extent, 2> all;
    if (std::optional<std::string> place = sizePlace(*e))
      all.push_back({.count = {.place = std::move(*place), .plus = 0},
                     .bytes = false,
                     .from = Extent::From::Object,
                     .declared = declared,
                     .name = inside ? text(*e) : "",
                     .text = cat(text(*e), ".size()")});
    // `std::array<T, 4>`, `std::span<T, 4>`.
    if (const auto *made =
            llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
        made != nullptr && made->getTemplateArgs().size() == 2 &&
        made->getTemplateArgs()[1].getKind() ==
            clang::TemplateArgument::Integral) {
      const std::int64_t count =
          wordOf(made->getTemplateArgs()[1].getAsIntegral());
      if (count > 0 && count <= INT32_MAX)
        all.push_back({.count = {.place = {}, .plus = count},
                       .bytes = false,
                       .from = Extent::From::Declared,
                       .declared = declared,
                       .name = inside ? text(*e) : "",
                       .text = std::to_string(count)});
    }
    if (inside)
      return all;
    if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(declared))
      if (std::optional<Extent> made = constructed(*variable))
        all.push_back(*made);
    return all;
  }

  /// `std::vector<int> v(n);`, which nothing resizes.
  [[nodiscard]] std::optional<Extent>
  constructed(const clang::VarDecl &variable) {
    const auto [found, inserted] = counts.try_emplace(&variable, std::nullopt);
    if (!inserted)
      return found->second;
    const auto *built =
        variable.isLocalVarDecl() && variable.hasLocalStorage() &&
                variable.getInit() != nullptr
            ? llvm::dyn_cast<clang::CXXConstructExpr>(
                  variable.getInit()->IgnoreUnlessSpelledInSource())
            : nullptr;
    if (built == nullptr || built->getNumArgs() == 0 ||
        built->isListInitialization())
      return std::nullopt;
    const clang::CXXConstructorDecl &constructor = *built->getConstructor();
    const clang::Expr *count = built->getArg(0);
    if (!constructor.getParamDecl(0)->getType()->isIntegerType() ||
        !count->getType()->isIntegerType() || !stays(*count, variable))
      return std::nullopt;
    const std::optional<Sum> sum = sumOf(*count);
    if (!sum)
      return std::nullopt;
    Contained uses(kinds, variable);
    uses.TraverseStmt(function.getBody());
    if (uses.resized)
      return std::nullopt;
    Extent extent{.count = *sum,
                  .bytes = false,
                  .from = Extent::From::Made,
                  .declared = &variable,
                  .name = {},
                  .text = sum->place.empty() ? std::to_string(sum->plus)
                                             : text(*count)};
    counts[&variable] = extent;
    return extent;
  }
  llvm::DenseMap<const clang::VarDecl *, std::optional<Extent>> counts;

  /// Whether `name`, in the bound of `field` or of `variable`, is a member of
  /// that struct, or a parameter or a variable declared beside it.
  [[nodiscard]] bool namedBeside(llvm::StringRef name,
                                 const clang::FieldDecl *field,
                                 const clang::VarDecl *variable) const {
    const auto isNamed = [&](const clang::NamedDecl *each) {
      return each->getName() == name;
    };
    if (field != nullptr)
      return llvm::any_of(field->getParent()->fields(), isNamed);
    if (llvm::isa_and_nonnull<clang::ParmVarDecl>(variable))
      return llvm::any_of(function.parameters(), isNamed);
    return variable != nullptr &&
           llvm::any_of(variable->getDeclContext()->getRedeclContext()->lookup(
                            &ast.Idents.get(name)),
                        [](const clang::NamedDecl *each) {
                          return llvm::isa<clang::VarDecl>(each);
                        });
  }

  /// The parameter or global `name`, whose value the bound of `of` is.
  [[nodiscard]] const clang::VarDecl *counted(const clang::VarDecl &of,
                                              llvm::StringRef name) const {
    if (const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(&of)) {
      if (parameter->getDeclContext() != &function || !values.only(of))
        return nullptr;
      const auto *const found = llvm::find_if(
          function.parameters(), [&](const clang::ParmVarDecl *each) {
            return each->getName() == name;
          });
      return found != function.param_end() && values.only(**found) &&
                     !(*found)->getType()->isReferenceType()
                 ? *found
                 : nullptr;
    }
    if (!of.isFileVarDecl())
      return nullptr;
    for (const clang::NamedDecl *each :
         of.getDeclContext()->getRedeclContext()->lookup(&ast.Idents.get(name)))
      if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(each))
        return variable;
    return nullptr;
  }

  /// What the declaration of `pointer`, a variable or a member, says of it.
  [[nodiscard]] std::optional<Extent>
  extentOf(const clang::Expr &pointer) const {
    const clang::Expr *e = pointer.IgnoreParenImpCasts();
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(e);
    const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(e);
    const clang::ValueDecl *declared = nullptr;
    if (member != nullptr)
      declared = member->getMemberDecl();
    else if (reference != nullptr)
      declared = reference->getDecl();
    if (declared == nullptr)
      return std::nullopt;
    if (const auto *array = ast.getAsConstantArrayType(e->getType())) {
      const std::uint64_t size = array->getSize().getLimitedValue();
      // (An array of one element at a struct's end may run on.)
      if (size == 0 || size > UINT32_MAX || (member != nullptr && size == 1))
        return std::nullopt;
      return Extent{
          .count = {.place = {}, .plus = static_cast<std::int64_t>(size)},
          .bytes = false,
          .from = Extent::From::Declared,
          .declared = declared,
          .name = {},
          .text = std::to_string(size)};
    }
    const auto *variable = llvm::dyn_cast<clang::VarDecl>(declared);
    for (const TypeAnnotation &annotation :
         annotationsOf(declared->getType(), ast)) {
      const bool bytes = annotation.name == SizedByAnnotation ||
                         annotation.name == SizedByOrNullAnnotation;
      if (!bytes && annotation.name != CountedByAnnotation &&
          annotation.name != CountedByOrNullAnnotation)
        continue;
      Extent extent{.count = {},
                    .bytes = bytes,
                    .from = Extent::From::Declared,
                    .declared = declared,
                    .name = {},
                    .text = annotation.argument};
      const auto *field = llvm::dyn_cast<clang::FieldDecl>(declared);
      const clang::VarDecl *count =
          variable == nullptr ? nullptr
                              : counted(*variable, annotation.argument);
      std::uint32_t constant = 0;
      bool number =
          !llvm::StringRef(annotation.argument).getAsInteger(0, constant);
      // (`WEAVEC_COUNTED_BY(SIZE)`: what no member or variable is named.)
      if (!number && !namedBeside(annotation.argument, field, variable))
        if (const std::optional<std::uint64_t> value =
                constantNamed(annotation.argument);
            value && *value <= std::numeric_limits<std::int32_t>::max()) {
          constant = static_cast<std::uint32_t>(*value);
          number = true;
        }
      if (number) {
        // (A parameter that was stepped is not at its start.)
        if (variable != nullptr && !variable->isFileVarDecl() &&
            (!llvm::isa<clang::ParmVarDecl>(variable) ||
             variable->getDeclContext() != &function ||
             !values.only(*variable)))
          return std::nullopt;
        extent.count.plus = constant;
        return extent;
      }
      if (member != nullptr) {
        std::optional<std::string> object = spelledPlace(member->getBase());
        if (field == nullptr || !object ||
            llvm::none_of(field->getParent()->fields(),
                          [&](const clang::FieldDecl *each) {
                            return each->getName() == annotation.argument;
                          }))
          return std::nullopt;
        extent.count.place =
            cat(*object, member->isArrow() ? "->" : ".", annotation.argument);
        extent.text = cat(spelledObject(*member), annotation.argument);
        return extent;
      }
      if (count == nullptr)
        return std::nullopt;
      extent.count.place = spelledVariable(*count);
      return extent;
    }
    return variable == nullptr ? std::nullopt : allocated(*variable);
  }

  /// All that is known of how many elements `element` is one of.
  [[nodiscard]] llvm::SmallVector<Extent, 2> extentsOf(const Element &element) {
    if (countedClass(element.base->getType()) != nullptr)
      return extentsOf(*element.base);
    if (const std::optional<Extent> extent = extentOf(*element.base))
      return {*extent};
    return {};
  }

  /// `a[n]` for `n` elements.
  void checkElement(const clang::Expr &access) {
    const std::optional<Element> element = elementIn(access);
    if (!element || addresses.contains(&access))
      return;
    const std::optional<Sum> index = sumOf(*element->index);
    if (!index)
      return;
    for (const Extent &extent : extentsOf(*element)) {
      if (!outside(extent, *index, elementOf(access)))
        continue;
      report(access.getExprLoc(), rule::IndexBound,
             cat("'", text(access), "' is always out of bounds: ", has(extent)),
             advice(extent, access));
      return;
    }
  }

  /// The bytes that a row of the table says, as a place and what is added.
  [[nodiscard]] std::optional<Sum>
  sumOf(const core::LibTerm &term,
        llvm::function_ref<const clang::Expr *(unsigned)> argument) const {
    using Kind = core::LibTerm::Kind;
    switch (term.kind) {
    case Kind::Constant:
      return Sum{.place = {}, .plus = term.value};
    case Kind::Argument: {
      const clang::Expr *given = argument(term.arg);
      return given == nullptr ? std::nullopt : sumOf(*given);
    }
    case Kind::StringLength: {
      const clang::Expr *given = argument(term.arg);
      std::optional<std::string> place =
          given == nullptr ? std::nullopt : lengthPlace(*given);
      if (!place)
        return std::nullopt;
      return Sum{.place = std::move(*place), .plus = 0};
    }
    case Kind::Sum: {
      std::optional<Sum> left = sumOf(term.operands[0], argument);
      std::optional<Sum> right = sumOf(term.operands[1], argument);
      if (!left || !right || (!left->place.empty() && !right->place.empty()))
        return std::nullopt;
      if (left->place.empty())
        std::swap(left, right);
      left->plus += right->plus;
      return left;
    }
    default:
      return std::nullopt;
    }
  }

  /// `strcpy(p, s)` after `p = malloc(strlen(s))`, `memcpy(p, a, n + 1)` for
  /// `n` bytes at `a`.
  void checkCall(const clang::CallExpr &call) {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    if (callee == nullptr || callee->getIdentifier() == nullptr ||
        llvm::isa<clang::CXXMethodDecl>(callee))
      return;
    const auto row = libraryRowOf(*callee, call.getNumArgs());
    if (!row || row->entry == nullptr || row->entry->wide)
      return;
    const auto argument = [&](unsigned i) -> const clang::Expr * {
      const int at = row->callArgument(i);
      return at >= 0 && std::cmp_less(at, call.getNumArgs())
                 ? call.getArg(static_cast<unsigned>(at))
                 : nullptr;
    };
    for (unsigned i = 0; i < row->entry->params.size(); ++i) {
      const core::LibraryParam &param = row->entry->params[i];
      const clang::Expr *given = argument(i);
      if (given == nullptr || !param.bytes ||
          param.access == core::LibraryParam::Access::None)
        continue;
      const std::optional<Extent> extent = extentOf(*given);
      const std::optional<Sum> bytes = sumOf(*param.bytes, argument);
      // (Constants alone are the compiler's own warning.)
      if (!extent || !bytes || bytes->place.empty() ||
          bytes->place != extent->count.place ||
          bytes->plus <= extent->count.plus)
        continue;
      const clang::QualType pointee =
          given->IgnoreParenImpCasts()->getType()->getPointeeType();
      if (!extent->bytes && (pointee.isNull() || sizeOf(pointee) != 1))
        continue;
      if (param.bytes->kind == core::LibTerm::Kind::Sum)
        report(call.getExprLoc(), rule::IndexBound,
               cat("'", row->entry->name,
                   "' always writes past the "
                   "end of '",
                   text(*given), "': ", has(*extent)),
               cat("a text ends with a NUL, which needs a byte too: make room "
                   "for '",
                   extent->text, " + 1'"));
      else
        report(call.getExprLoc(), rule::IndexBound,
               cat("'", row->entry->name,
                   "' is given a count past "
                   "the end of '",
                   text(*given), "': ", has(*extent)),
               cat("let it use no more than '", extent->text, "' bytes"));
      return;
    }
  }

  /// `v->`, before the name of a member of the same object.
  [[nodiscard]] std::string
  spelledObject(const clang::MemberExpr &member) const {
    if (llvm::isa<clang::CXXThisExpr>(member.getBase()->IgnoreParenImpCasts()))
      return "";
    return cat(text(*member.getBase()), member.isArrow() ? "->" : ".");
  }

  /// Whether the element at `index` is none of `extent`, whatever the count.
  [[nodiscard]] static bool outside(const Extent &extent, const Sum &index,
                                    std::int64_t element) {
    if (index.place.empty() && index.plus < 0)
      return true;
    if (index.place != extent.count.place)
      return false;
    if (extent.count.place.empty() && extent.bytes)
      return element > 0 && (index.plus + 1) * element > extent.count.plus;
    return index.plus >= extent.count.plus;
  }

  [[nodiscard]] static std::string has(const Extent &extent) {
    return cat("'",
               extent.name.empty() ? extent.declared->getNameAsString()
                                   : extent.name,
               "' has ", quoted(extent), extent.bytes ? " byte" : " element",
               extent.text == "1" ? "" : "s");
  }
  /// (A number stands without quotes.)
  [[nodiscard]] static std::string quoted(const Extent &extent) {
    return extent.count.place.empty() ? extent.text
                                      : cat("'", extent.text, "'");
  }

  /// The first element of what has none.
  void first(const clang::Expr &access, const clang::Expr &pointer) {
    // (Safe C++ has a rule of its own for an end: `index-single`.)
    if (ast.getLangOpts().CPlusPlus || !pointer.getType()->isPointerType() ||
        addresses.contains(placed(&access)))
      return;
    const std::optional<Extent> extent = extentOf(pointer);
    if (!extent || !extent->count.place.empty() || extent->count.plus != 0)
      return;
    report(access.getExprLoc(), rule::IndexBound,
           cat("'", text(access), "' is always out of bounds: ", has(*extent)),
           cat("'", extent->declared->getNameAsString(),
               "' is an end, which is only compared; read the elements before "
               "it, from the start"));
  }

  /// The member that says how many elements there is room for, beside the
  /// count of those in use; null if this is not clear.
  [[nodiscard]] static const clang::FieldDecl *
  capacity(const clang::FieldDecl &pointer, llvm::StringRef count) {
    const clang::FieldDecl *found = nullptr;
    for (const clang::FieldDecl *each : pointer.getParent()->fields()) {
      if (!each->getType()->isIntegerType() ||
          each->getType()->isBooleanType() || each->isBitField() ||
          each->getType()->isEnumeralType() || each->getName() == count ||
          each->getName().empty())
        continue;
      if (found != nullptr)
        return nullptr;
      found = each;
    }
    return found;
  }

  [[nodiscard]] std::string advice(const Extent &extent,
                                   const clang::Expr &access) const {
    const std::int64_t element = elementOf(access);
    if (extent.count.place.empty() && (!extent.bytes || element > 0)) {
      const std::int64_t count =
          extent.count.plus / (extent.bytes ? element : 1);
      return count == 0
                 ? "there is none to read"
                 : cat("the elements are 0 to ", std::to_string(count - 1));
    }
    const bool characters = access.getType()->isAnyCharacterType();
    if (extent.from != Extent::From::Declared) {
      std::string last = cat("the last one is at '", extent.text, " - 1'");
      if (extent.from == Extent::From::Object)
        return last;
      return cat(last,
                 characters ? "; a NUL that is stored after a text is an "
                              "element too: make room for '"
                            : "; if one more is meant, make room for '",
                 extent.text, " + 1'");
    }
    const auto *field = llvm::dyn_cast<clang::FieldDecl>(extent.declared);
    const llvm::StringRef count =
        llvm::StringRef(extent.text).rsplit("->").second.empty()
            ? llvm::StringRef(extent.text)
            : llvm::StringRef(extent.text).rsplit("->").second;
    const std::string name = count.rsplit('.').second.empty()
                                 ? count.str()
                                 : count.rsplit('.').second.str();
    const std::string annotation =
        extent.bytes ? "WEAVEC_SIZED_BY" : "WEAVEC_COUNTED_BY";
    if (field != nullptr)
      if (const clang::FieldDecl *room = capacity(*field, name))
        return cat("a bound says how many elements there is room for, not how "
                   "many are in use: if '",
                   field->getName().str(), "' has room for '",
                   room->getName().str(), "' of them, declare it '", annotation,
                   "(", room->getName().str(), ")'");
    // (`v->items[v->n++] = item;`, after the block grew.)
    if (const std::optional<Element> added = elementIn(access))
      if (const auto *step = llvm::dyn_cast<clang::UnaryOperator>(
              added->index->IgnoreParenImpCasts());
          step != nullptr && step->getOpcode() == clang::UO_PostInc &&
          text(*step->getSubExpr()) == extent.text)
        return cat("count the new element before it is stored: '", extent.text,
                   "++; ", text(*added->base), "[", extent.text,
                   " - 1] = ...;'");
    if (extent.bytes && element != 1)
      return cat("the count is of bytes: divide it by the size of an element");
    if (characters)
      return cat("the last one is at '", extent.text,
                 " - 1'; a NUL that is stored after a text is an element too, "
                 "which the count has to include");
    return cat("the last one is at '", extent.text,
               " - 1'; if there is room for more, let the bound say how many");
  }

  /// `for (…; i <= n; i++)`, and `while (i <= n) { …; i++; }`.
  [[nodiscard]] static std::optional<Turns> turnsOf(clang::ForStmt &loop) {
    Turns turns;
    if (loop.getInc() != nullptr)
      std::tie(turns.index, turns.step) = stepOf(*loop.getInc());
    turns.body = {loop.getBody()};
    const clang::VarDecl *starts = nullptr;
    if (const auto *declares =
            llvm::dyn_cast_or_null<clang::DeclStmt>(loop.getInit());
        declares != nullptr && declares->isSingleDecl()) {
      starts = llvm::dyn_cast<clang::VarDecl>(declares->getSingleDecl());
      turns.start = starts == nullptr ? nullptr : starts->getInit();
    } else if (const auto *assigns =
                   llvm::dyn_cast_or_null<clang::BinaryOperator>(
                       loop.getInit());
               assigns != nullptr && assigns->getOpcode() == clang::BO_Assign) {
      starts = variableIn(*assigns->getLHS());
      turns.start = assigns->getRHS();
    }
    if (turns.index == nullptr)
      turns.index = starts;
    else if (starts != turns.index)
      turns.start = nullptr;
    return complete(std::move(turns), loop.getCond());
  }
  [[nodiscard]] static std::optional<Turns> turnsOf(clang::WhileStmt &loop) {
    auto *body = llvm::dyn_cast_or_null<clang::CompoundStmt>(loop.getBody());
    const auto *last = body == nullptr || body->body_empty()
                           ? nullptr
                           : llvm::dyn_cast<clang::Expr>(body->body_back());
    if (last == nullptr)
      return std::nullopt;
    Turns turns;
    std::tie(turns.index, turns.step) = stepOf(*last);
    turns.body.append(body->body_begin(), std::prev(body->body_end()));
    return complete(std::move(turns), loop.getCond());
  }
  [[nodiscard]] static std::optional<Turns>
  complete(Turns turns, const clang::Expr *condition) {
    if (condition != nullptr)
      turns.condition = llvm::dyn_cast<clang::BinaryOperator>(
          condition->IgnoreParenImpCasts());
    if (turns.index == nullptr || !turns.index->isLocalVarDecl() ||
        turns.index->getType()->isReferenceType())
      return std::nullopt;
    return turns;
  }

  [[nodiscard]] static const clang::VarDecl *
  variableIn(const clang::Expr &expression) {
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(expression.IgnoreParenImpCasts());
    return named == nullptr ? nullptr
                            : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
  }

  /// `i++`, `--i`, `i += 1`: the variable, and 1 or -1 (0 for another step).
  [[nodiscard]] static std::pair<const clang::VarDecl *, int>
  stepOf(const clang::Expr &step) {
    const clang::Expr *e = step.IgnoreParenImpCasts();
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
        unary != nullptr && unary->isIncrementDecrementOp())
      return {variableIn(*unary->getSubExpr()),
              unary->isIncrementOp() ? 1 : -1};
    const auto *adds = llvm::dyn_cast<clang::BinaryOperator>(e);
    if (adds == nullptr || !adds->isCompoundAssignmentOp())
      return {nullptr, 0};
    const auto *by = llvm::dyn_cast<clang::IntegerLiteral>(
        adds->getRHS()->IgnoreParenImpCasts());
    int each = 0;
    if (by != nullptr && by->getValue() == 1) {
      if (adds->getOpcode() == clang::BO_AddAssign)
        each = 1;
      else if (adds->getOpcode() == clang::BO_SubAssign)
        each = -1;
    }
    return {variableIn(*adds->getLHS()), each};
  }

  /// The value of the variable in the last turn that the condition allows.
  [[nodiscard]] std::optional<Sum> lastOf(const Turns &turns) const {
    if (turns.condition == nullptr || turns.step == 0)
      return std::nullopt;
    const clang::Expr *left = turns.condition->getLHS();
    const clang::Expr *right = turns.condition->getRHS();
    clang::BinaryOperatorKind op = turns.condition->getOpcode();
    if (variableIn(*left) != turns.index) {
      std::swap(left, right);
      if (clang::BinaryOperator::isRelationalOp(op))
        op = clang::BinaryOperator::reverseComparisonOp(op);
    }
    const bool up = turns.step > 0;
    const bool reaches = op == (up ? clang::BO_LE : clang::BO_GE);
    if (variableIn(*left) != turns.index ||
        (!reaches && op != clang::BO_NE &&
         op != (up ? clang::BO_LT : clang::BO_GT)))
      return std::nullopt;
    std::optional<Sum> last = sumOf(*right);
    if (last && !reaches)
      last->plus -= turns.step;
    return last;
  }

  /// What the first turn of a loop reads, and the last.
  void checkLoop(const Turns &turns) {
    // What the body changes, and whether each turn runs to its end.
    ReadOnly read;
    LoopBody does;
    for (clang::Stmt *each : turns.body) {
      read.TraverseStmt(each);
      does.TraverseStmt(each);
    }
    if (does.leaves || !read.only(*turns.index))
      return;
    std::optional<Sum> first =
        turns.start == nullptr || neverRuns(turns) || !onlyReads(turns)
            ? std::nullopt
            : sumOf(*turns.start);
    const std::optional<Sum> last = lastOf(turns);
    if (!first && !last)
      return;
    const std::string index = spelledVariable(*turns.index);
    const auto access = [&](const clang::Expr &each) {
      const std::optional<Element> element = elementIn(each);
      const std::optional<Sum> at = sumOf(*element->index);
      if (!at || at->place != index)
        return;
      for (const Extent &extent : extentsOf(*element)) {
        const auto is = [&](const std::optional<Sum> &value) {
          return value && outside(extent,
                                  {.place = value->place,
                                   .plus = value->plus + at->plus},
                                  elementOf(each));
        };
        const bool ends = is(last);
        if ((!ends && !is(first)) ||
            !steady(extent, *element->base, turns, read, does))
          continue;
        const std::string name = turns.index->getNameAsString();
        const std::string spelled = text(*element->index);
        const bool below = (ends ? last : first)->place.empty() &&
                           (ends ? last : first)->plus + at->plus < 0;
        report(each.getExprLoc(), rule::IndexBound,
               cat("'", text(each), "' is out of bounds in the ",
                   ends ? "last" : "first", " turn of its loop, ",
                   ends ? cat("which goes on while '", text(*turns.condition))
                        : cat("where '", name, "' is '", text(*turns.start)),
                   "': ", has(extent)),
               cat(ends ? "let the loop go on only while '"
                        : "let the loop start where '",
                   spelled, below ? " >= 0" : cat(" < ", extent.text), "'"));
        return;
      }
    };
    for (const clang::Stmt *each : turns.body)
      always(each, access);
  }

  /// Whether the condition of a loop only reads its variable, and calls
  /// nothing that could change what is counted.
  [[nodiscard]] static bool onlyReads(const Turns &turns) {
    if (turns.condition == nullptr)
      return false;
    return llvm::none_of(turns.condition->children(),
                         [](const clang::Stmt *side) {
                           const auto *e = llvm::dyn_cast<clang::Expr>(side);
                           return e == nullptr || writes(*e);
                         });
  }
  [[nodiscard]] static bool writes(const clang::Stmt &statement) {
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(&statement);
        op != nullptr && op->isIncrementDecrementOp())
      return true;
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(&statement);
        op != nullptr && op->isAssignmentOp())
      return true;
    return llvm::any_of(statement.children(), [](const clang::Stmt *child) {
      return child != nullptr && writes(*child);
    });
  }

  /// `for (i = 4; i < 4; …)`, by constants.
  [[nodiscard]] bool neverRuns(const Turns &turns) const {
    if (turns.condition == nullptr || turns.start == nullptr)
      return false;
    const std::optional<Sum> start = sumOf(*turns.start);
    const std::optional<Sum> last = lastOf(turns);
    if (!start || !last)
      return false;
    return start->place == last->place &&
           (turns.step > 0 ? start->plus > last->plus
                           : start->plus < last->plus);
  }

  /// The count of `extent` is the same in every turn of a loop.
  [[nodiscard]] bool steady(const Extent &extent, const clang::Expr &base,
                            const Turns &turns, const ReadOnly &read,
                            const LoopBody &does) {
    if (!stands(base, turns, read))
      return false;
    if (countedClass(base.getType()) != nullptr)
      return extent.from != Extent::From::Object ||
             keepsSize(*extent.declared, turns, does, !extent.name.empty());
    if (!read.only(*extent.declared) &&
        !extent.declared->getType()->isArrayType())
      return false;
    if (extent.count.place.empty() || extent.from == Extent::From::Made ||
        llvm::isa<clang::ParmVarDecl>(extent.declared))
      return true;
    const auto *field = llvm::dyn_cast<clang::FieldDecl>(extent.declared);
    if (field == nullptr || does.changesMembers)
      return false;
    return llvm::all_of(
        field->getParent()->fields(), [&](const clang::FieldDecl *each) {
          return !llvm::StringRef(extent.text).ends_with(each->getName()) ||
                 read.only(*each);
        });
  }

  /// Whether `base` names the same object in every turn of a loop.
  [[nodiscard]] static bool stands(const clang::Stmt &base, const Turns &turns,
                                   const ReadOnly &read) {
    const clang::ValueDecl *named = nullptr;
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(&base))
      named = reference->getDecl();
    else if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(&base))
      named = member->getMemberDecl();
    if (named != nullptr &&
        (named == turns.index ||
         (named->getType()->isScalarType() && !read.only(*named))))
      return false;
    return llvm::all_of(base.children(), [&](const clang::Stmt *child) {
      return child == nullptr || stands(*child, turns, read);
    });
  }

  /// Whether no turn of a loop gives `container` other elements (or, `inside`,
  /// one of its elements).
  [[nodiscard]] bool keepsSize(const clang::ValueDecl &container,
                               const Turns &turns, const LoopBody &does,
                               bool inside) {
    Contained uses(kinds, container);
    for (clang::Stmt *each : turns.body)
      uses.TraverseStmt(each);
    if (uses.resized || (inside && uses.within))
      return false;
    if (!does.callsProgram || llvm::isa<clang::ParmVarDecl>(container))
      return true;
    // What the program's functions may reach it through.
    const auto *variable = llvm::dyn_cast<clang::VarDecl>(&container);
    if (variable == nullptr || !variable->hasLocalStorage())
      return false;
    Contained everywhere(kinds, container);
    everywhere.TraverseStmt(function.getBody());
    return !everywhere.kept && !(inside && everywhere.within);
  }

  /// Calls `access` for the elements that `statement` reads or writes each
  /// time it runs.
  template <typename Access>
  void always(const clang::Stmt *statement, const Access &access) {
    if (statement == nullptr ||
        llvm::isa<clang::UnaryExprOrTypeTraitExpr, clang::LambdaExpr>(
            statement))
      return;
    if (const auto *test = llvm::dyn_cast<clang::IfStmt>(statement)) {
      always(test->getInit(), access);
      always(test->getCond(), access);
      return;
    }
    if (const auto *inner = llvm::dyn_cast<clang::ForStmt>(statement)) {
      always(inner->getInit(), access);
      always(inner->getCond(), access);
      return;
    }
    if (!llvm::isa<clang::Expr, clang::CompoundStmt, clang::DeclStmt>(
            statement))
      return;
    if (const auto *choice =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(statement)) {
      always(choice->getCond(), access);
      return;
    }
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(statement);
        op != nullptr && op->isLogicalOp()) {
      always(op->getLHS(), access);
      return;
    }
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(statement);
        op != nullptr && op->getOpcode() == clang::UO_AddrOf)
      addresses.insert(placed(op->getSubExpr()));
    if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(statement);
        cast != nullptr && cast->getCastKind() == clang::CK_ArrayToPointerDecay)
      addresses.insert(placed(cast->getSubExpr()));
    if (const auto *e = llvm::dyn_cast<clang::Expr>(statement);
        e != nullptr && elementIn(*e) && !addresses.contains(e))
      access(*e);
    if (const auto *declares = llvm::dyn_cast<clang::DeclStmt>(statement)) {
      for (const clang::Decl *each : declares->decls())
        if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(each))
          always(variable->getInit(), access);
      return;
    }
    for (const clang::Stmt *child : statement->children())
      always(child, access);
  }
};

} // namespace

void checkIndexes(clang::ASTContext &ast, const clang::FunctionDecl &function,
                  const ConstantNamed &constantNamed,
                  const IndexReport &report) {
  IndexRules(ast, function, constantNamed, report).run();
}

} // namespace weavec::frontend

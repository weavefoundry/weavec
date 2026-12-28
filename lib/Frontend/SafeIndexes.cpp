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
// counted by; `a[n]` for `n` elements; `a[i]` in a loop that goes on while
// `i <= n`. The rule names those, and nothing that is right on some path.
//
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"
#include "weavec/Frontend/SafeCheck.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/Stmt.h"
#include "clang/AST/StmtCXX.h"
#include "clang/Basic/SourceManager.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringRef.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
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
  /// The declaration, and the text of its count.
  const clang::ValueDecl *declared = nullptr;
  std::string text;
};

/// The variables whose value never changes in a function: each use reads it.
class ReadOnly : public clang::RecursiveASTVisitor<ReadOnly> {
public:
  // RecursiveASTVisitor's names.
  // NOLINTBEGIN(readability-identifier-naming)
  bool VisitImplicitCastExpr(clang::ImplicitCastExpr *cast) {
    if (cast->getCastKind() == clang::CK_LValueToRValue)
      loaded.insert(cast->getSubExpr()->IgnoreParens());
    return true;
  }
  bool VisitDeclRefExpr(clang::DeclRefExpr *named) {
    // (The conversion around it was seen first.)
    if (!loaded.contains(named))
      changed.insert(named->getDecl()->getCanonicalDecl());
    return true;
  }
  bool VisitMemberExpr(clang::MemberExpr *member) {
    if (!loaded.contains(member))
      changed.insert(member->getMemberDecl()->getCanonicalDecl());
    return true;
  }
  // NOLINTEND(readability-identifier-naming)

  [[nodiscard]] bool only(const clang::ValueDecl &declaration) const {
    return !changed.contains(declaration.getCanonicalDecl());
  }

private:
  llvm::DenseSet<const clang::Expr *> loaded;
  llvm::DenseSet<const clang::Decl *> changed;
};

/// What the body of a loop does besides reading.
class LoopBody : public clang::RecursiveASTVisitor<LoopBody> {
public:
  /// It may end the loop, or the rest of a turn; or it calls what may change
  /// a member.
  bool leaves = false;
  bool changesMembers = false;

  // RecursiveASTVisitor's names.
  // NOLINTBEGIN(readability-identifier-naming)
  bool VisitStmt(clang::Stmt *statement) {
    leaves =
        leaves ||
        llvm::isa<clang::BreakStmt, clang::ContinueStmt, clang::ReturnStmt,
                  clang::GotoStmt, clang::IndirectGotoStmt, clang::LabelStmt,
                  clang::CXXThrowExpr, clang::StmtExpr, clang::LambdaExpr,
                  clang::CoreturnStmt, clang::CoawaitExpr>(statement);
    return true;
  }
  bool VisitCallExpr(clang::CallExpr *call) {
    const clang::FunctionDecl *callee = call->getDirectCallee();
    if (callee != nullptr && callee->isNoReturn())
      leaves = true;
    const auto mayChange = [](clang::QualType type) {
      const clang::QualType pointee = type->getPointeeType();
      return !pointee.isNull() && !pointee.isConstQualified() &&
             !pointee->isArithmeticType();
    };
    if (llvm::any_of(call->arguments(),
                     [&](const clang::Expr *argument) {
                       return mayChange(argument->getType());
                     }) ||
        llvm::isa<clang::CXXMemberCallExpr, clang::CXXOperatorCallExpr>(call))
      changesMembers = true;
    return true;
  }
  // NOLINTEND(readability-identifier-naming)
};

class IndexRules : public clang::RecursiveASTVisitor<IndexRules> {
  using Base = clang::RecursiveASTVisitor<IndexRules>;

public:
  IndexRules(clang::ASTContext &ast, const clang::FunctionDecl &function,
             const IndexReport &report)
      : ast(ast), function(function), report(report) {}

  void run() {
    clang::Stmt *body = function.getBody();
    values.TraverseStmt(body);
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
  bool TraverseCallExpr(clang::CallExpr *call) {
    return asksObjectSize(*call) || Base::TraverseCallExpr(call);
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
    if (addresses.contains(subscript))
      return true;
    const std::optional<Extent> extent = extentOf(*subscript->getBase());
    const std::optional<Sum> index = sumOf(*subscript->getIdx());
    if (!extent || !index || !outside(*extent, *index, elementOf(*subscript)))
      return true;
    report(
        subscript->getExprLoc(), rule::IndexBound,
        cat("'", text(*subscript), "' is always out of bounds: ", has(*extent)),
        advice(*extent, *subscript));
    return true;
  }
  bool VisitForStmt(clang::ForStmt *loop) {
    checkLoop(*loop);
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-convert-member-functions-to-static)

private:
  clang::ASTContext &ast;
  const clang::FunctionDecl &function;
  const IndexReport &report;
  /// The parameters that hold what they were given.
  ReadOnly values;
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
  [[nodiscard]] std::int64_t
  elementOf(const clang::ArraySubscriptExpr &subscript) const {
    const clang::QualType type = subscript.getType();
    return type->isIncompleteType() || type->isDependentType()
               ? 0
               : ast.getTypeSizeInChars(type).getQuantity();
  }

  /// `expression` as a place and what is added to it.
  [[nodiscard]] std::optional<Sum> sumOf(const clang::Expr &expression) const {
    constexpr std::int64_t Large = std::int64_t{1} << 40;
    const clang::Expr *e = expression.IgnoreParenImpCasts();
    if (e->isValueDependent() || !e->getType()->isIntegerType())
      return std::nullopt;
    while (const auto *cast = llvm::dyn_cast<clang::ExplicitCastExpr>(e)) {
      const clang::Expr *inner = cast->getSubExpr()->IgnoreParenImpCasts();
      if (!inner->getType()->isIntegerType() ||
          ast.getTypeSize(cast->getType()) < ast.getTypeSize(inner->getType()))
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
    std::optional<std::string> place = spelledPlace(e);
    if (!place)
      return std::nullopt;
    return Sum{.place = std::move(*place), .plus = 0};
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
    const clang::ValueDecl *declared =
        member != nullptr      ? member->getMemberDecl()
        : reference != nullptr ? reference->getDecl()
                               : nullptr;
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
          .declared = declared,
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
      Extent extent{
          .count = {}, .bytes = bytes, .declared = declared, .text = {}};
      extent.text = annotation.argument;
      std::uint32_t constant = 0;
      if (!llvm::StringRef(annotation.argument).getAsInteger(0, constant)) {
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
        const auto *field = llvm::dyn_cast<clang::FieldDecl>(declared);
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
      const clang::VarDecl *count =
          variable == nullptr ? nullptr
                              : counted(*variable, annotation.argument);
      if (count == nullptr)
        return std::nullopt;
      extent.count.place = spelledVariable(*count);
      return extent;
    }
    return std::nullopt;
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
    return cat("'", extent.declared->getNameAsString(), "' has ",
               quoted(extent), extent.bytes ? " byte" : " element",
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
  [[nodiscard]] const clang::FieldDecl *
  capacity(const clang::FieldDecl &pointer, llvm::StringRef count) const {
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

  [[nodiscard]] std::string
  advice(const Extent &extent,
         const clang::ArraySubscriptExpr &subscript) const {
    const std::int64_t element = elementOf(subscript);
    if (extent.count.place.empty() && (!extent.bytes || element > 0)) {
      const std::int64_t count =
          extent.count.plus / (extent.bytes ? element : 1);
      return count == 0
                 ? "there is none to read"
                 : cat("the elements are 0 to ", std::to_string(count - 1));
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
    if (extent.bytes && element != 1)
      return cat("the count is of bytes: divide it by the size of an element");
    if (subscript.getType()->isAnyCharacterType())
      return cat("the last one is at '", extent.text,
                 " - 1'; a NUL that is stored after a text is an element too, "
                 "which the count has to include");
    return cat("the last one is at '", extent.text,
               " - 1'; if there is room for more, let the bound say how many");
  }

  /// `for (…; i <= n; i++)`, whose last turn reads `a[i]`.
  void checkLoop(const clang::ForStmt &loop) {
    const auto *condition = loop.getCond() == nullptr
                                ? nullptr
                                : llvm::dyn_cast<clang::BinaryOperator>(
                                      loop.getCond()->IgnoreParenImpCasts());
    if (condition == nullptr || !condition->isRelationalOp() ||
        loop.getInc() == nullptr)
      return;
    const clang::Expr *left = condition->getLHS();
    const clang::Expr *right = condition->getRHS();
    clang::BinaryOperatorKind op = condition->getOpcode();
    if (op == clang::BO_GT || op == clang::BO_GE) {
      std::swap(left, right);
      op = op == clang::BO_GT ? clang::BO_LT : clang::BO_LE;
    }
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(left->IgnoreParenImpCasts());
    const auto *index = named == nullptr
                            ? nullptr
                            : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (index == nullptr || !index->isLocalVarDecl() ||
        index->getType()->isReferenceType() ||
        !stepsByOne(*loop.getInc(), *index))
      return;
    std::optional<Sum> last = sumOf(*right);
    if (!last)
      return;
    last->plus -= op == clang::BO_LT ? 1 : 0;
    // What the body changes, and whether each turn runs to its end.
    auto *body = const_cast<
        clang::Stmt *>( // NOLINT(cppcoreguidelines-pro-type-const-cast)
        loop.getBody());
    ReadOnly read;
    read.TraverseStmt(body);
    LoopBody does;
    does.TraverseStmt(body);
    if (does.leaves || !read.only(*index))
      return;
    const auto access = [&](const clang::ArraySubscriptExpr &subscript) {
      const std::optional<Extent> extent = extentOf(*subscript.getBase());
      std::optional<Sum> at = sumOf(*subscript.getIdx());
      if (!extent || !at || at->place != spelledVariable(*index) ||
          !steady(*extent, read, does))
        return;
      const Sum reached{.place = last->place, .plus = last->plus + at->plus};
      if (!outside(*extent, reached, elementOf(subscript)))
        return;
      report(subscript.getExprLoc(), rule::IndexBound,
             cat("'", text(subscript),
                 "' is out of bounds in the last turn of its loop, which goes "
                 "on while '",
                 text(*condition), "': ", has(*extent)),
             cat("let the loop go on only while '", text(*subscript.getIdx()),
                 " < ", extent->text, "'"));
    };
    always(loop.getBody(), access);
  }

  [[nodiscard]] static bool stepsByOne(const clang::Expr &step,
                                       const clang::VarDecl &index) {
    const auto is = [&](const clang::Expr *e) {
      const auto *named =
          llvm::dyn_cast<clang::DeclRefExpr>(e->IgnoreParenImpCasts());
      return named != nullptr && named->getDecl() == &index;
    };
    const auto *unary =
        llvm::dyn_cast<clang::UnaryOperator>(step.IgnoreParenImpCasts());
    return unary != nullptr && unary->isIncrementOp() &&
           is(unary->getSubExpr());
  }

  /// The count of `extent` is the same in every turn of a loop.
  [[nodiscard]] static bool steady(const Extent &extent, const ReadOnly &read,
                                   const LoopBody &does) {
    if (!read.only(*extent.declared) &&
        !extent.declared->getType()->isArrayType())
      return false;
    if (extent.count.place.empty() ||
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
    if (const auto *subscript =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(statement);
        subscript != nullptr && !addresses.contains(subscript))
      access(*subscript);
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
                  const IndexReport &report) {
  IndexRules(ast, function, report).run();
}

} // namespace weavec::frontend

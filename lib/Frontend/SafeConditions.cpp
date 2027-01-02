//===- SafeConditions.cpp - Conditions in one form ------------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
///
/// \file
/// RFC 0041 amendment 49: `if (!(a && b))`, `if (unlikely(!!p))` and the
/// `assert` of a platform say of `a`, `b` and `p` what `if (!a || !b)` and
/// `if (p)` say. Clang's CFG has a way for each operand of the latter only, so
/// each condition is brought to that form once Clang has built it. What the
/// program says of which way is likely is kept for the code that is made, and
/// out of sight while the rules read. So is a local that is made for the
/// statement right after it: `bool empty = l->n == 0; if (empty)`.
///
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/Stmt.h"
#include "clang/AST/StmtCXX.h"
#include "clang/Basic/Builtins.h"
#include "clang/Basic/SourceManager.h"

#include <algorithm>
#include <array>

namespace weavec::frontend {

namespace {

/// Brings the conditions of one body to their form.
class Shaper {
public:
  Shaper(clang::ASTContext &ast, std::vector<BranchHints::Hint> &hints)
      : ast(ast), hints(hints) {}

  /// The conditions below `statement`.
  // NOLINTNEXTLINE(misc-no-recursion): as deep as the program nests.
  void walk(clang::Stmt *statement) {
    if (statement == nullptr)
      return;
    if (const clang::Expr *condition = conditionOf(*statement))
      for (clang::Stmt *&child : statement->children())
        if (child == condition) {
          shape(child);
          break;
        }
    // (Of `(void)(p || (fail(), 0))`, and of `n = !(a && b)`.)
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(statement);
        binary != nullptr && binary->isLogicalOp())
      for (clang::Stmt *&child : statement->children())
        shape(child);
    for (clang::Stmt *child : statement->children())
      walk(child);
  }

  /// The locals below `slot` that the statement after them reads, once and
  /// first.
  // NOLINTNEXTLINE(misc-no-recursion): as deep as the program nests.
  void findOnce(clang::Stmt *&slot, std::vector<BranchHints::Once> &once,
                std::vector<BranchHints::Block> &blocks) {
    if (slot == nullptr)
      return;
    for (clang::Stmt *&child : slot->children())
      findOnce(child, once, blocks);
    auto *block = llvm::dyn_cast<clang::CompoundStmt>(slot);
    if (block == nullptr || block->size() < 2)
      return;
    // (The last first: `a = …; b = a; return b;`.)
    clang::Stmt *const *const body = block->body_begin();
    std::vector<unsigned> kept{block->size() - 1};
    for (unsigned i = block->size() - 1; i-- > 0;) {
      auto *declared = llvm::dyn_cast<clang::DeclStmt>(body[i]);
      auto *local =
          declared == nullptr || !declared->isSingleDecl()
              ? nullptr
              : llvm::dyn_cast<clang::VarDecl>(declared->getSingleDecl());
      clang::Stmt *next = body[kept.back()];
      std::optional<BranchHints::Once> found =
          local != nullptr && isPlain(*local) ? readBy(*local, *next)
                                              : std::nullopt;
      if (!found) {
        kept.push_back(i);
        continue;
      }
      found->range = declared->getSourceRange();
      found->reader =
          clang::SourceRange(next->getBeginLoc(), found->read->getEndLoc());
      once.push_back(*found);
    }
    if (kept.size() == block->size())
      return;
    std::ranges::reverse(kept);
    std::vector<clang::Stmt *> rest;
    rest.reserve(kept.size());
    for (const unsigned each : kept)
      rest.push_back(body[each]);
    clang::CompoundStmt *without = clang::CompoundStmt::Create(
        ast, rest, block->getStoredFPFeaturesOrDefault(), block->getLBracLoc(),
        block->getRBracLoc());
    blocks.push_back({.slot = &slot,
                      .whole = block,
                      .rest = without,
                      .kept = std::move(kept)});
    slot = without;
  }

  /// How often each local of the body is named.
  llvm::DenseMap<const clang::ValueDecl *, unsigned> named;

private:
  clang::ASTContext &ast;
  std::vector<BranchHints::Hint> &hints;

  /// A local with a value that the program says nothing else of.
  [[nodiscard]] bool isPlain(const clang::VarDecl &local) const {
    const clang::QualType type = local.getType();
    return local.hasLocalStorage() && local.hasInit() && !local.hasAttrs() &&
           named.lookup(&local) == 1 &&
           (type->isScalarType() ||
            (type->isRecordType() &&
             !llvm::isa<clang::InitListExpr>(local.getInit()))) &&
           !type.isVolatileQualified() && !type->isAtomicType() &&
           // (`__auto_type` has those of its value.)
           (annotationsOf(type, ast).empty() ||
            type->getContainedDeducedType() != nullptr) &&
           !local.getInit()->containsErrors() &&
           !local.getInit()->isInstantiationDependent();
  }

  /// Puts what `local` is given where `next` reads it, if that is the first
  /// thing that it does.
  std::optional<BranchHints::Once> readBy(clang::VarDecl &local,
                                          clang::Stmt &next) const {
    clang::Stmt **slot = nullptr;
    bool condition = false;
    const clang::Expr *first = nullptr;
    if (const auto *leaves = llvm::dyn_cast<clang::ReturnStmt>(&next)) {
      first = leaves->getRetValue();
    } else if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(&next)) {
      first = branch->getCond();
      condition = true;
    } else if (const auto *choice = llvm::dyn_cast<clang::SwitchStmt>(&next)) {
      first = choice->getCond();
    }
    for (clang::Stmt *&child : next.children())
      if (child != nullptr && child == first)
        slot = &child;
    if (slot == nullptr)
      return std::nullopt;
    // (An owner that is only tested is the local's, as an error says.)
    if (local.getType()->isPointerType() &&
        !(llvm::isa<clang::ReturnStmt>(next) &&
          llvm::cast<clang::Expr>(*slot)->getType()->isPointerType()))
      return std::nullopt;
    // What is read where `p && …` and `p ? … : …` begin is a condition.
    while (true) {
      auto *e = llvm::cast<clang::Expr>(*slot);
      clang::Stmt **within = nullptr;
      if (auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e);
          binary != nullptr && binary->isLogicalOp())
        within = &*binary->child_begin();
      else if (auto *choice = llvm::dyn_cast<clang::ConditionalOperator>(e))
        within = &*choice->child_begin();
      if (within == nullptr)
        break;
      slot = within;
      condition = true;
    }
    return putIn(local, slot, condition);
  }

  std::optional<BranchHints::Once>
  putIn(clang::VarDecl &local, clang::Stmt **slot, bool condition) const {
    // `c`, `!c`, `c == 0`: to what reads it.
    clang::Stmt **const whole = slot;
    bool no = false;
    bool truthOnly = condition;
    while (!isRead(**slot, local)) {
      auto *e = llvm::cast<clang::Expr>(*slot);
      if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
          unary != nullptr && unary->getOpcode() == clang::UO_LNot) {
        no = !no;
      } else if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e);
                 binary != nullptr && binary->isComparisonOp()) {
        const std::optional<bool> number = constant(*binary->getRHS());
        if (!number || *number || !binary->isEqualityOp())
          truthOnly = false;
        else if (binary->getOpcode() == clang::BO_EQ)
          no = !no;
      } else if (!llvm::isa<clang::ImplicitCastExpr>(e)) {
        return std::nullopt;
      }
      slot = &*e->child_begin();
      if (*slot == nullptr || !llvm::isa<clang::Expr>(*slot))
        return std::nullopt;
    }
    BranchHints::Once found;
    found.local = &local;
    clang::Expr *init = local.getInit();
    clang::Expr *shaped = nullptr;
    if (truthOnly && (local.getType()->isBooleanType() ||
                      within(init)->isKnownToHaveBooleanValue())) {
      Found changed;
      shaped = truth(init, no, changed);
      // (`bool c = p == q;`: with no conversion, where `c` is read.)
      if (!changed.changed) {
        shaped = within(init);
        if (auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(shaped);
            cast != nullptr &&
            cast->getCastKind() == clang::CK_PointerToBoolean)
          shaped = cast->getSubExpr();
        slot = no ? slot : whole;
        no = false;
      } else {
        slot = whole;
      }
    }
    if (shaped == nullptr) {
      found.value = new (ast)
          clang::ParenExpr(init->getBeginLoc(), init->getEndLoc(), init);
      local.setInit(found.value);
      found.used = slot;
      found.read = *slot;
      *slot = init;
      return found;
    }
    // (`bool none = !(a && b); if (none)`: the local has what the condition
    // says, or the opposite.)
    found.value = new (ast)
        clang::ParenExpr(init->getBeginLoc(), init->getEndLoc(), shaped);
    found.opposite = no;
    clang::Expr *value = found.value;
    if (no)
      value = negation(*value);
    else if (!shaped->isKnownToHaveBooleanValue())
      value = negation(*negation(*value));
    if (!clang::ASTContext::hasSameUnqualifiedType(value->getType(),
                                                   local.getType()))
      value = clang::ImplicitCastExpr::Create(
          ast, local.getType().getUnqualifiedType(),
          local.getType()->isBooleanType() ? clang::CK_IntegralToBoolean
                                           : clang::CK_IntegralCast,
          value, nullptr, clang::VK_PRValue, clang::FPOptionsOverride());
    local.setInit(value);
    found.used = slot;
    found.read = *slot;
    *slot = shaped;
    return found;
  }

  /// `local`, as a value.
  static bool isRead(const clang::Stmt &e, const clang::VarDecl &local) {
    const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(&e);
    const auto *name =
        cast == nullptr || cast->getCastKind() != clang::CK_LValueToRValue
            ? nullptr
            : llvm::dyn_cast<clang::DeclRefExpr>(cast->getSubExpr());
    return name != nullptr && name->getDecl() == &local;
  }

  /// What is said of a condition besides its operands.
  struct Found {
    /// Whether anything was taken out or moved.
    bool changed = false;
    /// Whether the program says that the condition holds, or does not.
    std::optional<bool> likely = std::nullopt;
    /// The function that says it.
    clang::Expr *callee = nullptr;
  };

  static clang::Expr *conditionOf(clang::Stmt &statement) {
    if (auto *branch = llvm::dyn_cast<clang::IfStmt>(&statement))
      return branch->isConstexpr() || branch->isConsteval() ? nullptr
                                                            : branch->getCond();
    if (auto *loop = llvm::dyn_cast<clang::WhileStmt>(&statement))
      return loop->getCond();
    if (auto *loop = llvm::dyn_cast<clang::ForStmt>(&statement))
      return loop->getCond();
    if (auto *loop = llvm::dyn_cast<clang::DoStmt>(&statement))
      return loop->getCond();
    if (const auto *choice =
            llvm::dyn_cast<clang::ConditionalOperator>(&statement))
      return choice->getCond();
    return nullptr;
  }

  void shape(clang::Stmt *&slot) {
    auto *condition = llvm::dyn_cast_or_null<clang::Expr>(slot);
    if (condition == nullptr || condition->isInstantiationDependent() ||
        !condition->getType()->isScalarType())
      return;
    // (The scope of a temporary stays around the whole.)
    auto *full = llvm::dyn_cast<clang::ExprWithCleanups>(condition);
    Found found;
    clang::Expr *shaped =
        truth(full != nullptr ? full->getSubExpr() : condition, false, found);
    if (!found.changed || shaped == nullptr)
      return;
    if (full != nullptr)
      full->setSubExpr(shaped);
    else
      slot = shaped;
    if (found.likely && full == nullptr)
      hints.push_back({.slot = &slot,
                       .negated = hint(*shaped, *found.likely, *found.callee)});
  }

  /// `!__builtin_expect(!condition, likely ? 0 : 1)`: what says the same, as
  /// the inner `!`, whose operand is the condition.
  BranchHints::Said hint(clang::Expr &condition, bool likely,
                         clang::Expr &callee) const {
    const clang::SourceLocation at = condition.getBeginLoc();
    clang::UnaryOperator *inner = negation(condition);
    const std::array<clang::Expr *, 2> arguments = {
        clang::ImplicitCastExpr::Create(ast, ast.LongTy, clang::CK_IntegralCast,
                                        inner, nullptr, clang::VK_PRValue,
                                        clang::FPOptionsOverride()),
        clang::IntegerLiteral::Create(
            ast, llvm::APInt(ast.getIntWidth(ast.LongTy), likely ? 0 : 1),
            ast.LongTy, at)};
    clang::Expr *call = clang::CallExpr::Create(ast, &callee, arguments,
                                                ast.LongTy, clang::VK_PRValue,
                                                at, clang::FPOptionsOverride());
    return {.inner = inner, .whole = negation(*asCondition(call))};
  }

  [[nodiscard]] clang::QualType boolean() const {
    return ast.getLangOpts().CPlusPlus ? ast.BoolTy : ast.IntTy;
  }

  [[nodiscard]] clang::UnaryOperator *negation(clang::Expr &operand) const {
    return clang::UnaryOperator::Create(
        ast, &operand, clang::UO_LNot, boolean(), clang::VK_PRValue,
        clang::OK_Ordinary, operand.getBeginLoc(), false,
        clang::FPOptionsOverride());
  }

  /// `operand` as Clang writes it where a condition stands.
  [[nodiscard]] clang::Expr *asCondition(clang::Expr *operand) const {
    const clang::QualType type = operand->getType();
    if (!ast.getLangOpts().CPlusPlus || type->isBooleanType())
      return operand;
    clang::CastKind kind = clang::CK_IntegralToBoolean;
    if (type->isMemberPointerType())
      kind = clang::CK_MemberPointerToBoolean;
    else if (type->hasPointerRepresentation())
      kind = clang::CK_PointerToBoolean;
    else if (type->isRealFloatingType())
      kind = clang::CK_FloatingToBoolean;
    return clang::ImplicitCastExpr::Create(ast, ast.BoolTy, kind, operand,
                                           nullptr, clang::VK_PRValue,
                                           clang::FPOptionsOverride());
  }

  /// `expression` with no parentheses, and with no conversion that leaves
  /// whether it is zero.
  [[nodiscard]] clang::Expr *within(clang::Expr *expression) const {
    while (true) {
      expression = expression->IgnoreParens();
      auto *cast = llvm::dyn_cast<clang::CastExpr>(expression);
      if (cast == nullptr ||
          (!llvm::isa<clang::ImplicitCastExpr, clang::CStyleCastExpr,
                      clang::CXXStaticCastExpr, clang::CXXFunctionalCastExpr>(
              cast)) ||
          cast->getConversionFunction() != nullptr)
        return expression;
      clang::Expr *operand = cast->getSubExpr();
      const clang::QualType from = operand->getType();
      const bool same =
          cast->getCastKind() == clang::CK_IntegralToBoolean ||
          (cast->getCastKind() == clang::CK_IntegralCast &&
           (operand->isKnownToHaveBooleanValue() ||
            (from->isIntegerType() && cast->getType()->isIntegerType() &&
             ast.getIntWidth(from) <= ast.getIntWidth(cast->getType()))));
      if (!same)
        return expression;
      expression = operand;
    }
  }

  /// What is true where `expression` is, or where it is not (`no`).
  // NOLINTNEXTLINE(misc-no-recursion): as deep as the program nests.
  clang::Expr *truth(clang::Expr *expression, bool no, Found &found) const {
    clang::Expr *e = within(expression);
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
        unary != nullptr && unary->getOpcode() == clang::UO_LNot) {
      clang::Expr *operand = unary->getSubExpr();
      const clang::Expr *inner = within(operand);
      const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(inner);
      // (`!p` stays as it is.)
      const bool simple =
          !no && (binary == nullptr || !binary->isLogicalOp()) &&
          !llvm::isa<clang::UnaryOperator>(inner) && !isHint(*inner) &&
          comparedWithZero(*inner) == nullptr && !hasOpposite(*inner);
      if (simple)
        return found.changed ? asCondition(stripped(expression, e))
                             : expression;
      found.changed = true;
      return truth(operand, !no, found);
    }
    if (isHint(*e)) {
      auto *call = llvm::cast<clang::CallExpr>(e);
      clang::Expr::EvalResult value;
      if (call->getArg(1)->EvaluateAsInt(value, ast) && !found.likely) {
        found.likely = value.Val.getInt().getBoolValue() != no;
        found.callee = call->getCallee();
      }
      found.changed = true;
      return truth(call->getArg(0), no, found);
    }
    if (const auto *choice = llvm::dyn_cast<clang::ConditionalOperator>(e))
      if (const std::optional<bool> first = constant(*choice->getTrueExpr()),
          second = constant(*choice->getFalseExpr());
          first && second && *first != *second) {
        found.changed = true;
        return truth(choice->getCond(), no == *first, found);
      }
    if (clang::Expr *compared = comparedWithZero(*e)) {
      found.changed = true;
      return truth(compared,
                   no != (llvm::cast<clang::BinaryOperator>(e)->getOpcode() ==
                          clang::BO_EQ),
                   found);
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e);
        binary != nullptr && binary->isLogicalOp() && no) {
      // (De Morgan's: what each operand says of the program is a way of its
      // own. What is said there of which way is likely goes.)
      found.changed = true;
      Found left;
      Found right;
      clang::Expr *first = truth(binary->getLHS(), true, left);
      clang::Expr *second = truth(binary->getRHS(), true, right);
      return clang::BinaryOperator::Create(
          ast, first, second,
          binary->getOpcode() == clang::BO_LAnd ? clang::BO_LOr
                                                : clang::BO_LAnd,
          boolean(), clang::VK_PRValue, clang::OK_Ordinary,
          binary->getOperatorLoc(), clang::FPOptionsOverride());
    }
    // (`!(a == b)` is `a != b`.)
    if (no && hasOpposite(*e)) {
      const auto *binary = llvm::cast<clang::BinaryOperator>(e);
      return clang::BinaryOperator::Create(
          ast, binary->getLHS(), binary->getRHS(),
          clang::BinaryOperator::negateComparisonOp(binary->getOpcode()),
          binary->getType(), clang::VK_PRValue, clang::OK_Ordinary,
          binary->getOperatorLoc(), clang::FPOptionsOverride());
    }
    clang::Expr *operand =
        found.changed || no ? asCondition(stripped(expression, e)) : expression;
    return no ? negation(*operand) : operand;
  }

  /// Whether `e` compares two values of which another comparison says the
  /// opposite. (Two floating-point numbers may have no order.)
  [[nodiscard]] static bool hasOpposite(const clang::Expr &e) {
    const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(&e);
    return binary != nullptr && binary->isComparisonOp() &&
           binary->getOpcode() != clang::BO_Cmp && !binary->isTypeDependent() &&
           !binary->isValueDependent() &&
           (binary->getLHS()->getType()->isIntegralOrEnumerationType() ||
            binary->getLHS()->getType()->isPointerType());
  }

  /// `expression`, if its type is one that a condition has, or else what is
  /// converted in it.
  [[nodiscard]] clang::Expr *stripped(clang::Expr *expression,
                                      clang::Expr *inner) const {
    return ast.getLangOpts().CPlusPlus && expression->getType()->isBooleanType()
               ? expression
               : inner;
  }

  /// Whether `e` is a number that the program writes, and not zero.
  static std::optional<bool> constant(const clang::Expr &e) {
    const clang::Expr *written = e.IgnoreParenImpCasts();
    if (const auto *number = llvm::dyn_cast<clang::IntegerLiteral>(written))
      return !number->getValue().isZero();
    if (const auto *truth = llvm::dyn_cast<clang::CXXBoolLiteralExpr>(written))
      return truth->getValue();
    return std::nullopt;
  }

  static bool isHint(const clang::Expr &e) {
    const auto *call = llvm::dyn_cast<clang::CallExpr>(&e);
    const unsigned id = call == nullptr ? 0 : call->getBuiltinCallee();
    return (id == clang::Builtin::BI__builtin_expect ||
            id == clang::Builtin::BI__builtin_expect_with_probability) &&
           call->getNumArgs() >= 2;
  }

  /// `e` of `(e) != 0` and `(e) == 0`, where `e` says yes or no itself.
  [[nodiscard]] clang::Expr *comparedWithZero(clang::Expr &e) const {
    const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(&e);
    if (binary == nullptr || !binary->isEqualityOp())
      return nullptr;
    const auto *zero = llvm::dyn_cast<clang::IntegerLiteral>(
        binary->getRHS()->IgnoreParenImpCasts());
    clang::Expr *left = binary->getLHS();
    const clang::Expr *said = within(left);
    return zero != nullptr && zero->getValue().isZero() &&
                   left->getType()->isIntegerType() &&
                   (said->isKnownToHaveBooleanValue() || isHint(*said))
               ? left
               : nullptr;
  }
  [[nodiscard]] clang::Expr *comparedWithZero(const clang::Expr &e) const {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    return comparedWithZero(const_cast<clang::Expr &>(e));
  }
};

} // namespace

void BranchHints::take(const clang::FunctionDecl &function) {
  clang::ASTContext &ast = function.getASTContext();
  if (!function.doesThisDeclarationHaveABody() ||
      function.isDependentContext() ||
      ast.getSourceManager().isInSystemHeader(function.getLocation()))
    return;
  Shaper shaper(ast, hints);
  shaper.walk(function.getBody());
  if (!ast.getLangOpts().CPlusPlus) {
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      if (const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(each))
        ++shaper.named[name->getDecl()];
    });
    const auto settle = [&](clang::Stmt *body) {
      if (body == function.getBody())
        return;
      // (The body's own block is the last.)
      blocks.back().slot = nullptr;
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
      blocks.back().function = const_cast<clang::FunctionDecl *>(&function);
      blocks.back().function->setBody(body);
    };
    clang::Stmt *body = function.getBody();
    const std::size_t before = late.size();
    findLateValues(ast, body, late, blocks);
    settle(body);
    // (Its assignment does not read it.)
    for (const Late &each : llvm::ArrayRef(late).drop_front(before))
      --shaper.named[each.local];
    shaper.findOnce(body, once, blocks);
    settle(body);
    findLateClears(ast, body, blocks, cleared);
    settle(body);
  }
  if (const auto *constructor =
          llvm::dyn_cast<clang::CXXConstructorDecl>(&function))
    for (const clang::CXXCtorInitializer *each : constructor->inits())
      shaper.walk(each->getInit());
}

void BranchHints::hide() {
  if (depth++ != 0)
    return;
  for (const Hint &hint : hints)
    if (*hint.slot == hint.negated.whole)
      *hint.slot = hint.negated.inner->getSubExpr();
  for (const Late &each : late)
    each.local->setInit(each.assign->getRHS());
  for (const Once &each : once)
    *each.used = each.value->getSubExpr();
  for (const Block &block : blocks) {
    clang::Stmt **rest = block.rest->body_begin();
    for (const unsigned each : block.kept) {
      if (each != Block::Made)
        *rest = block.whole->body_begin()[each];
      ++rest;
    }
    if (block.slot != nullptr)
      *block.slot = block.rest;
    else
      block.function->setBody(block.rest);
  }
}

void BranchHints::show() {
  if (--depth != 0)
    return;
  // (What the marks made of a statement or a value goes along.)
  for (const Block &block : llvm::reverse(blocks)) {
    clang::Stmt *const *rest = block.rest->body_begin();
    for (const unsigned each : block.kept) {
      if (each != Block::Made)
        block.whole->body_begin()[each] = *rest;
      ++rest;
    }
    if (block.slot != nullptr)
      *block.slot = block.whole;
    else
      block.function->setBody(block.whole);
  }
  for (const Once &each : llvm::reverse(once)) {
    each.value->setSubExpr(llvm::cast<clang::Expr>(*each.used));
    *each.used = each.read;
  }
  for (const Late &each : late) {
    each.assign->setRHS(each.local->getInit());
    each.local->setInit(each.init);
  }
  for (const Hint &hint : hints)
    if (auto *condition = llvm::dyn_cast<clang::Expr>(*hint.slot)) {
      hint.negated.inner->setSubExpr(condition);
      *hint.slot = hint.negated.whole;
    }
}

std::vector<std::pair<clang::SourceRange, clang::SourceRange>>
BranchHints::moved() const {
  std::vector<std::pair<clang::SourceRange, clang::SourceRange>> ranges =
      cleared;
  ranges.reserve(cleared.size() + once.size());
  for (const Once &each : once)
    ranges.emplace_back(each.range, each.reader);
  return ranges;
}

std::pair<const clang::VarDecl *, bool>
BranchHints::localOf(const clang::Expr &e) const {
  const auto found = llvm::find_if(once, [&](const Once &each) {
    const auto *value = llvm::dyn_cast<clang::Expr>(*each.used);
    return value != nullptr &&
           value->IgnoreParenImpCasts() == e.IgnoreParenImpCasts();
  });
  if (depth == 0 || found == once.end())
    return {nullptr, false};
  return {found->local, found->opposite};
}

} // namespace weavec::frontend

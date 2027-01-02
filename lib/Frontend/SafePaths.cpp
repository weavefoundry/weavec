//===- SafePaths.cpp - Paths that a repeated test keeps apart -------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0043 amendment 123: `bool added = false; if (…) { l->head = n; added =
// true; } … if (!added) free(n);`. Whether `n` still owns its block is what
// `added` says. A path through a function carries the numbers that its flags
// were assigned and the answers of the tests that the function makes more than
// once; a branch that contradicts them is not on it.
//
// A test is a comparison, or a value, that reads locals, members and constants
// and does nothing else. An answer holds until something that the test reads
// may have changed: a local that is assigned; a member of that name, of
// whatever object; anything in memory, at a store that is not to a member, and
// at a call. (A local whose address only calls are given, `open(&f)`, is
// changed by those: amendment 273.)
//
//===----------------------------------------------------------------------===//

#include "SafePaths.h"

#include "DeclOrder.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/Stmt.h"

#include "llvm/ADT/STLExtras.h"

#include <utility>

namespace weavec::frontend {

const clang::Expr *lastCondition(const clang::CFGBlock &block) {
  // (Not one on whether a temporary was made.)
  if (block.succ_size() < 2 ||
      block.getTerminator().getKind() != clang::CFGTerminator::StmtBranch)
    return nullptr;
  for (const clang::CFGElement &element : llvm::reverse(block)) {
    const auto statement = element.getAs<clang::CFGStmt>();
    if (!statement)
      continue;
    const auto *last = llvm::dyn_cast<clang::Expr>(statement->getStmt());
    if (last == nullptr)
      return nullptr;
    last = last->IgnoreParens();
    const auto *full = llvm::dyn_cast<clang::FullExpr>(last);
    return full == nullptr ? last : full->getSubExpr()->IgnoreParens();
  }
  return nullptr;
}

/// `expression` without parentheses and conversions to `bool` or of its
/// own value.
static const clang::Expr *bare(const clang::Expr *expression) {
  return expression->IgnoreParenImpCasts();
}

PathTests::Shape PathTests::shapeOf(const clang::Expr &condition,
                                    const clang::ASTContext &ast) {
  Shape shape;
  const clang::Expr *e = bare(&condition);
  const auto isZero = [&](const clang::Expr *side) {
    if (side->getType()->isPointerType())
      return side->isNullPointerConstant(
                 // (Clang's test reads the context, by a reference that is
                 // not `const`.)
                 // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
                 const_cast<clang::ASTContext &>(ast),
                 clang::Expr::NPC_ValueDependentIsNotNull) !=
             clang::Expr::NPCK_NotNull;
    clang::Expr::EvalResult result;
    return side->getType()->isIntegralOrEnumerationType() &&
           side->EvaluateAsInt(result, ast) && result.Val.getInt().isZero();
  };
  while (true) {
    if (const auto *negated = llvm::dyn_cast<clang::UnaryOperator>(e);
        negated != nullptr && negated->getOpcode() == clang::UO_LNot) {
      shape.negated = !shape.negated;
      e = bare(negated->getSubExpr());
      continue;
    }
    const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e);
    if (binary == nullptr || !binary->isComparisonOp() ||
        binary->getOpcode() == clang::BO_Cmp)
      break;
    const clang::Expr *left = binary->getLHS();
    const clang::Expr *right = binary->getRHS();
    clang::BinaryOperatorKind op = binary->getOpcode();
    if (op == clang::BO_NE || op == clang::BO_GE || op == clang::BO_LE) {
      // (`a <= b` is `!(b < a)`.)
      shape.negated = !shape.negated;
      if (op == clang::BO_LE)
        std::swap(left, right);
      op = op == clang::BO_NE ? clang::BO_EQ : clang::BO_LT;
    } else if (op == clang::BO_GT) {
      std::swap(left, right);
      op = clang::BO_LT;
    }
    if (op == clang::BO_EQ && (isZero(right) || isZero(left))) {
      shape.negated = !shape.negated;
      e = bare(isZero(right) ? left : right);
      continue;
    }
    shape.left = bare(left);
    shape.right = bare(right);
    shape.op = op;
    return shape;
  }
  shape.left = e;
  return shape;
}

llvm::FoldingSetNodeID PathTests::identityOf(const Shape &shape) const {
  llvm::FoldingSetNodeID id;
  id.AddInteger(shape.op);
  llvm::FoldingSetNodeID left;
  shape.left->Profile(left, ast, /*Canonical=*/true);
  if (shape.right == nullptr) {
    id.AddNodeID(left);
    return id;
  }
  llvm::FoldingSetNodeID right;
  shape.right->Profile(right, ast, /*Canonical=*/true);
  // (`a == b` is `b == a`.)
  if (shape.op == clang::BO_EQ && right < left)
    std::swap(left, right);
  id.AddNodeID(left);
  id.AddNodeID(right);
  return id;
}

bool PathTests::reads(const clang::Stmt &expression, Test &out) const {
  if (const auto *e = llvm::dyn_cast<clang::Expr>(&expression);
      e != nullptr &&
      (e->getType().isVolatileQualified() || e->isTypeDependent()))
    return false;
  if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(&expression)) {
    const auto *variable = llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
    if (variable == nullptr)
      return true;
    if (variable->hasLocalStorage() && !addressed(variable))
      out.variables.insert(variable);
    else
      out.memory = true;
    return true;
  }
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(&expression)) {
    const auto *field =
        llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    if (field == nullptr || field->getParent()->isUnion() ||
        field->isAnonymousStructOrUnion())
      out.memory = true;
    else
      out.fields.insert(field);
    return reads(*member->getBase(), out);
  }
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(&expression)) {
    if (unary->isIncrementDecrementOp())
      return false;
    out.memory = out.memory || unary->getOpcode() == clang::UO_Deref;
  } else if (const auto *binary =
                 llvm::dyn_cast<clang::BinaryOperator>(&expression)) {
    if (binary->isAssignmentOp())
      return false;
  } else if (llvm::isa<clang::ArraySubscriptExpr>(expression)) {
    out.memory = true;
  } else if (!llvm::isa<clang::ParenExpr, clang::CastExpr, clang::ConstantExpr,
                        clang::IntegerLiteral, clang::CharacterLiteral,
                        clang::FloatingLiteral, clang::CXXBoolLiteralExpr,
                        clang::CXXNullPtrLiteralExpr, clang::GNUNullExpr,
                        clang::UnaryExprOrTypeTraitExpr>(expression)) {
    return false;
  }
  if (llvm::isa<clang::UnaryExprOrTypeTraitExpr>(expression))
    return true;
  return llvm::all_of(expression.children(), [&](const clang::Stmt *child) {
    return child != nullptr && reads(*child, out);
  });
}

const clang::VarDecl *PathTests::flagOf(const clang::Expr &value) const {
  const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(bare(&value));
  const auto *variable =
      reference == nullptr
          ? nullptr
          : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
  return variable != nullptr && variable->hasLocalStorage() &&
                 variable->getType()->isIntegralOrEnumerationType() &&
                 !variable->getType().isVolatileQualified() &&
                 !addressed(variable)
             ? variable
             : nullptr;
}

// NOLINTNEXTLINE(misc-no-recursion): as many assignments as there are.
std::optional<std::int64_t> PathTests::valueOf(const PathFacts &facts,
                                               const clang::Expr *value) const {
  if (value == nullptr || !value->getType()->isIntegralOrEnumerationType())
    return std::nullopt;
  if (const clang::VarDecl *flag = flagOf(*value)) {
    const auto found = facts.flags.find(flag);
    if (found == facts.flags.end())
      return std::nullopt;
    // (`char c = big;`: the conversion may make another number of it.)
    const clang::QualType type = value->getType();
    if (type->isBooleanType())
      return found->second != 0 ? 1 : 0;
    const std::uint64_t bits = ast.getIntWidth(type);
    const bool isSigned = type->isSignedIntegerOrEnumerationType();
    const std::uint64_t digits = isSigned ? bits - 1 : bits;
    const std::int64_t limit =
        digits >= 63 ? 0
                     : static_cast<std::int64_t>(std::uint64_t{1} << digits);
    const bool fits = found->second < 0
                          ? isSigned && (limit == 0 || found->second >= -limit)
                          : limit == 0 || found->second < limit;
    return fits ? std::optional(found->second) : std::nullopt;
  }
  if (const auto found = facts.choices.find(bare(value));
      found != facts.choices.end())
    return found->second;
  // (`first = other = false;`, whose 0 or 1 is that of any type.)
  if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(bare(value));
      assign != nullptr && assign->getOpcode() == clang::BO_Assign) {
    const std::optional<std::int64_t> number = valueOf(facts, assign->getRHS());
    return number == 0 || number == 1 ? number : std::nullopt;
  }
  clang::Expr::EvalResult result;
  if (!value->EvaluateAsInt(result, ast))
    return std::nullopt;
  return result.Val.getInt().tryExtValue();
}

/// What `(p->error = 1, 0)` is: its last value.
static const clang::Expr *lastOf(const clang::Expr *arm) {
  arm = bare(arm);
  while (const auto *both = llvm::dyn_cast<clang::BinaryOperator>(arm)) {
    if (both->getOpcode() != clang::BO_Comma)
      break;
    arm = bare(both->getRHS());
  }
  return arm;
}

void PathTests::noteSides(const clang::Expr *side,
                          const clang::BinaryOperator &of) {
  side = bare(side);
  const auto *within = llvm::dyn_cast<clang::BinaryOperator>(side);
  if (within == nullptr || !within->isLogicalOp()) {
    sides.emplace(side, &of);
    return;
  }
  // (Of `(a && b) || c` only `b` makes it true.)
  if (within->getOpcode() == of.getOpcode())
    noteSides(within->getLHS(), of);
  noteSides(within->getRHS(), of);
}

const clang::Expr *PathTests::armTaken(const PathFacts &facts,
                                       const clang::Expr *value) const {
  const auto *either = llvm::dyn_cast<clang::ConditionalOperator>(bare(value));
  if (either == nullptr)
    return nullptr;
  if (const auto ran = facts.picked.find(either); ran != facts.picked.end())
    return ran->second == bare(either->getTrueExpr()) ? either->getTrueExpr()
                                                      : either->getFalseExpr();
  if (facts.choices.contains(either))
    return nullptr;
  const bool first = arms.contains(bare(either->getTrueExpr()));
  const bool second = arms.contains(bare(either->getFalseExpr()));
  if (first == second)
    return nullptr;
  return first ? either->getFalseExpr() : either->getTrueExpr();
}

// NOLINTNEXTLINE(misc-no-recursion)
void PathTests::noteArms(const clang::Expr *value) {
  const auto *either =
      llvm::dyn_cast_or_null<clang::ConditionalOperator>(value);
  if (either == nullptr)
    return;
  for (const clang::Expr *arm :
       {either->getTrueExpr(), either->getFalseExpr()}) {
    armOf[bare(arm)] = either;
    noteArms(bare(arm));
  }
}

bool PathTests::tellsBy(const clang::Expr *value) const {
  const auto *either = llvm::dyn_cast<clang::ConditionalOperator>(bare(value));
  return either != nullptr && told.contains(bare(either->getCond()));
}

const clang::VarDecl *PathTests::splitBy(const clang::Expr &value) const {
  const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(bare(&value));
  const auto *variable =
      reference == nullptr
          ? nullptr
          : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
  return variable != nullptr && split.contains(variable) ? variable : nullptr;
}

void PathTests::noteChoice(const clang::Expr *value) {
  value = value == nullptr ? nullptr : bare(value);
  if (value == nullptr || !value->getType()->isIntegralOrEnumerationType())
    return;
  const auto note = [&](const clang::Expr *arm, bool truth) {
    std::optional<std::int64_t> constant = valueOf({}, lastOf(arm));
    if (constant && truth)
      constant = *constant != 0 ? 1 : 0;
    if (constant)
      arms[bare(arm)] = {value, *constant};
    return constant.has_value();
  };
  if (const auto *either = llvm::dyn_cast<clang::ConditionalOperator>(value)) {
    note(either->getTrueExpr(), false);
    note(either->getFalseExpr(), false);
  } else if (const auto *both = llvm::dyn_cast<clang::BinaryOperator>(value);
             both != nullptr && both->isLogicalOp() &&
             note(both->getRHS(), true)) {
    noteSides(both->getLHS(), *both);
  }
}

void PathTests::compares(const Shape &shape, Test &test) const {
  if (const clang::VarDecl *flag = flagOf(*shape.left)) {
    const auto number = shape.right == nullptr ? std::optional<std::int64_t>(0)
                                               : valueOf({}, shape.right);
    if (!number)
      return;
    test.flag = flag;
    test.op = shape.right == nullptr ? clang::BO_NE : shape.op;
    test.number = *number;
    return;
  }
  const clang::VarDecl *flag =
      shape.right == nullptr ? nullptr : flagOf(*shape.right);
  const auto number = flag == nullptr ? std::nullopt : valueOf({}, shape.left);
  if (!number)
    return;
  test.flag = flag;
  test.op = shape.op == clang::BO_LT ? clang::BO_GT : shape.op;
  test.number = *number;
}

std::vector<unsigned> PathTests::testsOf(const clang::Expr &value) const {
  std::vector<unsigned> about;
  const auto same = indices.find(identityOf(shapeOf(value, ast)));
  const clang::VarDecl *flag = flagOf(value);
  for (const auto &[index, test] : llvm::enumerate(known))
    if ((same != indices.end() && same->second == index) ||
        (flag != nullptr && test.flag == flag))
      about.push_back(static_cast<unsigned>(index));
  return about;
}

void PathTests::eachAnswer(
    const PathFacts &facts, const clang::Expr &value,
    const std::function<void(int, std::int64_t, bool)> &then) const {
  if (!value.getType()->isIntegralOrEnumerationType())
    return;
  const Shape shape = shapeOf(value, ast);
  const auto same = indices.find(identityOf(shape));
  const clang::VarDecl *flag = flagOf(value);
  for (const auto &[index, answer] : facts.tests) {
    if (flag != nullptr && known[index].flag == flag)
      then(known[index].op, known[index].number, answer);
    else if (same != indices.end() && same->second == index)
      then(clang::BO_NE, 0, answer != shape.negated);
  }
}

/// What a `return` gives, if that is a number that is not a constant.
static const clang::Expr *givenNumber(const clang::Stmt &statement,
                                      const clang::ASTContext &ast) {
  const auto *ret = llvm::dyn_cast<clang::ReturnStmt>(&statement);
  const clang::Expr *value = ret == nullptr ? nullptr : ret->getRetValue();
  clang::Expr::EvalResult constant;
  return value != nullptr && !value->isValueDependent() &&
                 value->getType()->isIntegralOrEnumerationType() &&
                 !value->EvaluateAsInt(constant, ast)
             ? value
             : nullptr;
}

bool PathTests::find(const clang::CFG &graph) {
  llvm::SmallVector<const clang::Expr *, 8> given;
  llvm::SmallPtrSet<const clang::VarDecl *, 8> tested;
  llvm::SmallPtrSet<const clang::VarDecl *, 8> assigned;
  for (const clang::CFGBlock *block : graph) {
    for (const clang::CFGElement &element : *block) {
      const auto statement = element.getAs<clang::CFGStmt>();
      if (!statement)
        continue;
      const auto gives = [&](const clang::VarDecl *variable,
                             const clang::Expr *value) {
        if (variable != nullptr && value != nullptr) {
          const std::size_t before = arms.size();
          noteChoice(value);
          if (arms.size() != before)
            assigned.insert(variable);
        }
        if (variable != nullptr && value != nullptr && valueOf({}, value))
          assigned.insert(variable);
      };
      if (const auto *assign =
              llvm::dyn_cast<clang::BinaryOperator>(statement->getStmt());
          assign != nullptr && assign->getOpcode() == clang::BO_Assign) {
        gives(flagOf(*assign->getLHS()), assign->getRHS());
        if (splitBy(*assign->getLHS()) != nullptr || tellsBy(assign->getRHS()))
          noteArms(bare(assign->getRHS()));
      }
      // (`rc = 0; done: return rc;`: the caller tests it.)
      if (const auto *ret =
              llvm::dyn_cast<clang::ReturnStmt>(statement->getStmt());
          ret != nullptr && ret->getRetValue() != nullptr)
        if (const clang::VarDecl *flag =
                flagOf(*ret->getRetValue()->IgnoreParenImpCasts()))
          tested.insert(flag);
      // (`if (rc != 0) close(t); return rc;`: what is returned says which way
      // the test went.)
      if (const clang::Expr *value = givenNumber(*statement->getStmt(), ast)) {
        given.push_back(value);
        noteChoice(value);
      }
      if (const auto *declaration =
              llvm::dyn_cast<clang::DeclStmt>(statement->getStmt()))
        for (const clang::Decl *decl : declaration->decls()) {
          const auto *variable = llvm::dyn_cast<clang::VarDecl>(decl);
          if (variable == nullptr || !variable->hasLocalStorage())
            continue;
          if (variable->getType()->isIntegralOrEnumerationType() &&
              !addressed(variable))
            gives(variable, variable->getInit());
          if (variable->getInit() != nullptr &&
              (split.contains(variable) || tellsBy(variable->getInit())))
            noteArms(bare(variable->getInit()));
        }
    }
    if (block->succ_size() != 2 || block->getTerminatorStmt() == nullptr ||
        llvm::isa<clang::SwitchStmt>(block->getTerminatorStmt()))
      continue;
    const clang::Expr *condition = lastCondition(*block);
    if (condition == nullptr)
      continue;
    const Shape shape = shapeOf(*condition, ast);
    noteChoice(shape.left);
    noteChoice(shape.right);
    Test test;
    if (!reads(*shape.left, test) ||
        (shape.right != nullptr && !reads(*shape.right, test)))
      continue;
    for (const clang::Expr *side : {shape.left, shape.right})
      if (const clang::VarDecl *flag =
              side == nullptr ? nullptr : flagOf(*side))
        tested.insert(flag);
    compares(shape, test);
    if (const auto *named =
            shape.right != nullptr
                ? nullptr
                : llvm::dyn_cast<clang::DeclRefExpr>(bare(shape.left)))
      test.pointer = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    const auto [found, added] =
        indices.try_emplace(identityOf(shape), known.size());
    if (added)
      known.push_back(std::move(test));
    ++known[found->second].uses;
  }
  for (const clang::Expr *value : given)
    for (const unsigned test : testsOf(*value))
      ++known[test].uses;
  for (const clang::CFGBlock *block : graph)
    for (const clang::CFGElement &element : *block)
      if (const auto statement = element.getAs<clang::CFGStmt>())
        for (const Copied &copy : copiesIn(*statement->getStmt())) {
          ++known[copy.from].uses;
          ++known[copy.to].uses;
        }
  for (const clang::VarDecl *variable : tested)
    if (assigned.contains(variable))
      flags.insert(variable);
  findAsked(graph);
  return !flags.empty() || !arms.empty() || !split.empty() ||
         llvm::any_of(known, [](const Test &test) { return test.uses > 1; });
}

std::vector<PathTests::Copied>
PathTests::copiesIn(const clang::Stmt &statement) const {
  std::vector<Copied> copies;
  const auto copy = [&](const clang::VarDecl *into, const clang::Expr *value) {
    if (into == nullptr || value == nullptr || !into->hasLocalStorage() ||
        !into->getType()->isPointerType() || addressed(into))
      return;
    const auto from = indices.find(identityOf(shapeOf(*value, ast)));
    if (from == indices.end())
      return;
    for (const auto &[index, test] : llvm::enumerate(known))
      if (test.pointer == into && index != from->second)
        copies.push_back(
            {.from = from->second, .to = static_cast<unsigned>(index)});
  };
  if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(&statement);
      assign != nullptr && assign->getOpcode() == clang::BO_Assign) {
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
            assign->getLHS()->IgnoreParens()))
      copy(llvm::dyn_cast<clang::VarDecl>(named->getDecl()), assign->getRHS());
  } else if (const auto *declaration =
                 llvm::dyn_cast<clang::DeclStmt>(&statement)) {
    for (const clang::Decl *decl : declaration->decls())
      if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(decl))
        copy(variable, variable->getInit());
  }
  return copies;
}

void PathTests::findAsked(const clang::CFG &graph) {
  struct Block {
    Asked uses;
    /// What a path through the block forgets.
    Asked ends;
  };
  PathFacts all;
  for (unsigned i = 0; i < known.size(); ++i)
    all.tests.emplace(i, true);
  for (const auto &locals : {flags, split})
    for (const clang::VarDecl *local : locals)
      all.flags.emplace(local, 0);
  std::vector<Block> blocks(graph.getNumBlockIDs());
  asked.assign(graph.getNumBlockIDs(), {});
  DeclSet<const clang::VarDecl *> returned;
  for (const clang::CFGBlock *block : graph) {
    Block &own = blocks[block->getBlockID()];
    PathFacts left = all;
    const std::function<void(const clang::Stmt *)> names =
        [&](const clang::Stmt *statement) {
          if (statement == nullptr)
            return;
          if (const auto *reference =
                  llvm::dyn_cast<clang::DeclRefExpr>(statement))
            if (const auto *variable =
                    llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
                variable != nullptr &&
                (flags.contains(variable) || split.contains(variable)))
              own.uses.flags.insert(variable);
          llvm::for_each(statement->children(), names);
        };
    for (const clang::CFGElement &element : *block) {
      const auto statement = element.getAs<clang::CFGStmt>();
      if (!statement)
        continue;
      // (`failed = 1;` alone does not ask what it was.)
      const auto *assign =
          llvm::dyn_cast<clang::BinaryOperator>(statement->getStmt());
      const clang::VarDecl *stores =
          assign != nullptr && assign->isAssignmentOp()
              ? flagOf(*assign->getLHS())
              : nullptr;
      if (stores == nullptr && assign != nullptr && assign->isAssignmentOp())
        stores = splitBy(*assign->getLHS());
      if (stores != nullptr && assign->getOpcode() == clang::BO_Assign)
        names(assign->getRHS());
      else if (!llvm::isa<clang::DeclRefExpr>(statement->getStmt()))
        names(statement->getStmt());
      if (const auto *ret =
              llvm::dyn_cast<clang::ReturnStmt>(statement->getStmt());
          ret != nullptr && ret->getRetValue() != nullptr)
        if (const clang::VarDecl *flag = flagOf(*ret->getRetValue()))
          returned.insert(flag);
      if (const clang::Expr *value = givenNumber(*statement->getStmt(), ast))
        for (const unsigned test : testsOf(*value))
          if (left.tests.contains(test))
            own.uses.tests.insert(test);
      for (const Copied &copy : copiesIn(*statement->getStmt()))
        if (left.tests.contains(copy.from))
          own.uses.tests.insert(copy.from);
      PathFacts after = all;
      changeOnly(after, *statement->getStmt());
      std::erase_if(left.tests, [&](const auto &each) {
        return !after.tests.contains(each.first);
      });
      if (stores != nullptr && assign->getOpcode() == clang::BO_Assign)
        left.flags.erase(stores);
    }
    names(block->getTerminatorCondition());
    for (const auto &[test, answer] : all.tests)
      if (!left.tests.contains(test))
        own.ends.tests.insert(test);
    for (const auto &[flag, value] : all.flags)
      if (!left.flags.contains(flag))
        own.ends.flags.insert(flag);
    if (const clang::Expr *condition =
            block->succ_size() == 2 ? lastCondition(*block) : nullptr)
      if (const auto found = indices.find(identityOf(shapeOf(*condition, ast)));
          found != indices.end() && !own.ends.tests.contains(found->second))
        own.uses.tests.insert(found->second);
  }
  // (What is returned is asked for where the function's summary is made.)
  blocks[graph.getExit().getBlockID()].uses.flags.insert(returned.begin(),
                                                         returned.end());
  for (bool changed = true; changed;) {
    changed = false;
    for (const clang::CFGBlock *block : graph) {
      const unsigned id = block->getBlockID();
      Asked &here = asked[id];
      const std::size_t before = here.tests.size() + here.flags.size();
      here.tests.insert(blocks[id].uses.tests.begin(),
                        blocks[id].uses.tests.end());
      here.flags.insert(blocks[id].uses.flags.begin(),
                        blocks[id].uses.flags.end());
      for (const clang::CFGBlock::AdjacentBlock &adjacent : block->succs()) {
        const clang::CFGBlock *next = adjacent.getReachableBlock();
        if (next == nullptr)
          continue;
        for (const unsigned test : asked[next->getBlockID()].tests)
          if (!blocks[id].ends.tests.contains(test))
            here.tests.insert(test);
        for (const clang::VarDecl *flag : asked[next->getBlockID()].flags)
          if (!blocks[id].ends.flags.contains(flag))
            here.flags.insert(flag);
      }
      changed = changed || here.tests.size() + here.flags.size() != before;
    }
  }
}

void PathTests::prune(PathFacts &facts, const clang::CFGBlock &block) const {
  const Asked &from = asked[block.getBlockID()];
  std::erase_if(facts.tests, [&](const auto &each) {
    return !from.tests.contains(each.first);
  });
  std::erase_if(facts.flags, [&](const auto &each) {
    return !from.flags.contains(each.first);
  });
  std::erase_if(facts.origins, [&](const auto &each) {
    return !from.flags.contains(each.first);
  });
}

bool PathTests::decide(PathFacts &facts, const clang::Expr &condition,
                       bool truth) const {
  // (`a || (f(), 0)`: with `a`, it is true.)
  if (const auto side = sides.find(bare(&condition));
      side != sides.end() &&
      truth == (side->second->getOpcode() == clang::BO_LOr))
    facts.choices.insert_or_assign(side->second, truth ? 1 : 0);
  if (const auto says = told.find(bare(&condition));
      says != told.end() && says->second.first == truth)
    facts.origins.insert_or_assign(says->second.second, says->first);
  const Shape shape = shapeOf(condition, ast);
  const bool answer = truth != shape.negated;
  const std::optional<std::int64_t> left = valueOf(facts, shape.left);
  const std::optional<std::int64_t> right = valueOf(facts, shape.right);
  // (What an arm gave was asked for this.)
  facts.choices.erase(shape.left);
  facts.choices.erase(shape.right);
  if (shape.right == nullptr && left)
    return (*left != 0) == answer;
  // (Between a signed and an unsigned type the comparison converts what is
  // negative.)
  const auto isSigned = [](const clang::Expr *side) {
    return side->getType()->isSignedIntegerOrEnumerationType();
  };
  if (left && right &&
      ((*left >= 0 && *right >= 0) ||
       (isSigned(shape.left) && isSigned(shape.right))))
    return (shape.op == clang::BO_EQ ? *left == *right : *left < *right) ==
           answer;
  // `kind == TEXT`, and `!failed`: the number is known from here on.
  if (shape.right == nullptr ? !answer : shape.op == clang::BO_EQ && answer) {
    const bool swapped = shape.right != nullptr && left.has_value();
    const clang::VarDecl *flag = flagOf(swapped ? *shape.right : *shape.left);
    std::optional<std::int64_t> value = 0;
    if (shape.right != nullptr)
      value = swapped ? left : right;
    if (flag != nullptr && flags.contains(flag) && value && *value >= 0)
      facts.flags.insert_or_assign(flag, *value);
  }
  const auto found = indices.find(identityOf(shape));
  if (!answers || found == indices.end() || known[found->second].uses < 2)
    return true;
  const auto [fact, added] = facts.tests.try_emplace(found->second, answer);
  return added || fact->second == answer;
}

void PathTests::forget(PathFacts &facts, const clang::VarDecl *variable) const {
  facts.flags.erase(variable);
  facts.origins.erase(variable);
  std::erase_if(facts.tests, [&](const auto &each) {
    return known[each.first].variables.contains(variable);
  });
}

void PathTests::stored(PathFacts &facts, const clang::Expr &target,
                       const clang::Expr *value) const {
  const clang::Expr *e = target.IgnoreParens();
  const auto *member = llvm::dyn_cast<clang::MemberExpr>(e);
  const auto *field =
      member == nullptr
          ? nullptr
          : llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
  // The variable whose bytes these are.
  const clang::Expr *base = e;
  while (const auto *part = llvm::dyn_cast<clang::MemberExpr>(base)) {
    if (part->isArrow())
      break;
    base = part->getBase()->IgnoreParens();
  }
  if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(base))
    if (const auto *variable =
            llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
        variable != nullptr && variable->hasLocalStorage() &&
        !addressed(variable)) {
      const std::optional<std::int64_t> number =
          e == base && value != nullptr && flags.contains(variable)
              ? valueOf(facts, value)
              : std::nullopt;
      forget(facts, variable);
      if (number)
        facts.flags.insert_or_assign(variable, *number);
      if (value != nullptr)
        facts.choices.erase(bare(value));
      return;
    }
  const bool only = field != nullptr && !field->getParent()->isUnion() &&
                    !field->isAnonymousStructOrUnion() &&
                    field->getType()->isScalarType();
  std::erase_if(facts.tests, [&](const auto &each) {
    const Test &test = known[each.first];
    return test.memory ||
           (only ? test.fields.contains(field) : !test.fields.empty());
  });
}

// NOLINTNEXTLINE(misc-no-recursion)
void PathTests::forgetGiven(PathFacts &facts,
                            const clang::Stmt &argument) const {
  if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(&argument);
      address != nullptr && address->getOpcode() == clang::UO_AddrOf) {
    const clang::Expr *place = address->getSubExpr()->IgnoreParens();
    while (true) {
      if (const auto *part = llvm::dyn_cast<clang::MemberExpr>(place);
          part != nullptr && !part->isArrow())
        place = part->getBase()->IgnoreParens();
      else if (const auto *element =
                   llvm::dyn_cast<clang::ArraySubscriptExpr>(place))
        place = element->getBase()->IgnoreParenImpCasts();
      else
        break;
    }
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(place))
      if (const auto *variable =
              llvm::dyn_cast<clang::VarDecl>(named->getDecl()))
        forget(facts, variable);
  }
  for (const clang::Stmt *child : argument.children())
    if (child != nullptr)
      forgetGiven(facts, *child);
}

void PathTests::change(PathFacts &facts, const clang::Stmt &statement) const {
  std::vector<std::pair<unsigned, bool>> answered;
  for (const Copied &copy : copiesIn(statement))
    if (const auto answer = facts.tests.find(copy.from);
        answer != facts.tests.end())
      answered.emplace_back(copy.to, answer->second);
  changeOnly(facts, statement);
  for (const auto &[test, answer] : answered)
    facts.tests.insert_or_assign(test, answer);
  if (split.empty())
    return;
  if (const auto *arm = llvm::dyn_cast<clang::Expr>(&statement))
    if (const auto found = armOf.find(arm);
        found != armOf.end() && !facts.picked.contains(found->second))
      facts.picked.emplace(found->second, arm);
  const auto given = [&](const clang::VarDecl *variable,
                         const clang::Expr *value) {
    if (value == nullptr)
      return;
    value = bare(value);
    for (auto ran = facts.picked.find(value); ran != facts.picked.end();
         ran = facts.picked.find(value)) {
      value = bare(ran->second);
      facts.picked.erase(ran);
    }
    if (variable != nullptr)
      facts.origins.insert_or_assign(variable, value);
  };
  if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(&statement);
      assign != nullptr && assign->getOpcode() == clang::BO_Assign) {
    given(splitBy(*assign->getLHS()), assign->getRHS());
  } else if (const auto *declaration =
                 llvm::dyn_cast<clang::DeclStmt>(&statement)) {
    for (const clang::Decl *decl : declaration->decls())
      if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(decl);
          variable != nullptr)
        given(split.contains(variable) ? variable : nullptr,
              variable->getInit());
  }
}

void PathTests::changeOnly(PathFacts &facts,
                           const clang::Stmt &statement) const {
  if (const auto *arm = llvm::dyn_cast<clang::Expr>(&statement))
    if (const auto found = arms.find(bare(arm)); found != arms.end())
      facts.choices.insert_or_assign(found->second.first, found->second.second);
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(&statement)) {
    if (binary->isAssignmentOp())
      stored(facts, *binary->getLHS(),
             binary->getOpcode() == clang::BO_Assign ? binary->getRHS()
                                                     : nullptr);
    return;
  }
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(&statement)) {
    if (unary->isIncrementDecrementOp())
      stored(facts, *unary->getSubExpr(), nullptr);
    return;
  }
  if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(&statement)) {
    for (const clang::Decl *decl : declaration->decls())
      if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(decl)) {
        const std::optional<std::int64_t> number =
            variable->getInit() != nullptr && flags.contains(variable)
                ? valueOf(facts, variable->getInit())
                : std::nullopt;
        forget(facts, variable);
        if (number)
          facts.flags.insert_or_assign(variable, *number);
        if (variable->getInit() != nullptr)
          facts.choices.erase(bare(variable->getInit()));
      }
    return;
  }
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(&statement))
    for (const clang::Expr *argument : call->arguments())
      forgetGiven(facts, *argument);
  const auto *e = llvm::dyn_cast<clang::Expr>(&statement);
  if (e == nullptr ||
      !llvm::isa<clang::CallExpr, clang::AtomicExpr, clang::StmtExpr>(e) ||
      leavesMemory(*e))
    return;
  std::erase_if(facts.tests, [&](const auto &each) {
    const Test &test = known[each.first];
    return test.memory || !test.fields.empty();
  });
}

} // namespace weavec::frontend

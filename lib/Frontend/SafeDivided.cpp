//===- SafeDivided.cpp - Bytes given out as memory for objects ------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0054 amendment 32: an arena, a pool or an allocator with a header gives
// out parts of a block of bytes. Safe code writes any value in bytes, so what
// holds a pointer cannot be read there: such a function is code that is not
// safe, which says at run time that it divides the block. Here a value is
// followed back to the bytes it points into, for that mark and for the error of
// a safe function that does the same.
//
//===----------------------------------------------------------------------===//

#include "CodeVisitor.h"
#include "SafeTypes.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/RecursiveASTVisitor.h"

#include "llvm/ADT/SmallPtrSet.h"

namespace weavec::frontend {

/// Whether `pointer` points to bytes: integers, which hold no pointer.
static bool pointsToBytes(clang::QualType pointer) {
  const clang::QualType pointee = pointer->getPointeeType();
  return !pointee.isNull() && pointee->isIntegerType() &&
         !pointee->isBooleanType();
}

static const clang::VarDecl *variableNamed(const clang::Expr &place) {
  const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(&place);
  return reference != nullptr
             ? llvm::dyn_cast<clang::VarDecl>(reference->getDecl())
             : nullptr;
}

/// The member that `place` is, or the variable that is not a local.
static const clang::ValueDecl *keptIn(const clang::Expr &place) {
  const clang::Expr *at = place.IgnoreParens();
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(at))
    return member->getMemberDecl();
  const clang::VarDecl *variable = variableNamed(*at);
  return variable != nullptr && variable->hasGlobalStorage() ? variable
                                                             : nullptr;
}

namespace {

/// Follows a value back to the bytes it points into.
class BytesOf final {
public:
  explicit BytesOf(const clang::Stmt &body) : body(body) {}

  enum class From : std::uint8_t {
    None,
    /// The start of a block, as the allocator gave it.
    Whole,
    /// A pointer into bytes: a part of a block, or a block of bytes.
    Bytes
  };

  /// What the bytes are of, and whether that is an array of them.
  const clang::ValueDecl *root = nullptr;
  bool array = false;

  From follow(const clang::Expr &value) {
    if (++steps > 64)
      return From::None;
    const clang::Expr *at = value.IgnoreParens();
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(at))
      return converted(*cast);
    if (const auto *either = llvm::dyn_cast<clang::ConditionalOperator>(at)) {
      const From yes = follow(*either->getTrueExpr());
      return yes != From::None ? yes : follow(*either->getFalseExpr());
    }
    if (const auto *sum = llvm::dyn_cast<clang::BinaryOperator>(at)) {
      if (sum->getOpcode() == clang::BO_Comma)
        return follow(*sum->getRHS());
      if (!sum->isAdditiveOp() || !sum->getType()->isPointerType())
        return From::None;
      return part(*(sum->getLHS()->getType()->isPointerType() ? sum->getLHS()
                                                              : sum->getRHS()));
    }
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(at)) {
      if (unary->isIncrementDecrementOp())
        return loaded(*unary->getSubExpr()->IgnoreParens());
      const auto *element = unary->getOpcode() == clang::UO_AddrOf
                                ? llvm::dyn_cast<clang::ArraySubscriptExpr>(
                                      unary->getSubExpr()->IgnoreParens())
                                : nullptr;
      return element != nullptr && pointsToBytes(unary->getType())
                 ? part(*element->getBase())
                 : From::None;
    }
    return allocationCall(*at) ? From::Whole : From::None;
  }

private:
  const clang::Stmt &body;
  llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
  unsigned steps = 0;

  From converted(const clang::CastExpr &cast) {
    switch (cast.getCastKind()) {
    case clang::CK_IntegralToPointer:
      return From::Bytes;
    case clang::CK_ArrayToPointerDecay:
      root =
          pointsToBytes(cast.getType()) ? keptIn(*cast.getSubExpr()) : nullptr;
      array = root != nullptr;
      return array ? From::Bytes : From::None;
    case clang::CK_LValueToRValue:
      return loaded(*cast.getSubExpr()->IgnoreParens());
    default:
      return follow(*cast.getSubExpr());
    }
  }

  From part(const clang::Expr &whole) {
    return follow(whole) != From::None ? From::Bytes : From::None;
  }

  From loaded(const clang::Expr &place) {
    const bool ofBytes = pointsToBytes(place.getType());
    if (const clang::ValueDecl *kept = ofBytes ? keptIn(place) : nullptr) {
      root = kept;
      array = false;
      return From::Bytes;
    }
    const clang::VarDecl *variable = variableNamed(place);
    if (variable == nullptr || !variable->hasLocalStorage() ||
        (!ofBytes && !variable->getType()->isVoidPointerType()) ||
        !seen.insert(variable).second)
      return From::None;
    const clang::Expr *first = variable->getInit();
    From from = first != nullptr ? follow(*first) : From::None;
    if (from == From::None)
      from = assigned(body, *variable);
    // (A pointer to bytes gives the block their type.)
    return from == From::Whole && ofBytes ? From::Bytes : from;
  }

  From assigned(const clang::Stmt &statement, const clang::VarDecl &variable) {
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(&statement);
        op != nullptr && op->getOpcode() == clang::BO_Assign &&
        variableNamed(*op->getLHS()->IgnoreParens()) == &variable)
      if (const From from = follow(*op->getRHS()); from != From::None)
        return from;
    for (const clang::Stmt *child : statement.children())
      if (child != nullptr)
        if (const From from = assigned(*child, variable); from != From::None)
          return from;
    return From::None;
  }
};

/// Finds the members that point to bytes and are only ever given blocks that
/// the unit allocates.
class Stores final : public CodeVisitor<Stores> {
public:
  explicit Stores(clang::ASTContext &ast) : ast(ast) {}

  llvm::SmallPtrSet<const clang::ValueDecl *, 8> allocated;
  llvm::SmallPtrSet<const clang::ValueDecl *, 8> others;

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool TraverseFunctionDecl(clang::FunctionDecl *function) {
    const clang::Stmt *outside = std::exchange(body, function->getBody());
    const bool more =
        clang::RecursiveASTVisitor<Stores>::TraverseFunctionDecl(function);
    body = outside;
    return more;
  }
  bool VisitBinaryOperator(const clang::BinaryOperator *op) {
    if (op->getOpcode() == clang::BO_Assign)
      if (const clang::ValueDecl *kept = bytesIn(*op->getLHS()))
        store(*kept, *op->getRHS());
    return true;
  }
  bool VisitUnaryOperator(const clang::UnaryOperator *op) {
    if (op->getOpcode() == clang::UO_AddrOf)
      if (const clang::ValueDecl *kept = bytesIn(*op->getSubExpr()))
        others.insert(kept);
    return true;
  }
  bool VisitInitListExpr(const clang::InitListExpr *list) {
    const clang::RecordDecl *record = list->getType()->getAsRecordDecl();
    if (record == nullptr || record->isUnion())
      return true;
    unsigned at = 0;
    for (const clang::FieldDecl *field : record->fields()) {
      if (field->isUnnamedBitField())
        continue;
      if (at >= list->getNumInits())
        break;
      const clang::Expr *value = list->getInit(at++);
      if (value != nullptr && pointsToBytes(field->getType()))
        store(*field, *value);
    }
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

private:
  clang::ASTContext &ast;
  const clang::Stmt *body = nullptr;

  static const clang::ValueDecl *bytesIn(const clang::Expr &place) {
    return pointsToBytes(place.getType()) ? keptIn(place) : nullptr;
  }

  void store(const clang::ValueDecl &kept, const clang::Expr &value) {
    if (llvm::isa<clang::ImplicitValueInitExpr>(value) ||
        value.isNullPointerConstant(ast,
                                    clang::Expr::NPC_ValueDependentIsNotNull) !=
            clang::Expr::NPCK_NotNull)
      return;
    if (body != nullptr) {
      BytesOf from(*body);
      if (from.follow(value) != BytesOf::From::None && from.root == nullptr) {
        allocated.insert(&kept);
        return;
      }
    }
    others.insert(&kept);
  }
};

} // namespace

bool DividedMemory::divides(const clang::Expr &value, const clang::Stmt &body) {
  return BytesOf(body).follow(value) == BytesOf::From::Bytes;
}

const clang::ValueDecl *
DividedMemory::bytesOf(const clang::Expr &value,
                       const clang::FunctionDecl &function) {
  const clang::Stmt *body = function.getBody();
  if (body == nullptr)
    return nullptr;
  BytesOf from(*body);
  if (from.follow(value) != BytesOf::From::Bytes || from.root == nullptr)
    return nullptr;
  if (from.array)
    return from.root;
  if (!llvm::isa<clang::FieldDecl>(from.root))
    return nullptr;
  if (!looked) {
    looked = true;
    Stores stores(ast);
    stores.TraverseDecl(ast.getTranslationUnitDecl());
    for (const clang::ValueDecl *each : stores.allocated)
      if (!stores.others.contains(each))
        blocks.insert(each);
  }
  return blocks.contains(from.root) ? from.root : nullptr;
}

} // namespace weavec::frontend

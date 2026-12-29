//===- SafePositions.h - Pointers that may be an array's end ----*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_LIB_FRONTEND_SAFEPOSITIONS_H
#define WEAVEC_LIB_FRONTEND_SAFEPOSITIONS_H

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/Type.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"

#include <optional>

namespace weavec::frontend {

struct SafeUnit;

/// RFC 0056 amendment 74: which pointers to structs may be where an array
/// ends, and so point to no object. A declaration of the program says that a
/// pointer is null or points to one, and what is stored there is compared; a
/// local, what a lambda captures, what a reference or a pointer to a pointer
/// leads to and the parts of a `std::pair` hold any pointer.
class PointerPlaces {
public:
  PointerPlaces(clang::ASTContext &ast, const SafeUnit &unit)
      : ast(ast), unit(unit) {}

  /// Whether the pointer `expression`, or what the place `expression` holds,
  /// may be the end of an array.
  bool mayEnd(const clang::Expr &expression);
  /// Whether `expression`, a call of the library, keeps the pointer that is its
  /// argument `index` (after the object it calls a member function of) where
  /// it is read as a pointer to an object: an element of a container, a member
  /// of an object that it makes, a parameter of a function of the program that
  /// it calls.
  [[nodiscard]] static bool keepsObject(const clang::Expr &expression,
                                        unsigned index);
  /// Whether `expression` names a pointer that a declaration of the program
  /// says points to an object: a member or a global.
  [[nodiscard]] bool declares(const clang::Expr &expression) const;
  /// Whether an array of `type`, or of what begins with one, is a member of
  /// some class that the unit has, so that its end may be other members of the
  /// object. (Of any other array, the end is the end of a block, which the
  /// shadow tells.)
  bool endsInside(clang::QualType type);

  /// Whether the C library cuts the objects of the struct `type` short
  /// (`struct dirent`; the table's `cut`), so that a pointer to one is not to
  /// all its bytes (RFC 0042 amendment 28).
  [[nodiscard]] static bool cutShort(clang::QualType type,
                                     const clang::ASTContext &ast);
  /// Whether `type` is an array of structs, or a `std::array` of them.
  [[nodiscard]] static bool arrayOfStructs(clang::QualType type,
                                           const clang::ASTContext &ast);
  /// Whether `array`, a member of an object, is an array of structs whose end
  /// is not the end of memory that holds a pointer: a pointer to an element
  /// may be read where only the runtime tells that it is at the end.
  [[nodiscard]] bool endsAtMembers(const clang::MemberExpr &array) const;

private:
  /// What a local pointer is given, in the whole function that declares it.
  struct Values {
    llvm::SmallVector<const clang::Expr *, 2> given;
    /// Its address is taken, or something else gives it a value.
    bool any = false;
    /// It is stepped, inside what it points into or to its end.
    bool stepped = false;
  };
  clang::ASTContext &ast;
  const SafeUnit &unit;
  llvm::DenseMap<const clang::VarDecl *, Values> locals;
  llvm::DenseMap<const clang::VarDecl *, bool> answers;
  llvm::DenseSet<const clang::Decl *> read;
  std::optional<llvm::DenseSet<const clang::Decl *>> inside;

  /// Whether `member` is a pointer that nothing says points to an object.
  [[nodiscard]] bool isPosition(const clang::MemberExpr &member) const;
  bool value(const clang::Expr &expression, unsigned depth);
  bool place(const clang::Expr &expression, unsigned depth);
  bool result(const clang::CallExpr &call, unsigned depth);
  bool local(const clang::VarDecl &variable, unsigned depth);
  /// What `*pointer` holds, or any element of what it points into.
  bool pointee(const clang::Expr &pointer, unsigned depth);
  /// The same of the pointer that the place `expression` holds.
  bool pointeeOfPlace(const clang::Expr &expression, unsigned depth);
  const Values &valuesOf(const clang::VarDecl &variable);
  void findInside();
};

} // namespace weavec::frontend

#endif // WEAVEC_LIB_FRONTEND_SAFEPOSITIONS_H

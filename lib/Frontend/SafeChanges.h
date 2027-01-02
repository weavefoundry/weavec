//===- SafeChanges.h - Changes of owners no rule follows -------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0062: where a safe function of a fast C unit changes an owner by a path
// that the rules of ownership do not follow (through a reference, a global, or
// what a call returned), the types of what is borrowed there are held while the
// change is made, and no block of them is reused without a sweep. The places
// are marked in the AST before the function's code is made, and what each mark
// does is decided when the unit's functions are all known.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_LIB_FRONTEND_SAFECHANGES_H
#define WEAVEC_LIB_FRONTEND_SAFECHANGES_H

#include "clang/AST/Type.h"

#include "llvm/ADT/STLFunctionalExtras.h"

#include <cstdint>
#include <memory>

namespace clang {
class ASTContext;
class Expr;
class FunctionDecl;
class Stmt;
} // namespace clang

namespace weavec::frontend {

struct SafeUnit;
struct TypeSet;
class TypeMarks;

/// The pointers that `statement` reads from a place to give them to another,
/// or to a call: what a mark can keep the block of (RFC 0062 §5).
void eachGiven(const clang::Stmt &statement, const clang::ASTContext &ast,
               llvm::function_ref<void(const clang::Expr &value)> visit);
bool givesPointer(const clang::Stmt &statement, const clang::ASTContext &ast);

/// RFC 0062 §2: the bit of a type; what a block of it holds, by value.
std::uint64_t typeBit(clang::QualType type, const clang::ASTContext &ast);
TypeSet blockTypes(clang::QualType type, const clang::ASTContext &ast);
/// RFC 0068, amendment 5: the bits of a C++ type and of all that an object of
/// it owns.
std::uint64_t ownedTypes(clang::QualType type, const clang::ASTContext &ast);

/// RFC 0062 §8: what a C++ unit says of its globals, and of the structs that a
/// C unit knows by their names alone: any type.
void addCxxLeads(clang::ASTContext &ast, SafeUnit &unit);

class UnfollowedChanges {
public:
  UnfollowedChanges(clang::ASTContext &ast, SafeUnit &unit, TypeMarks &marks);
  ~UnfollowedChanges();
  UnfollowedChanges(const UnfollowedChanges &) = delete;
  UnfollowedChanges &operator=(const UnfollowedChanges &) = delete;

  /// Finds what a safe function changes and what it borrows there, from its
  /// body as it was written (once).
  void find(clang::FunctionDecl &function);
  /// Marks those places, after the function's other marks.
  void mark(clang::FunctionDecl &function);
  /// Decides what each mark does, once every function was found and the rules
  /// have run.
  void decide();

private:
  class Impl;
  std::unique_ptr<Impl> impl;
};

} // namespace weavec::frontend

#endif // WEAVEC_LIB_FRONTEND_SAFECHANGES_H

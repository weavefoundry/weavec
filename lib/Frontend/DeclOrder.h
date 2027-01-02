//===- DeclOrder.h - Maps and sets of declarations --------------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
///
/// \file
/// Maps and sets of declarations, and of types, that are walked in the order of
/// the source. (By their addresses, what the rules say of a function would
/// depend on where the declarations happen to be in memory.)
///
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_LIB_FRONTEND_DECLORDER_H
#define WEAVEC_LIB_FRONTEND_DECLORDER_H

#include "clang/AST/Decl.h"
#include "clang/AST/DeclBase.h"
#include "clang/AST/Type.h"

#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>

namespace weavec::frontend {

/// Where a declaration stands; of several at one place, as instances of a
/// template are, the one that was made first.
struct DeclOrder {
  bool operator()(const clang::Decl *a, const clang::Decl *b) const {
    if (a == b || a == nullptr || b == nullptr)
      return a == nullptr && b != nullptr;
    const auto first = a->getLocation().getRawEncoding();
    const auto second = b->getLocation().getRawEncoding();
    return first != second ? first < second : a->getID() < b->getID();
  }
  bool operator()(unsigned a, unsigned b) const { return a < b; }
  /// By the first, then by the second.
  template <typename First, typename Second>
  bool operator()(const std::pair<First, Second> &a,
                  const std::pair<First, Second> &b) const {
    return a.first != b.first ? (*this)(a.first, b.first)
                              : (*this)(a.second, b.second);
  }
};

template <typename Key, typename Value>
using DeclMap = std::map<Key, Value, DeclOrder>;
template <typename Key>
using DeclSet = std::set<Key, DeclOrder>;

/// Structs and the like by their declarations, which come first; then the
/// others, by what they are.
struct TypeOrder {
  // NOLINTNEXTLINE(misc-no-recursion): over the pointees.
  bool operator()(const clang::Type *a, const clang::Type *b) const {
    if (a == b || a == nullptr || b == nullptr)
      return a == nullptr && b != nullptr;
    const clang::TagDecl *first = a->getAsTagDecl();
    const clang::TagDecl *second = b->getAsTagDecl();
    if (first != nullptr || second != nullptr) {
      if (first == nullptr || second == nullptr)
        return first != nullptr;
      if (first->getCanonicalDecl() != second->getCanonicalDecl())
        return DeclOrder()(first->getCanonicalDecl(),
                           second->getCanonicalDecl());
    }
    if (a->getTypeClass() != b->getTypeClass())
      return a->getTypeClass() < b->getTypeClass();
    if (const auto *kind = llvm::dyn_cast<clang::BuiltinType>(a))
      return kind->getKind() < llvm::cast<clang::BuiltinType>(b)->getKind();
    const clang::QualType to = a->getPointeeType();
    const clang::QualType other = b->getPointeeType();
    if (!to.isNull() && !other.isNull() && to != other) {
      if (to.getTypePtr() != other.getTypePtr())
        return (*this)(to.getTypePtr(), other.getTypePtr());
      return to.getCVRQualifiers() < other.getCVRQualifiers();
    }
    const std::string said = clang::QualType(a, 0).getAsString();
    const std::string beside = clang::QualType(b, 0).getAsString();
    return said != beside ? said < beside : a < b;
  }
};

using OrderedTypes = std::set<const clang::Type *, TypeOrder>;
template <typename Value>
using TypeMap = std::map<const clang::Type *, Value, TypeOrder>;

} // namespace weavec::frontend

#endif // WEAVEC_LIB_FRONTEND_DECLORDER_H

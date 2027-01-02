//===- SafeThreads.cpp - Locks and threads in safe C ------------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0067. A lock guards the struct it is a member of: the other members are
// used while the function holds it, or while no other thread has the object
// (§3). What a thread is given is shared, given away or lent until it was
// joined (§5). A dataflow over Clang's CFG with, at each point, the locks that
// are held, the objects that only this function has, the pointers that lead
// into what a lock guards, and what threads have been lent.
//
//===----------------------------------------------------------------------===//

#include "SafeThreads.h"

#include "SafeCheckImpl.h"
#include "SafePaths.h"
#include "SafeTypes.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ParentMap.h"
#include "clang/AST/RecordLayout.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/Stmt.h"
#include "clang/Analysis/CFG.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Lex/Lexer.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringExtras.h"

#include <deque>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace weavec::frontend {

namespace rule {
constexpr llvm::StringLiteral ThreadSend = "thread-send";
constexpr llvm::StringLiteral ThreadShare = "thread-share";
constexpr llvm::StringLiteral ThreadLent = "thread-lent";
constexpr llvm::StringLiteral LockHeld = "lock-held";
constexpr llvm::StringLiteral StaleBorrow = "stale-borrow";
constexpr llvm::StringLiteral Escape = "escape";
constexpr llvm::StringLiteral NotModeled = "not-modeled";
} // namespace rule

using Does = core::LibThread::Does;

//===----------------------------------------------------------------------===//
// Kinds of types (§2)
//===----------------------------------------------------------------------===//

std::optional<llvm::StringRef> libraryType(clang::QualType type,
                                           const clang::ASTContext &ast) {
  while (const clang::ArrayType *array = ast.getAsArrayType(type))
    type = array->getElementType();
  while (!type.isNull()) {
    const auto *named = type->getAs<clang::TypedefType>();
    if (named == nullptr)
      return std::nullopt;
    const clang::TypedefNameDecl *declaration = named->getDecl();
    if (const auto kind =
            core::LibrarySpec::shipped().type(declaration->getName().str());
        kind &&
        ast.getSourceManager().isInSystemHeader(declaration->getLocation()))
      return llvm::StringRef(kind->data(), kind->size());
    type = named->desugar();
  }
  return std::nullopt;
}

static bool saysOwner(clang::QualType type, const clang::ASTContext &ast) {
  return hasAnnotation(annotationsOf(type, ast), OwnedAnnotation);
}

static const clang::RecordDecl *definitionOf(clang::QualType type) {
  const clang::RecordDecl *record = type->getAsRecordDecl();
  return record == nullptr ? nullptr : record->getDefinition();
}

bool ThreadKinds::handle(clang::QualType type) const {
  if (type->isPointerType() && !libraryType(type, ast))
    type = type->getPointeeType();
  return libraryType(type, ast) == "thread";
}

const clang::FieldDecl *ThreadKinds::lockOf(const clang::RecordDecl &record) {
  const auto [found, first] = locks.try_emplace(&record, nullptr);
  if (!first)
    return found->second;
  const clang::FieldDecl *lock = nullptr;
  if (!record.isUnion())
    for (const clang::FieldDecl *field : record.fields()) {
      if (field->getType()->isArrayType() ||
          libraryType(field->getType(), ast) != "lock")
        continue;
      if (lock != nullptr)
        return nullptr;
      lock = field;
    }
  locks[&record] = lock;
  return lock;
}

const clang::FieldDecl *ThreadKinds::lockOf(clang::QualType type) {
  const clang::RecordDecl *record = definitionOf(type);
  return record == nullptr ? nullptr : lockOf(*record);
}

bool ThreadKinds::hasThreads(clang::QualType type, unsigned depth) const {
  const clang::RecordDecl *record = definitionOf(type);
  return record != nullptr && depth < 4 &&
         llvm::any_of(
             record->fields(),
             [&](const clang::FieldDecl *field) {
               clang::QualType each = field->getType();
               if (each->isPointerType() && saysOwner(each, ast))
                 each = each->getPointeeType();
               return handle(field->getType()) || hasThreads(each, depth + 1);
             });
}

bool ThreadKinds::settles(clang::QualType type, unsigned depth) {
  while (const clang::ArrayType *array = ast.getAsArrayType(type))
    type = array->getElementType();
  if (type->isPointerType()) {
    const clang::QualType pointee = type->getPointeeType();
    // (An owner's block: a use that could change it is one of the member.)
    return pointee->isFunctionType() || shareable(pointee) ||
           ((pointee.isConstQualified() || saysOwner(type, ast)) &&
            frozen(pointee));
  }
  const clang::RecordDecl *record = type->getAsRecordDecl();
  if (record == nullptr)
    return true;
  record = record->getDefinition();
  return record != nullptr && depth < 8 &&
         llvm::all_of(
             record->fields(),
             [&](const clang::FieldDecl *field) {
               return settles(field->getType(), depth + 1);
             });
}

bool ThreadKinds::guards(clang::QualType type, unsigned depth) {
  while (const clang::ArrayType *array = ast.getAsArrayType(type))
    type = array->getElementType();
  const clang::RecordDecl *record = definitionOf(type);
  return record != nullptr && depth < 8 &&
         (lockOf(*record) != nullptr || isLoose(*record) ||
          llvm::any_of(
              record->fields(),
              [&](const clang::FieldDecl *field) {
                return guards(field->getType(), depth + 1);
              }));
}

bool ThreadKinds::loosen(clang::QualType type) {
  if (!mayLoosen(type) ||
      !loose.insert(definitionOf(type)->getCanonicalDecl()).second)
    return false;
  mayBeLoose.clear();
  return true;
}

const clang::RecordDecl *ThreadKinds::hidden(clang::QualType type) const {
  const clang::RecordDecl *record = type->getAsRecordDecl();
  return record == nullptr || record->getDefinition() != nullptr ||
                 ast.getLangOpts().CPlusPlus || libraryType(type, ast) ||
                 ast.getSourceManager().isInSystemHeader(record->getLocation())
             ? nullptr
             : llvm::cast<clang::RecordDecl>(record->getCanonicalDecl());
}

bool ThreadKinds::assume(clang::QualType type) {
  const clang::RecordDecl *record = hidden(type);
  return record != nullptr && assumed.insert(record).second;
}

bool ThreadKinds::mayLoosen(clang::QualType type) {
  const clang::RecordDecl *record = definitionOf(type);
  if (record == nullptr)
    return false;
  if (const auto known = mayBeLoose.find(record); known != mayBeLoose.end())
    return known->second;
  const bool may =
      !record->isUnion() && lockOf(*record) == nullptr &&
      !ast.getSourceManager().isInSystemHeader(record->getLocation()) &&
      llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
        return field->getType()->isAtomicType() || guards(field->getType());
      });
  mayBeLoose[record] = may;
  return may;
}

bool ThreadKinds::frozen(clang::QualType type, unsigned depth) {
  while (const clang::ArrayType *array = ast.getAsArrayType(type))
    type = array->getElementType();
  if (type->isFunctionPointerType())
    return true;
  if (type->isPointerType()) {
    const clang::QualType pointee = type->getPointeeType();
    if (pointee->isVoidType())
      return false;
    return (pointee.isConstQualified() || saysOwner(type, ast) ||
            shareable(pointee, depth + 1)) &&
           (depth > 8 || frozen(pointee, depth + 1));
  }
  if (type->isAtomicType() || libraryType(type, ast))
    return true;
  const clang::RecordDecl *record = type->getAsRecordDecl();
  if (record == nullptr)
    return true;
  record = record->getDefinition();
  if (record == nullptr)
    return false;
  return depth > 8 ||
         llvm::all_of(record->fields(), [&](const clang::FieldDecl *field) {
           return frozen(field->getType(), depth + 1);
         });
}

bool ThreadKinds::readable(clang::QualType type, bool changes,
                           std::set<std::pair<const clang::Type *, bool>> &seen,
                           std::set<std::string> &types) {
  while (const clang::ArrayType *array = ast.getAsArrayType(type))
    type = array->getElementType();
  if (type->isFunctionType() || type->isFunctionPointerType() ||
      type->isAtomicType() || libraryType(type, ast) || shareable(type))
    return true;
  if (type->isPointerType()) {
    const clang::QualType pointee = type->getPointeeType();
    if (pointee->isVoidType())
      return false;
    // (What an object owns is changed only through a pointer that may change
    // the object.)
    const bool below =
        !pointee.isConstQualified() && (changes || !saysOwner(type, ast));
    // (The link knows what is in it.)
    if (const clang::RecordDecl *named = hidden(pointee)) {
      types.insert((below ? "hidden " : "hidden const ") +
                   named->getName().str());
      return true;
    }
    return readable(pointee, below, seen, types);
  }
  const clang::RecordDecl *record = type->getAsRecordDecl();
  // (By the struct: an owner and a plain pointer to one are of the same type.)
  if (record == nullptr ||
      !seen.emplace(type.getCanonicalType().getTypePtr(), changes).second)
    return true;
  record = record->getDefinition();
  if (record == nullptr ||
      ast.getSourceManager().isInSystemHeader(record->getLocation()))
    return record != nullptr;
  // (A cast may take the `const` away: that counts as a change too.)
  types.insert((changes ? "" : "const ") + recordKey(*record, ast));
  return llvm::all_of(record->fields(), [&](const clang::FieldDecl *field) {
    // (Bytes and numbers are changed through a pointer that was read from the
    // member, and so is what a `void *` leads to, which no type follows.)
    const clang::QualType held = ast.getBaseElementType(field->getType());
    const bool numbers = pointsToNumbers(held, ast);
    const bool unknown = numbers && (held->isVoidPointerType() ||
                                     held->getPointeeType()->isPointerType());
    if (numbers && (changes || unknown || !saysOwner(held, ast)))
      types.insert(numbersKey(*field, ast));
    return unknown || readable(held, changes, seen, types);
  });
}

std::set<std::string> ThreadKinds::readIn(clang::QualType type, bool changes) {
  std::set<std::pair<const clang::Type *, bool>> seen;
  std::set<std::string> types;
  readable(type, changes, seen, types);
  return types;
}

bool ThreadKinds::readable(clang::QualType type, bool note) {
  if (ast.getLangOpts().CPlusPlus || type->getAsRecordDecl() == nullptr)
    return false;
  if (const clang::RecordDecl *named = hidden(type)) {
    if (note)
      read.try_emplace("hidden const " + named->getName().str(), givenAt);
    return true;
  }
  std::set<std::pair<const clang::Type *, bool>> seen;
  std::set<std::string> types;
  if (!readable(type, /*changes=*/false, seen, types))
    return false;
  if (note)
    for (const std::string &each : types)
      read.try_emplace(each, givenAt);
  return true;
}

bool ThreadKinds::synchronized(const clang::FieldDecl &field, unsigned depth) {
  const clang::QualType type = field.getType();
  return (type.isConstQualified() && frozen(type, depth + 1)) || handle(type) ||
         shareable(type, depth + 1);
}

bool ThreadKinds::shareable(clang::QualType type, unsigned depth) {
  while (const clang::ArrayType *array = ast.getAsArrayType(type))
    type = array->getElementType();
  // (Amendment 26: a flag that a signal handler sets.)
  if (volatileFlag(type))
    return true;
  if (const auto *atomic = type->getAs<clang::AtomicType>()) {
    const clang::QualType value = atomic->getValueType();
    return !value->isPointerType() || value->isFunctionPointerType() ||
           shareable(value->getPointeeType(), depth + 1) ||
           (value->getPointeeType().isConstQualified() &&
            frozen(value->getPointeeType(), depth + 1));
  }
  if (const auto kind = libraryType(type, ast))
    return *kind != "thread";
  if (type->isFunctionType())
    return true;
  if (const clang::RecordDecl *named = hidden(type))
    return assumed.contains(named);
  const clang::RecordDecl *record = definitionOf(type);
  if (record == nullptr || depth > 8 || record->field_empty())
    return false;
  if (lockOf(*record) != nullptr || isLoose(*record))
    return true;
  return !record->isUnion() &&
         llvm::all_of(record->fields(), [&](const clang::FieldDecl *field) {
           return synchronized(*field, depth);
         });
}

bool ThreadKinds::locked(const clang::FieldDecl &field) {
  const clang::RecordDecl *record = field.getParent();
  const clang::FieldDecl *lock =
      record->isUnion() ? nullptr : lockOf(*record->getDefinition());
  return (lock != nullptr || isLoose(*record->getDefinition())) &&
         lock != &field && !synchronized(field, 0);
}

bool ThreadKinds::mayKeep(clang::QualType type, clang::QualType kept) const {
  llvm::SmallPtrSet<const clang::RecordDecl *, 16> seen;
  llvm::SmallVector<clang::QualType, 16> left = {type};
  while (!left.empty()) {
    clang::QualType each = left.pop_back_val();
    while (const clang::ArrayType *array = ast.getAsArrayType(each))
      each = array->getElementType();
    if (each->isPointerType()) {
      const clang::QualType pointee = each->getPointeeType();
      if ((pointee.isConstQualified() || !kept.isConstQualified()) &&
          (pointee->isVoidType() ||
           clang::ASTContext::hasSameUnqualifiedType(pointee, kept)))
        return true;
      left.push_back(pointee);
      continue;
    }
    const clang::RecordDecl *record = definitionOf(each);
    if (record == nullptr || !seen.insert(record).second ||
        ast.getSourceManager().isInSystemHeader(record->getLocation()))
      continue;
    for (const clang::FieldDecl *field : record->fields())
      left.push_back(field->getType());
  }
  return false;
}

void ThreadKinds::owns(
    clang::QualType type,
    llvm::SmallPtrSetImpl<const clang::Type *> &types) const {
  while (const clang::ArrayType *array = ast.getAsArrayType(type))
    type = array->getElementType();
  if (type->isPointerType()) {
    if (saysOwner(type, ast))
      owns(type->getPointeeType(), types);
    return;
  }
  if (!types.insert(type.getCanonicalType().getTypePtr()).second)
    return;
  if (const clang::RecordDecl *record = definitionOf(type))
    for (const clang::FieldDecl *field : record->fields())
      // (`int count;` says nothing of what an `int *` beside it points to.)
      if (!field->getType()->isScalarType() ||
          field->getType()->isPointerType())
        owns(field->getType(), types);
}

std::optional<ThreadKinds::Stays> ThreadKinds::stays(clang::QualType type) {
  return stays(type, Types());
}

std::optional<ThreadKinds::Stays> ThreadKinds::stays(clang::QualType type,
                                                     Types types) {
  owns(type, types);
  llvm::SmallPtrSet<const clang::RecordDecl *, 16> seen;
  return stays(type, types, seen);
}

std::vector<ThreadKinds::Stays> ThreadKinds::staying(clang::QualType type) {
  std::vector<Stays> all;
  const clang::RecordDecl *record = definitionOf(type);
  Types types;
  owns(type, types);
  if (record == nullptr ||
      ast.getSourceManager().isInSystemHeader(record->getLocation())) {
    if (const std::optional<Stays> found = stays(type, types))
      all.push_back(*found);
    return all;
  }
  for (const clang::FieldDecl *field : record->fields())
    if (std::optional<Stays> found = stays(field->getType(), types)) {
      if (found->field == nullptr)
        found->field = field;
      all.push_back(*found);
    }
  return all;
}

std::optional<ThreadKinds::Stays>
ThreadKinds::stays(clang::QualType type,
                   const llvm::SmallPtrSetImpl<const clang::Type *> &own,
                   llvm::SmallPtrSetImpl<const clang::RecordDecl *> &seen) {
  while (const clang::ArrayType *array = ast.getAsArrayType(type))
    type = array->getElementType();
  if (type->isFunctionPointerType() || libraryType(type, ast))
    return std::nullopt;
  if (type->isPointerType()) {
    const clang::QualType pointee = type->getPointeeType();
    if (saysOwner(type, ast))
      return stays(pointee, own, seen);
    // (`struct job *WEAVEC_OWNED *tail`, the place of the last one.)
    const clang::QualType object =
        pointee->isPointerType() && saysOwner(pointee, ast)
            ? pointee->getPointeeType()
            : pointee;
    if (own.contains(
            object.getCanonicalType().getUnqualifiedType().getTypePtr()) ||
        shareable(pointee) ||
        (pointee.isConstQualified() && (frozen(pointee) || readable(pointee))))
      return std::nullopt;
    return Stays{.field = nullptr, .type = type};
  }
  const clang::RecordDecl *record = definitionOf(type);
  if (record == nullptr || !seen.insert(record).second ||
      ast.getSourceManager().isInSystemHeader(record->getLocation()))
    return std::nullopt;
  for (const clang::FieldDecl *field : record->fields())
    if (std::optional<Stays> found = stays(field->getType(), own, seen)) {
      if (found->field == nullptr)
        found->field = field;
      return found;
    }
  return std::nullopt;
}

llvm::SmallVector<const clang::FieldDecl *, 2>
readWith(const clang::FieldDecl &field, const clang::ASTContext &ast) {
  llvm::SmallVector<const clang::FieldDecl *, 2> found;
  if (const auto tagged = taggedUnion(field); tagged && tagged->problem.empty())
    found.push_back(tagged->tag);
  if (!field.getType()->isPointerType())
    return found;
  for (const TypeAnnotation &annotation : annotationsOf(field.getType(), ast)) {
    if (annotation.name != CountedByAnnotation &&
        annotation.name != CountedByOrNullAnnotation &&
        annotation.name != SizedByAnnotation &&
        annotation.name != SizedByOrNullAnnotation &&
        annotation.name != EndedByAnnotation)
      continue;
    // (`rows * columns`)
    llvm::StringRef left = annotation.argument;
    while (!left.empty()) {
      const llvm::StringRef word = left.take_while(
          [](char each) { return llvm::isAlnum(each) || each == '_'; });
      for (const clang::FieldDecl *each : field.getParent()->fields())
        if (!word.empty() && each != &field && each->getName() == word)
          found.push_back(each);
      left = left.drop_front(std::max<std::size_t>(word.size(), 1));
    }
  }
  return found;
}

//===----------------------------------------------------------------------===//
// Calls that the ownership rules read too
//===----------------------------------------------------------------------===//

const clang::FunctionDecl *functionNamed(const clang::Expr *argument) {
  argument = argument->IgnoreParenCasts();
  if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(argument);
      address != nullptr && address->getOpcode() == clang::UO_AddrOf)
    argument = address->getSubExpr()->IgnoreParenCasts();
  const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(argument);
  return reference == nullptr
             ? nullptr
             : llvm::dyn_cast<clang::FunctionDecl>(reference->getDecl());
}

const clang::ParmVarDecl *startedWith(const clang::CallExpr &call) {
  const core::LibraryMatch row = rowOf(call);
  if (row.entry == nullptr || !row.entry->spawn ||
      row.entry->spawn->function >= call.getNumArgs())
    return nullptr;
  const clang::FunctionDecl *runs =
      functionNamed(call.getArg(row.entry->spawn->function));
  return runs == nullptr || runs->getNumParams() != 1 ? nullptr
                                                      : runs->getParamDecl(0);
}

bool givesThread(const clang::CallExpr &call, unsigned index) {
  const core::LibraryMatch row = rowOf(call);
  if (row.entry == nullptr || !row.entry->spawn ||
      row.entry->spawn->argument != index)
    return false;
  const clang::ParmVarDecl *parameter = startedWith(call);
  return parameter != nullptr &&
         saysOwner(parameter->getType(), parameter->getASTContext());
}

clang::QualType startedType(clang::ASTContext &ast) {
  static constexpr llvm::StringLiteral Condition = "return == 0";
  const clang::QualType pointer = ast.VoidPtrTy;
  const clang::QualType text = ast.getStringLiteralArrayType(
      ast.CharTy, static_cast<unsigned>(Condition.size()));
  clang::Expr *argument = clang::StringLiteral::Create(
      ast, Condition, clang::StringLiteralKind::Ordinary, /*Pascal=*/false,
      text, clang::SourceLocation());
  const auto *owned = clang::AnnotateTypeAttr::CreateImplicit(
      ast, OwnedAnnotation, &argument, 1);
  return ast.getAttributedType(owned, pointer, pointer);
}

const clang::MemberExpr *lockGivenBack(const clang::CallExpr &call) {
  const core::LibraryMatch row = rowOf(call);
  if (row.entry == nullptr || !row.entry->thread ||
      (row.entry->thread->does != Does::Unlocks &&
       row.entry->thread->does != Does::Waits) ||
      row.entry->thread->argument >= call.getNumArgs())
    return nullptr;
  const auto *address = llvm::dyn_cast<clang::UnaryOperator>(
      call.getArg(row.entry->thread->argument)->IgnoreParenCasts());
  return address == nullptr || address->getOpcode() != clang::UO_AddrOf
             ? nullptr
             : llvm::dyn_cast<clang::MemberExpr>(
                   address->getSubExpr()->IgnoreParenCasts());
}

static Hold holdNamed(std::string text, const clang::VarDecl *file) {
  Hold hold;
  hold.text = std::move(text);
  hold.file = file;
  return hold;
}

namespace {

//===----------------------------------------------------------------------===//
// Places
//===----------------------------------------------------------------------===//

/// An object, by how the source names it: a key that is equal for two names
/// of one object as long as nothing the name mentions changes.
struct Name {
  std::string key;
  const clang::VarDecl *root = nullptr;
  llvm::SmallSetVector<const clang::ValueDecl *, 4> mentions;
  /// The object is `root` itself, or in what `root`, a pointer, points to
  /// or owns.
  bool owned = true;
  /// It is reached through what the pointer `root` points to.
  bool behind = false;
  /// Asked for by the caller: any element will do, whose index is not named.
  bool anyElement = false;
};

/// The object that `field` of `object` is in.
struct Member {
  const clang::MemberExpr *expr = nullptr;
  const clang::FieldDecl *field = nullptr;
  Name object;
};

/// What a pointer local leads into.
struct Behind {
  std::string key;
  /// It came from an owner: ownership's rules follow it (RFC 0043).
  bool owner = false;
  /// Where the lock was given back.
  const clang::CallExpr *ended = nullptr;
  bool operator==(const Behind &) const = default;
};

/// A pointer that the function puts somewhere (§5): the memory at `to`, as the
/// place `from` leads to it. Both are keys without the elements' indexes, for
/// the whole of the function.
struct Link {
  const clang::VarDecl *holder = nullptr;
  std::string from;
  const clang::VarDecl *root = nullptr;
  /// Empty: it is not known what that is.
  std::string to;
  /// The member of `holder` that has the pointer; null: `holder` is it.
  const clang::FieldDecl *member = nullptr;
  /// The memory can be changed through it.
  bool writes = false;
  /// It owns the block.
  bool owner = false;
  /// A lock guards the place that the pointer was read from.
  bool guarded = false;
  /// A pointer to `const` before it says that it is only read.
  bool deep = false;
};

/// What the function does with memory where it names something that leads
/// there.
enum class Touch : std::uint8_t {
  No,
  Reads,
  Changes,
  /// A call is given a struct with a pointer to it.
  Passed,
};

/// Which element of an array a thread was lent, by a loop's counter.
enum class Slot : std::uint8_t { Whole, Current, Earlier };

struct Lend {
  const clang::VarDecl *object = nullptr;
  /// The function keeps off it; else it is safe to share.
  bool alone = false;
  /// Not the object but what a member of the lent struct leads to, by its key;
  /// `object` is where that begins.
  std::string key;
  /// Only read by the thread, through that member.
  bool read = false;
  /// What the member says of its bound holds for the thread too: the program
  /// compares it with what others have.
  bool bounded = false;
  /// The struct owns the block.
  bool owner = false;
  /// It is a struct that the file only names.
  const clang::RecordDecl *hidden = nullptr;
  /// The lent struct.
  const clang::VarDecl *holder = nullptr;
  /// The pointers that lead elsewhere since.
  DeclSet<const clang::VarDecl *> elsewhere;
  /// Only read by the thread, which is given it.
  bool lookedAt = false;
  const clang::CallExpr *by = nullptr;
  std::string handle;
  const clang::VarDecl *counter = nullptr;
  Slot slot = Slot::Whole;
  std::optional<std::int64_t> index;
  /// The element's thread, with the same index, was joined.
  const clang::VarDecl *joined = nullptr;
  /// The object is one element of an array, whose index `counter` is.
  bool element = false;
  /// The handle and the object have the same index.
  bool paired = false;
  /// An earlier turn of a loop started one too.
  bool again = false;
  /// The object is the function's alone again when the thread was joined.
  bool returns = false;
  bool operator==(const Lend &) const = default;
};

/// Amendment 28: an object whose address a call kept, in the block that it
/// returned or in an object that it was given: others have it as long as they
/// have that one.
struct Loan {
  const clang::CallExpr *by = nullptr;
  /// It is the function's alone again after that.
  bool returns = false;
  /// Threads may read it meanwhile.
  bool reads = false;
  /// Until the holder, which threads have, is the function's alone again.
  bool shared = false;
  bool operator==(const Loan &) const = default;
};

/// By the object and the holder.
using Loans =
    DeclMap<std::pair<const clang::VarDecl *, const clang::VarDecl *>, Loan>;

struct State {
  std::map<std::string, Hold> held;
  Loans loans;
  /// The objects that no other thread has, by the variable that is one or
  /// points to one.
  DeclSet<const clang::VarDecl *> alone;
  /// Those that only its own threads have too (§6): theirs alone once they
  /// were joined.
  DeclSet<const clang::VarDecl *> own;
  /// The call that started the only thread of one of `own`; null: there may be
  /// more.
  DeclMap<const clang::VarDecl *, const clang::CallExpr *> shared;
  /// Objects of the function whose address is only in other locals of it
  /// (`works[i].map = &map;`): they are shared while one of those is lent.
  DeclMap<const clang::VarDecl *, DeclSet<const clang::VarDecl *>> heldBy;
  DeclMap<const clang::VarDecl *, Behind> behind;
  std::vector<Lend> lends;
  /// The last value that each local pointer was given.
  DeclMap<const clang::VarDecl *, const clang::Expr *> pointers;
  /// The variables that hold the result of a call that takes a lock or starts
  /// a thread, or whether it is zero (`zero`; amendment 33).
  struct Result {
    const clang::CallExpr *call = nullptr;
    bool zero = false;
    bool operator==(const Result &) const = default;
  };
  DeclMap<const clang::VarDecl *, Result> results;
  /// The threads that the function started and has not joined, by their
  /// handles; `again`: the call started one before.
  struct Running {
    const clang::CallExpr *by = nullptr;
    bool again = false;
    bool operator==(const Running &) const = default;
  };
  std::map<std::string, Running> running;
  /// The flags that `pthread_once` was called with.
  DeclSet<const clang::VarDecl *> after;
  /// The blocks of the thread that point into what the lock `key` guards, by
  /// `value`: they must go there too before it is given back (amendment 19).
  struct Within {
    std::string key;
    const clang::Expr *value = nullptr;
    bool operator==(const Within &) const = default;
  };
  DeclMap<const clang::VarDecl *, Within> within;
  bool operator==(const State &) const = default;
};

class Threads {
public:
  Threads(clang::ASTContext &ast, const clang::FunctionDecl &function,
          ThreadKinds &kinds, const RuleReport *report, ThreadFacts &facts,
          FixPlanner *fixes, SafeUnit *unit)
      : ast(ast), function(function), kinds(kinds), report(report),
        facts(facts), fixes(fixes), unit(unit) {}

  void run();

private:
  clang::ASTContext &ast;
  const clang::FunctionDecl &function;
  ThreadKinds &kinds;
  const RuleReport *report;
  ThreadFacts &facts;
  FixPlanner *fixes;
  SafeUnit *unit;
  /// The locks that are held at each way out found so far.
  std::optional<std::map<std::string, Hold>> exits;
  /// The function is `main`, or is called by it alone while no thread runs.
  bool mine = false;
  std::unique_ptr<clang::ParentMap> parents;
  std::unique_ptr<clang::CFG> cfg;
  bool emit = false;
  std::set<std::pair<unsigned, std::string>> reported;
  /// The handles that each loop joins.
  llvm::DenseMap<const clang::Stmt *, std::set<std::string>> joinedBy;
  std::optional<std::vector<Link>> links;
  std::optional<Replacements> replacing;
  /// `struct task *task = &tasks[i];`, where neither `task` nor what it is made
  /// from changes as long as there is a `task`.
  struct Element {
    const clang::Expr *array = nullptr;
    const clang::Expr *index = nullptr;
  };
  llvm::DenseMap<const clang::VarDecl *, Element> elements;
  /// Where their declarations name the arrays: no use of one.
  llvm::SmallPtrSet<const clang::Expr *, 4> elementArrays;
  void findElements(const clang::Stmt &body);
  [[nodiscard]] const Element *itemOf(const clang::Expr *pointer) const {
    const auto found = elements.find(variableOf(pointer));
    return found == elements.end() ? nullptr : &found->second;
  }
  /// The block that each local is declared in.
  llvm::DenseMap<const clang::VarDecl *, const clang::Stmt *> blockOf;

  void error(clang::SourceLocation at, llvm::StringRef rule,
             const std::string &message, clang::SourceLocation noteAt,
             const std::string &note, std::optional<Want> want = {}) {
    if (!emit || report == nullptr ||
        !reported.emplace(at.getRawEncoding(), rule.str()).second)
      return;
    if (want && fixes != nullptr)
      fixes->want(at, std::move(*want));
    (*report)(at, rule, message, noteAt, note);
  }

  //===--------------------------------------------------------------------===//
  // Names of objects
  //===--------------------------------------------------------------------===//

  static const clang::Expr *strip(const clang::Expr *e) {
    return e->IgnoreParenCasts();
  }

  static const clang::VarDecl *variableOf(const clang::Expr *e) {
    const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(strip(e));
    return reference == nullptr
               ? nullptr
               : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
  }

  [[nodiscard]] std::optional<std::int64_t>
  constant(const clang::Expr *e) const {
    clang::Expr::EvalResult result;
    if (e->isValueDependent() || !e->EvaluateAsInt(result, ast))
      return std::nullopt;
    return result.Val.getInt().tryExtValue();
  }

  /// The text of an index, as a key.
  [[nodiscard]] bool index(const clang::Expr *e, Name &name) const {
    if (name.anyElement)
      return true;
    if (const auto value = constant(e)) {
      name.key += "[" + std::to_string(*value) + "]";
      return true;
    }
    std::string text;
    if (!indexText(strip(e), text, name))
      return false;
    name.key += "[" + text + "]";
    return true;
  }
  [[nodiscard]] bool indexText(const clang::Expr *e, std::string &text,
                               Name &name) const {
    e = strip(e);
    if (const auto value = constant(e)) {
      text += std::to_string(*value);
      return true;
    }
    if (const clang::VarDecl *variable = variableOf(e)) {
      name.mentions.insert(variable);
      text += keyOf(variable);
      return true;
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e);
        binary != nullptr && !binary->isAssignmentOp() &&
        binary->getOpcode() != clang::BO_Comma) {
      text += '(';
      if (!indexText(binary->getLHS(), text, name))
        return false;
      text += binary->getOpcodeStr().str();
      if (!indexText(binary->getRHS(), text, name))
        return false;
      text += ')';
      return true;
    }
    if (llvm::isa<clang::MemberExpr>(e)) {
      Name inner;
      if (!place(e, inner))
        return false;
      name.mentions.insert(inner.mentions.begin(), inner.mentions.end());
      text += inner.key;
      return true;
    }
    return false;
  }

  static std::string keyOf(const clang::ValueDecl *declaration) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    return "#" + llvm::utohexstr(reinterpret_cast<std::uintptr_t>(
                     declaration->getCanonicalDecl()));
  }

  /// The object that the lvalue `e` designates.
  [[nodiscard]] bool place(const clang::Expr *e, Name &name) const {
    e = e->IgnoreParens();
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
      const auto *variable =
          llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
      if (variable == nullptr)
        return false;
      name.root = variable;
      name.mentions.insert(variable);
      name.key = keyOf(variable);
      return true;
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
      if (!objectOf(*member, name))
        return false;
      name.key += "." + keyOf(member->getMemberDecl());
      name.mentions.insert(member->getMemberDecl());
      return true;
    }
    if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
      return pointee(element->getBase(), name) &&
             (constant(element->getIdx()) == 0 ||
              index(element->getIdx(), name));
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
        unary != nullptr && unary->getOpcode() == clang::UO_Deref)
      return pointee(unary->getSubExpr(), name);
    return false;
  }

  [[nodiscard]] bool objectOf(const clang::MemberExpr &member,
                              Name &name) const {
    return member.isArrow() ? pointee(member.getBase(), name)
                            : place(member.getBase(), name);
  }

  /// The object that the pointer `e` points to.
  [[nodiscard]] bool pointee(const clang::Expr *e, Name &name) const {
    e = strip(e);
    if (const Element *element = itemOf(e))
      return pointee(element->array, name) &&
             (constant(element->index) == 0 || index(element->index, name));
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
        unary != nullptr && unary->getOpcode() == clang::UO_AddrOf)
      return place(unary->getSubExpr(), name);
    if (const auto *sum = llvm::dyn_cast<clang::BinaryOperator>(e);
        sum != nullptr && sum->isAdditiveOp() &&
        sum->getLHS()->getType()->isPointerType())
      return pointee(sum->getLHS(), name) && index(sum->getRHS(), name);
    if (!e->isLValue() || !place(e, name))
      return false;
    if (e->getType()->isArrayType())
      return true;
    // (A pointer: what it points to is another object.)
    name.key += '*';
    if (name.behind || name.root == nullptr ||
        !llvm::isa<clang::DeclRefExpr>(e))
      name.owned &= saysOwner(e->getType(), ast);
    name.behind = true;
    return true;
  }

  [[nodiscard]] std::optional<Name> pointeeName(const clang::Expr *pointer,
                                                bool anyElement = false) const {
    Name name;
    name.anyElement = anyElement;
    if (!pointee(pointer, name))
      return std::nullopt;
    return name;
  }

  /// The object is one that no other thread has.
  [[nodiscard]] static bool isAlone(const State &state, const Name &name) {
    return name.root != nullptr && name.owned &&
           state.alone.contains(name.root);
  }

  /// `object` is what the pointer `variable` points to, or a part of it.
  static bool partOf(const Name &object, const clang::VarDecl *variable) {
    llvm::StringRef rest = object.key;
    return variable != nullptr && object.root == variable &&
           rest.consume_front(keyOf(variable) + "*") && !rest.contains('*');
  }

  /// The parameter that `object` is a part of what it points to; also by way
  /// of a local that was made from it (`struct stripe *s = &m->stripes[i];`).
  [[nodiscard]] const clang::ParmVarDecl *
  parameterOf(const Name &object) const {
    const auto *root = object.root;
    Name name = object;
    for (unsigned step = 0; root != nullptr && partOf(name, root) && step < 4;
         ++step) {
      if (const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(root))
        return parameter;
      const clang::Expr *from = root->getInit();
      if (from == nullptr || !root->getType()->isPointerType())
        return nullptr;
      const std::optional<Name> next = pointeeName(from);
      if (!next)
        return nullptr;
      name = *next;
      root = name.root;
    }
    return nullptr;
  }

  static bool isLocal(const clang::VarDecl *variable) {
    return variable != nullptr && variable->hasLocalStorage();
  }

  /// The hold that guards the object that `member` is a locked member of, or
  /// is somewhere inside or behind.
  struct Guarded {
    /// Of the hold.
    std::string key;
    Name object;
  };

  /// The locked member that `e`, a place or a pointer, leads through first
  /// from its end.
  [[nodiscard]] std::optional<Guarded> guarded(const clang::Expr *e) const {
    for (unsigned step = 0; e != nullptr && step < 64; ++step) {
      e = strip(e);
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
        if (const auto *field =
                llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
            field != nullptr && kinds.locked(*field) &&
            kinds.lockOf(*field->getParent()) != nullptr) {
          Guarded found;
          if (!objectOf(*member, found.object))
            return std::nullopt;
          found.key = holdKey(found.object, *kinds.lockOf(*field->getParent()));
          return found;
        }
        e = member->getBase();
      } else if (const auto *element =
                     llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
        e = element->getBase();
      } else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
                 unary != nullptr && (unary->getOpcode() == clang::UO_Deref ||
                                      unary->getOpcode() == clang::UO_AddrOf)) {
        e = unary->getSubExpr();
      } else if (const auto *sum = llvm::dyn_cast<clang::BinaryOperator>(e);
                 sum != nullptr && sum->isAdditiveOp()) {
        e = sum->getLHS()->getType()->isPointerType() ? sum->getLHS()
                                                      : sum->getRHS();
      } else {
        // (A global that a lock of the file guards.)
        const clang::VarDecl *variable = variableOf(e);
        const GlobalFacts *global = globalOf(variable);
        if (global == nullptr || global->how != GlobalFacts::How::Locked)
          return std::nullopt;
        Guarded found;
        found.key = keyOf(global->lock);
        found.object.root = variable;
        found.object.key = keyOf(variable);
        return found;
      }
    }
    return std::nullopt;
  }

  /// The name of the global that `e` is a part of.
  static const clang::DeclRefExpr *rootOf(const clang::Expr *e) {
    for (unsigned step = 0; e != nullptr && step < 64; ++step) {
      e = strip(e);
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
        e = member->getBase();
      else if (const auto *element =
                   llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
        e = element->getBase();
      else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e))
        e = unary->getSubExpr();
      else if (const auto *sum = llvm::dyn_cast<clang::BinaryOperator>(e))
        e = sum->getLHS();
      else
        return llvm::dyn_cast<clang::DeclRefExpr>(e);
    }
    return nullptr;
  }

  /// §7: nothing but this function's thread runs, as far as the file shows:
  /// `main` before it starts one and after it joined them, a function that only
  /// it calls then, or one that makes the lock of `guard` (or `guard`, a lock).
  [[nodiscard]] bool aloneFor(const State &state,
                              const clang::VarDecl *guard) const {
    return state.running.empty() &&
           (mine || (guard != nullptr &&
                     !facts.run.contains(function.getCanonicalDecl()) &&
                     facts.fileMakes.contains({function.getCanonicalDecl(),
                                               guard->getCanonicalDecl()})));
  }
  /// The same for an object, a global with a lock or in one.
  [[nodiscard]] bool aloneWith(const State &state, const Name &object) const {
    return object.root != nullptr && object.owned &&
           object.root->hasGlobalStorage() && aloneFor(state, object.root);
  }
  /// The program asks whether that is so, where `e` names the global.
  void ask(const clang::Expr *e, const std::string &what) {
    if (!emit || report == nullptr || unit == nullptr)
      return;
    // (Once, though several paths come here.)
    if (const clang::DeclRefExpr *root = rootOf(e);
        root != nullptr && llvm::none_of(unit->alone, [&](const auto &each) {
          return each.first == root;
        }))
      unit->alone.emplace_back(root, what);
  }

  /// The function is `static` and only called, so that a lock which it takes or
  /// gives back is its callers' matter: `key` names it for them.
  [[nodiscard]] bool leavesToCaller(const std::string &key,
                                    const clang::VarDecl *file) const {
    return isOnlyCalled(function, facts) &&
           (file != nullptr ||
            llvm::any_of(function.parameters(),
                         [&](const clang::ParmVarDecl *parameter) {
                           return llvm::StringRef(key).starts_with(
                               keyOf(parameter) + "*");
                         }));
  }
  void called(State &state, const clang::CallExpr &call,
              const clang::FunctionDecl &callee);
  /// The threads whose handles are `handle`, or in it, were joined.
  static void over(State &state, llvm::StringRef handle) {
    for (auto it = state.running.begin(); it != state.running.end();) {
      llvm::StringRef rest = it->first;
      const bool within = rest.consume_front(handle) &&
                          (rest.empty() || rest.front() == '[' ||
                           rest.front() == '.' || rest.front() == '*');
      it = within ? state.running.erase(it) : std::next(it);
    }
  }
  static std::string elementOf(const std::string &handle,
                               std::optional<std::int64_t> index) {
    return index ? handle + "[" + std::to_string(*index) + "]" : handle;
  }
  [[nodiscard]] bool onlyLocks(const clang::FunctionDecl *callee,
                               unsigned index, unsigned depth) const;
  void lockAddress(const clang::UnaryOperator &address);
  [[nodiscard]] bool isElsewhere(const Lend &lend,
                                 const clang::Expr &whole) const;
  [[nodiscard]] bool isLookedAt(const clang::Expr &place) const;
  void useGlobal(State &state, const clang::DeclRefExpr &reference,
                 const clang::VarDecl &variable);

  [[nodiscard]] const GlobalFacts *
  globalOf(const clang::VarDecl *variable) const {
    if (variable == nullptr || variable->hasLocalStorage())
      return nullptr;
    const auto found = facts.globals.find(variable->getCanonicalDecl());
    return found == facts.globals.end() ? nullptr : &found->second;
  }

  static std::string holdKey(const Name &object, const clang::FieldDecl &lock) {
    return object.key + "." + keyOf(&lock);
  }

  /// How the source writes `e`.
  [[nodiscard]] std::string text(const clang::Expr *e) const {
    const clang::CharSourceRange range = clang::Lexer::makeFileCharRange(
        clang::CharSourceRange::getTokenRange(e->getSourceRange()),
        ast.getSourceManager(), ast.getLangOpts());
    std::string spelled =
        sourceText(range, ast.getSourceManager(), ast.getLangOpts()).str();
    // (Made by a macro.)
    if (spelled.empty())
      spelled = spelledOut(e);
    return spelled.empty() ? "the value" : spelled;
  }

  /// `q->lock`, for a use of `q->head`: another member of its object.
  [[nodiscard]] std::string lockText(const clang::MemberExpr &member,
                                     const clang::FieldDecl &lock) const {
    return text(member.getBase()) + (member.isArrow() ? "->" : ".") +
           lock.getName().str();
  }

  //===--------------------------------------------------------------------===//
  // The transfer
  //===--------------------------------------------------------------------===//

  void transfer(State &state, const clang::Stmt *statement);
  void step(State &state, const clang::Stmt *statement);
  [[nodiscard]] const clang::VarDecl *
  takerOf(const clang::CallExpr &call) const;
  void lendTo(State &state, const clang::CallExpr &call,
              const clang::Expr *given, clang::QualType type,
              const Loans *before);
  static void giveBackLoans(State &state, const clang::VarDecl *holder);
  void gone(State &state, const clang::Expr *pointer) const;
  void use(State &state, const clang::MemberExpr &member);
  [[nodiscard]] std::optional<unsigned>
  tableOf(llvm::ArrayRef<clang::QualType> types, unsigned index) const;
  [[nodiscard]] std::optional<Want>
  keptWant(const clang::VarDecl *variable) const;
  void oneOf(const State &state, const clang::CallExpr &call, unsigned index,
             unsigned table, const clang::ParmVarDecl *parameter);
  /// `e` of `e`, `e->next`.
  [[nodiscard]] static const clang::VarDecl *
  rootVariable(const clang::Expr *e) {
    const clang::DeclRefExpr *root = rootOf(e);
    return root == nullptr ? nullptr
                           : llvm::dyn_cast<clang::VarDecl>(root->getDecl());
  }
  /// `read` is `member`, or what the program reads with it.
  /// Whether it may be used here.
  bool use(State &state, const clang::MemberExpr &member,
           const clang::FieldDecl &read);
  void useWhole(State &state, const clang::Expr *place,
                clang::SourceLocation at, bool changes);
  void behindShared(const State &state, const clang::Expr *place);
  /// The object is not lent, but shared: a struct whose members are atomic, or
  /// are not changed while threads have it (`struct ticker`).
  bool loosened(const clang::VarDecl &object) {
    clang::QualType type = object.getType();
    if (type->isPointerType())
      type = type->getPointeeType();
    if (!kinds.loosen(type))
      return false;
    facts.loosened.try_emplace(definitionOf(type), object.getLocation());
    return true;
  }
  /// The same of a struct that the file only names, where threads share it at
  /// `at`.
  bool assumes(clang::QualType type, clang::SourceLocation at) {
    if (!kinds.assume(type))
      return false;
    facts.assumed.try_emplace(kinds.hidden(type), at);
    return true;
  }
  /// Other files name the members of `record` too: what they do with one
  /// decides whether it changes, which the link compares (amendment 23).
  [[nodiscard]] bool inHeader(const clang::RecordDecl &record) const {
    const clang::SourceManager &sources = ast.getSourceManager();
    return !inSourceFile(sources, record.getDefinition()->getLocation());
  }
  /// The files that share the objects of such a struct, with no lock, may be
  /// others than this one.
  [[nodiscard]] bool sharedElsewhere(const clang::FieldDecl &field) const {
    return !kinds.locked(field) && inHeader(*field.getParent()) &&
           kinds.mayLoosen(ast.getCanonicalTagType(field.getParent())) &&
           !kinds.isLoose(*field.getParent()->getDefinition()) &&
           !kinds.unchanging(field);
  }
  static void forgo(State &state, const clang::VarDecl &variable);
  [[nodiscard]] const clang::VarDecl *holderOf(const clang::Expr *value) const;
  [[nodiscard]] bool isJoined(const clang::DeclRefExpr &reference,
                              const Lend &lend) const;
  void named(State &state, const clang::DeclRefExpr &reference);
  void call(State &state, const clang::CallExpr &call);
  void lockCall(State &state, const clang::CallExpr &call,
                const core::LibThread &thread);
  void start(State &state, const clang::CallExpr &call,
             const core::LibSpawn &spawn);
  void assigned(State &state, const clang::VarDecl &variable,
                const clang::Expr *value);
  void stored(State &state, const clang::BinaryOperator &assign);
  static void changed(State &state, const clang::ValueDecl &declaration,
                      bool stepped);
  void keep(State &state, const clang::Expr *pointer);
  void released(State &state, const clang::Expr *pointer,
                const clang::CallExpr &call);
  static void joined(State &state, llvm::StringRef handle);
  void ended(State &state, const clang::VarDecl &variable,
             const clang::Stmt *scope);
  static void unlend(State &state,
                     llvm::function_ref<bool(const Lend &)> which);
  const std::vector<Link> &linksOf();
  [[nodiscard]] bool readsGuarded(const clang::Expr *value) const;
  void addLinks(std::vector<Link> &into, const clang::VarDecl &holder,
                const std::string &from, clang::QualType type,
                const clang::FieldDecl *member, const clang::Expr *value) const;
  bool readsBeyond(const Link &link);
  [[nodiscard]] std::vector<Link> leadsTo(const std::string &from);
  /// A name in the function that leads to some memory; `reads`: by way of a
  /// pointer to `const`.
  struct Alias {
    const clang::VarDecl *root = nullptr;
    std::string path;
    bool reads = false;
  };
  [[nodiscard]] std::vector<Alias> aliasesOf(const std::string &key);
  [[nodiscard]] bool onlyBorrows(clang::QualType holder,
                                 unsigned depth = 0) const;
  [[nodiscard]] std::optional<SafeUnit::LentPart>
  partIn(const clang::FieldDecl &field) const;
  [[nodiscard]] bool isLentToo(const clang::VarDecl &lent,
                               const clang::FieldDecl &field);
  void lendParts(State &state, const Lend &whole, const clang::Expr *argument,
                 unsigned index);
  void compareParts(const clang::CallExpr &call, unsigned index,
                    const clang::RecordDecl &record, bool starts);
  [[nodiscard]] Touch touch(const clang::DeclRefExpr &reference,
                            const std::string &path) const;
  void touched(const State &state, const clang::DeclRefExpr &reference,
               const clang::VarDecl &variable);
  [[nodiscard]] bool passesPart(const clang::DeclRefExpr &reference,
                                const Lend &lend);
  [[nodiscard]] bool leadsThere(const Lend &lend,
                                const clang::VarDecl &variable,
                                const clang::Expr *value);
  void leadsElsewhere(State &state, const clang::VarDecl &variable,
                      const clang::Expr *value);
  void lentUse(const State &state, const clang::DeclRefExpr &reference,
               const clang::VarDecl &variable);
  void checkStruct(const clang::FieldDecl &lock, clang::SourceLocation at);
  void leave(State &state, clang::SourceLocation at);
  void refine(State &state, const clang::Stmt *condition, bool holds) const;
  void giveBack(State &state, const std::string &key,
                const clang::CallExpr &by);
  /// Amendment 19: each block of the thread that still points into what the
  /// lock `key` guards; empty: any lock.
  void keepsWithin(State &state, const std::string &key);
  /// Whether `argument` points into what the lock `key` guards, or to the
  /// object that the lock is in.
  [[nodiscard]] bool isWithin(const State &state, const clang::Expr *argument,
                              const std::string &key) const {
    if (const auto behind = leads(state, argument))
      return behind->key == key;
    const std::optional<Name> whole = pointeeName(argument);
    const clang::FieldDecl *of =
        !argument->getType()->isPointerType()
            ? nullptr
            : kinds.lockOf(argument->getType()->getPointeeType());
    return whole && of != nullptr && holdKey(*whole, *of) == key;
  }
  /// Amendment 19: `p->head = n->next;`, or as `unlinkedBy` says: `n` is out of
  /// what the lock guards, and ownership's rules follow it.
  void takesOut(State &state, const clang::BinaryOperator &assign);

  [[nodiscard]] const clang::VarDecl *
  searchedUnder(const clang::CallExpr &call) const;
  [[nodiscard]] std::optional<Behind> leads(const State &state,
                                            const clang::Expr *value) const;
  [[nodiscard]] bool writes(const clang::Expr *place,
                            bool behind = false) const;
  [[nodiscard]] bool onlyTested(const clang::Expr *load) const;
  [[nodiscard]] State entry() const;
  [[nodiscard]] bool concerned() const;
  /// The calls that start and join the threads of one handle, or of an array
  /// of them, each with its index if that is a constant.
  struct Results {
    struct Each {
      const clang::CallExpr *call;
      std::optional<std::int64_t> index;
      bool gives = false;

      [[nodiscard]] bool meets(const Each &other) const {
        return !index || !other.index || *index == *other.index;
      }
    };
    std::vector<Each> starts;
    std::vector<Each> joins;
  };
  std::map<std::string, Results> results;
  void findResults(const clang::Stmt &statement);
  void findJoins(const clang::Stmt *statement,
                 llvm::SmallVectorImpl<const clang::Stmt *> &loops);
  [[nodiscard]] std::string handleOf(const clang::Expr *handle,
                                     const clang::Expr **index = nullptr) const;
  [[nodiscard]] static bool meet(State &into, const State &from, bool first);

  /// `expr` without the parentheses and conversions around it.
  [[nodiscard]] const clang::Expr *around(const clang::Expr *expr) const {
    const auto *parent =
        llvm::dyn_cast_or_null<clang::Expr>(parents->getParent(expr));
    while (parent != nullptr &&
           llvm::isa<clang::ParenExpr, clang::CastExpr>(parent)) {
      expr = parent;
      parent = llvm::dyn_cast_or_null<clang::Expr>(parents->getParent(expr));
    }
    return expr;
  }

  [[nodiscard]] static bool isNull(const clang::Expr *e,
                                   clang::ASTContext &ast) {
    return e->isNullPointerConstant(ast,
                                    clang::Expr::NPC_ValueDependentIsNotNull) !=
           clang::Expr::NPCK_NotNull;
  }
};

} // namespace

//===----------------------------------------------------------------------===//
// Where the flow starts and how it joins
//===----------------------------------------------------------------------===//

/// The first state of a parameter's object.
/// Amendment 25: `static void unlink(struct table *WEAVEC_LOCKED t, struct
/// entry *WEAVEC_ESCAPES e)`: a pointer that the function keeps, to something
/// that the table owns, is to one of that table's. Which of `types`, the
/// parameters', the table is, where `index` may be such a pointer.
std::optional<unsigned> Threads::tableOf(llvm::ArrayRef<clang::QualType> types,
                                         unsigned index) const {
  const clang::QualType type = types[index];
  if (!type->isPointerType() || saysOwner(type, ast) ||
      !type->getPointeeType()->isRecordType() ||
      type->getPointeeType().isConstQualified())
    return std::nullopt;
  std::optional<unsigned> found;
  for (unsigned i = 0; i < types.size(); ++i) {
    if (i == index || !types[i]->isPointerType() ||
        !hasAnnotation(annotationsOf(types[i], ast), LockedAnnotation) ||
        kinds.lockOf(types[i]->getPointeeType()) == nullptr)
      continue;
    if (found)
      return std::nullopt;
    found = i;
  }
  if (!found)
    return std::nullopt;
  ThreadKinds::Types owned;
  kinds.owns(types[*found]->getPointeeType(), owned);
  return owned.contains(type->getPointeeType()
                            .getCanonicalType()
                            .getUnqualifiedType()
                            .getTypePtr())
             ? found
             : std::nullopt;
}

/// The types of the parameters of `callee`.
static std::vector<clang::QualType>
parameterTypes(const clang::FunctionDecl &callee) {
  std::vector<clang::QualType> types;
  for (const clang::ParmVarDecl *each : callee.parameters())
    types.push_back(each->getType());
  return types;
}

/// The fix where `variable` should say that it is one of a table's.
std::optional<Want> Threads::keptWant(const clang::VarDecl *variable) const {
  const auto *parameter = llvm::dyn_cast_or_null<clang::ParmVarDecl>(variable);
  if (parameter == nullptr ||
      hasAnnotation(annotationsOf(parameter->getType(), ast),
                    EscapesAnnotation) ||
      !tableOf(parameterTypes(function), parameter->getFunctionScopeIndex()))
    return std::nullopt;
  Want fix;
  fix.kind = Want::Kind::Escapes;
  fix.declaration = parameter;
  return fix;
}

State Threads::entry() const {
  State state;
  const std::vector<clang::QualType> types = parameterTypes(function);
  for (const clang::ParmVarDecl *parameter : function.parameters()) {
    const clang::QualType type = parameter->getType();
    if (!type->isPointerType())
      continue;
    const std::vector<TypeAnnotation> says = annotationsOf(type, ast);
    const clang::QualType pointee = type->getPointeeType();
    // (A thread of its own may still run: `pool_free`.)
    const bool owned = hasAnnotation(says, OwnedAnnotation) ||
                       hasAnnotation(says, DropsAnnotation);
    const bool unshared = hasAnnotation(says, UnsharedAnnotation);
    // (`pool_stop`: it joins them.)
    if ((unshared && !facts.joins.contains(parameter)) ||
        (owned && !kinds.hasThreads(pointee)))
      state.alone.insert(parameter);
    else if (owned || unshared)
      state.own.insert(parameter);
    if (hasAnnotation(says, EscapesAnnotation))
      if (const std::optional<unsigned> at =
              tableOf(types, parameter->getFunctionScopeIndex())) {
        const clang::ParmVarDecl *table = function.getParamDecl(*at);
        const clang::FieldDecl *lock =
            kinds.lockOf(table->getType()->getPointeeType());
        state.behind[parameter] =
            Behind{.key = keyOf(table) + "*." + keyOf(lock)};
      }
    if (!hasAnnotation(says, LockedAnnotation))
      continue;
    if (const clang::FieldDecl *lock = kinds.lockOf(pointee)) {
      Hold hold;
      hold.text = parameter->getName().str() + "->" + lock->getName().str();
      hold.at = parameter->getLocation();
      hold.given = true;
      hold.shared = pointee.isConstQualified();
      hold.mentions.insert(parameter);
      state.held[keyOf(parameter) + "*." + keyOf(lock)] = std::move(hold);
    }
  }
  if (const auto known = facts.entries.find(function.getCanonicalDecl());
      known != facts.entries.end())
    for (const clang::VarDecl *lock : known->second.held) {
      Hold hold;
      hold.text = lock->getName().str();
      hold.at = function.getLocation();
      hold.file = lock;
      hold.inferred = true;
      state.held[keyOf(lock)] = std::move(hold);
    }
  return state;
}

bool Threads::meet(State &into, const State &from, bool first) {
  if (first) {
    into = from;
    return true;
  }
  const State before = into;
  for (auto it = into.held.begin(); it != into.held.end();) {
    const auto other = from.held.find(it->first);
    if (other == from.held.end()) {
      it = into.held.erase(it);
      continue;
    }
    if (!(other->second == it->second)) {
      it->second.shared |= other->second.shared;
      it->second.asked |= other->second.asked;
      it->second.by = nullptr;
    }
    ++it;
  }
  for (auto it = into.alone.begin(); it != into.alone.end();)
    it = from.alone.contains(*it) ? std::next(it) : into.alone.erase(it);
  // (Alone on the other way is more than that.)
  DeclSet<const clang::VarDecl *> own;
  for (const clang::VarDecl *each : before.own)
    if (from.own.contains(each) || from.alone.contains(each))
      own.insert(each);
  for (const clang::VarDecl *each : from.own)
    if (before.alone.contains(each))
      own.insert(each);
  into.own = std::move(own);
  // (Not one that is in more than locals on the other way.)
  std::erase_if(into.heldBy, [&](const auto &each) {
    return !from.heldBy.contains(each.first) &&
           !from.alone.contains(each.first);
  });
  for (const auto &[variable, holders] : from.heldBy)
    if (before.heldBy.contains(variable) || before.alone.contains(variable))
      into.heldBy[variable].insert(holders.begin(), holders.end());
  for (const auto &[variable, by] : from.shared) {
    const auto [at, added] = into.shared.try_emplace(variable, by);
    if (!added && at->second != by)
      at->second = nullptr;
  }
  for (const auto &[variable, behind] : from.behind) {
    const auto [at, added] = into.behind.try_emplace(variable, behind);
    if (!added && at->second.ended == nullptr && behind.ended != nullptr)
      at->second = behind;
  }
  into.within.insert(from.within.begin(), from.within.end());
  // (On the other way it is not lent, and must be the function's alone.)
  const auto returns = [](const State &state, const clang::VarDecl *object) {
    return state.alone.contains(object) ||
           llvm::any_of(state.loans, [&](const auto &each) {
             return each.first.first == object && each.second.returns;
           });
  };
  for (auto &[names, loan] : into.loans)
    loan.returns = loan.returns && returns(from, names.first);
  for (const auto &[names, loan] : from.loans) {
    const auto [at, added] = into.loans.try_emplace(names, loan);
    at->second.returns =
        at->second.returns && loan.returns && returns(before, names.first);
    at->second.reads |= loan.reads;
    at->second.shared &= loan.shared;
  }
  for (const Lend &lend : from.lends) {
    if (llvm::is_contained(into.lends, lend))
      continue;
    // (The loan of one call: the state that says less.)
    const auto same = llvm::find_if(into.lends, [&](const Lend &each) {
      return each.by == lend.by && each.object == lend.object &&
             each.key == lend.key && each.slot == lend.slot;
    });
    if (same == into.lends.end()) {
      into.lends.push_back(lend);
      continue;
    }
    if (same->joined != lend.joined)
      same->joined = nullptr;
    std::erase_if(same->elsewhere, [&](const clang::VarDecl *each) {
      return !lend.elsewhere.contains(each);
    });
    same->again |= lend.again;
  }
  for (auto it = into.results.begin(); it != into.results.end();) {
    const auto other = from.results.find(it->first);
    it = other != from.results.end() && other->second == it->second
             ? std::next(it)
             : into.results.erase(it);
  }
  std::erase_if(into.pointers, [&](const auto &each) {
    const auto other = from.pointers.find(each.first);
    return other == from.pointers.end() || other->second != each.second;
  });
  for (const auto &[handle, thread] : from.running) {
    const auto [at, added] = into.running.try_emplace(handle, thread);
    if (!added)
      at->second.again |= thread.again;
  }
  std::erase_if(into.after, [&](const clang::VarDecl *flag) {
    return !from.after.contains(flag);
  });
  return !(before == into);
}

/// Whether anything in the function has to do with a lock or a thread.
bool Threads::concerned() const {
  if (facts.wanted.contains(function.getCanonicalDecl()))
    return true;
  const auto concerns = [&](clang::QualType type) {
    const std::vector<TypeAnnotation> says = annotationsOf(type, ast);
    const clang::QualType pointee =
        type->isPointerType() ? type->getPointeeType() : type;
    return hasAnnotation(says, LockedAnnotation) ||
           hasAnnotation(says, UnsharedAnnotation) ||
           kinds.lockOf(pointee) != nullptr || kinds.hasThreads(pointee) ||
           // (Amendment 28: shared, with a lock in none of its own members.)
           (definitionOf(pointee) != nullptr &&
            kinds.isLoose(*definitionOf(pointee)));
  };
  if (llvm::any_of(function.parameters(), [&](const clang::ParmVarDecl *each) {
        return concerns(each->getType());
      }))
    return true;
  // The declarations that were asked about.
  llvm::SmallPtrSet<const clang::Decl *, 32> seen;
  const auto walk = [&](const clang::Stmt *statement,
                        const auto &self) -> bool {
    if (statement == nullptr)
      return false;
    if (const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(statement);
        name != nullptr && seen.insert(name->getDecl()).second &&
        concerns(name->getType()))
      return true;
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(statement);
        member != nullptr)
      if (const auto *field =
              llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
          field != nullptr && !field->getParent()->isUnion() &&
          seen.insert(field).second &&
          (kinds.lockOf(*field->getParent()->getDefinition()) != nullptr ||
           kinds.isLoose(*field->getParent()->getDefinition()) ||
           sharedElsewhere(*field)))
        return true;
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(statement)) {
      const core::LibraryMatch row = rowOf(*call);
      if (row.entry != nullptr && (row.entry->spawn || row.entry->thread))
        return true;
      if (const clang::FunctionDecl *callee = call->getDirectCallee();
          callee != nullptr &&
          llvm::any_of(
              callee->parameters(), [&](const clang::ParmVarDecl *each) {
                return seen.insert(each).second && concerns(each->getType());
              }))
        return true;
    }
    return llvm::any_of(statement->children(), [&](const clang::Stmt *child) {
      return self(child, self);
    });
  };
  return walk(function.getBody(), walk);
}

/// The place of a thread's handle, without the element it is in an array:
/// `threads` of `threads[i]`.
std::string Threads::handleOf(const clang::Expr *handle,
                              const clang::Expr **index) const {
  handle = strip(handle);
  if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(handle);
      address != nullptr && address->getOpcode() == clang::UO_AddrOf)
    handle = strip(address->getSubExpr());
  Name name;
  // (`workers[i].thread`; `worker->thread`, where that is `&workers[i]`.)
  std::string members;
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(handle);
      member != nullptr && member->isArrow())
    if (const Element *element = itemOf(member->getBase())) {
      if (index != nullptr)
        *index = element->index;
      return pointee(element->array, name)
                 ? name.key + "." + keyOf(member->getMemberDecl())
                 : std::string();
    }
  for (const auto *member = llvm::dyn_cast<clang::MemberExpr>(handle);
       member != nullptr && !member->isArrow();
       member = llvm::dyn_cast<clang::MemberExpr>(strip(member->getBase()))) {
    members.insert(0, "." + keyOf(member->getMemberDecl()));
    if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(
            strip(member->getBase()))) {
      if (index != nullptr)
        *index = element->getIdx();
      return place(strip(element->getBase()), name) ? name.key + members
                                                    : std::string();
    }
  }
  if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(handle)) {
    if (index != nullptr)
      *index = element->getIdx();
    handle = strip(element->getBase());
  } else if (const auto *sum = llvm::dyn_cast<clang::BinaryOperator>(handle);
             sum != nullptr && sum->isAdditiveOp()) {
    if (index != nullptr)
      *index = sum->getRHS();
    handle = strip(sum->getLHS());
  }
  return place(handle, name) ? name.key : std::string();
}

/// The variables that `statement` gives another value, or whose address it
/// takes.
static void findChanged(const clang::Stmt *statement,
                        llvm::SmallPtrSetImpl<const clang::VarDecl *> &found) {
  if (statement == nullptr)
    return;
  const clang::Expr *place = nullptr;
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(statement);
      binary != nullptr && binary->isAssignmentOp())
    place = binary->getLHS();
  else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(statement);
           unary != nullptr && (unary->isIncrementDecrementOp() ||
                                unary->getOpcode() == clang::UO_AddrOf))
    place = unary->getSubExpr();
  if (place != nullptr)
    if (const auto *reference =
            llvm::dyn_cast<clang::DeclRefExpr>(place->IgnoreParens()))
      if (const auto *variable =
              llvm::dyn_cast<clang::VarDecl>(reference->getDecl()))
        found.insert(variable);
  for (const clang::Stmt *child : statement->children())
    findChanged(child, found);
}

void Threads::findElements(const clang::Stmt &body) {
  if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(&body);
      declared != nullptr && declared->isSingleDecl()) {
    const auto *variable =
        llvm::dyn_cast<clang::VarDecl>(declared->getSingleDecl());
    const clang::Expr *value =
        variable == nullptr ? nullptr : variable->getInit();
    if (value == nullptr || !isLocal(variable) ||
        !variable->getType()->isPointerType())
      return;
    value = strip(value);
    Element element;
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(value);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf) {
      if (const auto *item = llvm::dyn_cast<clang::ArraySubscriptExpr>(
              strip(address->getSubExpr())))
        element = {.array = item->getBase(), .index = item->getIdx()};
    } else if (const auto *sum = llvm::dyn_cast<clang::BinaryOperator>(value);
               sum != nullptr && sum->getOpcode() == clang::BO_Add &&
               sum->getLHS()->getType()->isPointerType()) {
      element = {.array = sum->getLHS(), .index = sum->getRHS()};
    }
    if (element.array == nullptr)
      return;
    const clang::VarDecl *array = variableOf(element.array);
    const clang::VarDecl *index = variableOf(element.index);
    const clang::Stmt *scope = parents->getParent(declared);
    if (!isLocal(array) || !llvm::isa_and_nonnull<clang::CompoundStmt>(scope) ||
        (!isLocal(index) && !constant(element.index)))
      return;
    llvm::SmallPtrSet<const clang::VarDecl *, 16> changed;
    findChanged(scope, changed);
    if (!changed.contains(variable) && !changed.contains(array) &&
        !changed.contains(index)) {
      elements[variable] = element;
      elementArrays.insert(strip(element.array));
    }
    return;
  }
  for (const clang::Stmt *child : body.children())
    if (child != nullptr)
      findElements(*child);
}

/// The handles that each loop of the function joins in its body.
void Threads::findJoins(const clang::Stmt *statement,
                        llvm::SmallVectorImpl<const clang::Stmt *> &loops) {
  if (statement == nullptr)
    return;
  const bool loop =
      llvm::isa<clang::ForStmt, clang::WhileStmt, clang::DoStmt>(statement);
  if (loop)
    loops.push_back(statement);
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(statement)) {
    const core::LibraryMatch row = rowOf(*call);
    if (row.entry != nullptr && row.entry->thread &&
        row.entry->thread->does == Does::Joins)
      if (const std::string handle =
              handleOf(call->getArg(row.entry->thread->argument));
          !handle.empty())
        for (const clang::Stmt *each : loops)
          joinedBy[each].insert(handle);
  }
  for (const clang::Stmt *child : statement->children())
    findJoins(child, loops);
  if (loop)
    loops.pop_back();
}

/// The threads that the function starts, by their handles, whose functions
/// return a block (which none of them, or each, does), and the calls that join
/// them.
void Threads::findResults(const clang::Stmt &statement) {
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(&statement)) {
    const core::LibraryMatch row = rowOf(*call);
    const auto add = [&](const clang::Expr *handle, bool starts, bool gives) {
      const clang::Expr *index = nullptr;
      const std::string key = handleOf(handle, &index);
      Results &found = results[key];
      (starts ? found.starts : found.joins)
          .push_back(
              {.call = call,
               .index = index == nullptr ? std::nullopt : constant(index),
               .gives = gives});
    };
    if (row.entry != nullptr && row.entry->spawn) {
      const clang::FunctionDecl *runs =
          functionNamed(call->getArg(row.entry->spawn->function));
      add(call->getArg(row.entry->spawn->handle), /*starts=*/true,
          runs != nullptr && saysOwner(runs->getReturnType(), ast));
    } else if (row.entry != nullptr && row.entry->thread &&
               row.entry->thread->result) {
      add(call->getArg(row.entry->thread->argument), /*starts=*/false,
          /*gives=*/false);
    }
  }
  for (const clang::Stmt *child : statement.children())
    if (child != nullptr)
      findResults(*child);
}

/// The locals of `body` whose address is taken.
static llvm::SmallPtrSet<const clang::VarDecl *, 8>
addressedLocals(const clang::Stmt &body) {
  llvm::SmallPtrSet<const clang::VarDecl *, 8> found;
  llvm::SmallVector<const clang::Stmt *, 32> left = {&body};
  while (!left.empty()) {
    const clang::Stmt *at = left.pop_back_val();
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(at);
        unary != nullptr && unary->getOpcode() == clang::UO_AddrOf)
      if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(
              unary->getSubExpr()->IgnoreParens()))
        if (const auto *local =
                llvm::dyn_cast<clang::VarDecl>(reference->getDecl()))
          found.insert(local);
    for (const clang::Stmt *child : at->children())
      if (child != nullptr)
        left.push_back(child);
  }
  return found;
}

void Threads::run() {
  if (!function.hasBody() || !concerned())
    return;
  const clang::Stmt *body = function.getBody();
  clang::CFG::BuildOptions options;
  options.setAllAlwaysAdd();
  options.AddLifetime = true;
  cfg = clang::CFG::buildCFG(
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
      &function, const_cast<clang::Stmt *>(body), &ast, options);
  if (!cfg)
    return;
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
  parents = std::make_unique<clang::ParentMap>(const_cast<clang::Stmt *>(body));
  for (const auto &[single, written] : cfg->synthetic_stmts())
    parents->setParent(single, written);
  endAtJumps(*cfg, *body, *parents);
  for (const clang::ParmVarDecl *each : function.parameters())
    if (const auto says = annotationsOf(each->getType(), ast);
        hasAnnotation(says, EscapesAnnotation) &&
        !hasAnnotation(says, OwnedAnnotation))
      facts.keeps.try_emplace(each, false);
  findElements(*body);
  llvm::SmallVector<const clang::Stmt *, 4> loops;
  findJoins(body, loops);
  findResults(*body);
  for (const auto &[handle, each] : results)
    for (const Results::Each &join : each.joins)
      if (!handle.empty() &&
          llvm::any_of(each.starts, [&](const Results::Each &start) {
            return start.gives && start.meets(join);
          }))
        facts.giving.insert(join.call);

  const auto known = facts.entries.find(function.getCanonicalDecl());
  mine = function.isMain() ||
         (known != facts.entries.end() && known->second.alone);
  // Amendment 33: the paths that the function's flags and repeated tests tell
  // apart, each with its state.
  PathTests tests(
      ast,
      [addressed = addressedLocals(*body)](const clang::VarDecl *variable) {
        return addressed.contains(variable);
      },
      [](const clang::Expr &e) {
        const auto *call = llvm::dyn_cast<clang::CallExpr>(&e);
        return call != nullptr && rowOf(*call).entry != nullptr &&
               llvm::all_of(call->arguments(), [](const clang::Expr *each) {
                 const clang::QualType type =
                     each->IgnoreParenCasts()->getType();
                 return type->isArithmeticType() ||
                        (type->isPointerType() &&
                         type->getPointeeType().isConstQualified());
               });
      });
  using Way = std::pair<PathFacts, State>;
  std::map<const clang::CFGBlock *, std::vector<Way>> states;
  const PathTests *paths = nullptr;
  const auto through = [&](const clang::CFGBlock *block, const Way &way) {
    Way after = way;
    for (const clang::CFGElement &element : *block) {
      if (const auto statement = element.getAs<clang::CFGStmt>()) {
        transfer(after.second, statement->getStmt());
        if (paths != nullptr)
          paths->change(after.first, *statement->getStmt());
      } else if (const auto ends = element.getAs<clang::CFGLifetimeEnds>()) {
        ended(after.second, *ends->getVarDecl(), ends->getTriggerStmt());
        if (paths != nullptr)
          paths->forget(after.first, ends->getVarDecl());
      }
    }
    return after;
  };
  const auto onward = [&](const clang::CFGBlock *block, State state,
                          unsigned edge) {
    const clang::Stmt *condition =
        block->succ_size() == 2 ? lastCondition(*block) : nullptr;
    if (condition != nullptr)
      refine(state, condition, edge == 0);
    // (After a loop that joins each thread, all of them were.)
    if (const clang::Stmt *loop = block->getTerminatorStmt();
        loop != nullptr && edge == 1)
      if (const auto joins = joinedBy.find(loop); joins != joinedBy.end())
        for (const std::string &handle : joins->second) {
          unlend(state,
                 [&](const Lend &lend) { return lend.handle == handle; });
          joined(state, handle);
          over(state, handle);
        }
    return state;
  };
  // Whether the states of all paths were found, with no more of them in a block
  // than can be looked at one by one.
  const auto solve = [&] {
    constexpr std::size_t Most = 24;
    states.clear();
    states[&cfg->getEntry()] = {{PathFacts(), entry()}};
    std::deque<std::pair<const clang::CFGBlock *, std::size_t>> left = {
        {&cfg->getEntry(), 0}};
    for (unsigned step = 0; !left.empty(); ++step) {
      if (step == 20000)
        return paths == nullptr;
      const auto [block, index] = left.front();
      left.pop_front();
      const Way after = through(block, states[block][index]);
      unsigned edge = 0;
      for (const clang::CFGBlock::AdjacentBlock &next : block->succs()) {
        const unsigned at = edge++;
        if (next.getReachableBlock() == nullptr)
          continue;
        PathFacts known = after.first;
        const clang::Expr *condition =
            block->succ_size() == 2 ? lastCondition(*block) : nullptr;
        if (paths != nullptr && condition != nullptr &&
            !paths->decide(known, *condition, at == 0))
          continue;
        if (paths != nullptr)
          paths->prune(known, *next);
        std::vector<Way> &ways = states[next];
        auto same = llvm::find_if(
            ways, [&](const Way &each) { return each.first == known; });
        const bool first = same == ways.end();
        if (first) {
          if (ways.size() == Most)
            return false;
          same = ways.insert(same, {known, State()});
        }
        const std::pair<const clang::CFGBlock *, std::size_t> to = {
            next.getReachableBlock(),
            static_cast<std::size_t>(same - ways.begin())};
        if (meet(same->second, onward(block, after.second, at), first) &&
            !llvm::is_contained(left, to))
          left.push_back(to);
      }
    }
    return true;
  };
  if (tests.find(*cfg))
    paths = &tests;
  if (!solve() && (!tests.onlyFlags() || !solve())) {
    paths = nullptr;
    solve();
  }
  emit = true;
  for (const clang::CFGBlock *block : llvm::reverse(*cfg)) {
    const auto found = states.find(block);
    if (found == states.end())
      continue;
    for (const Way &way : found->second) {
      State after = through(block, way).second;
      if (block->hasNoReturnElement() ||
          !llvm::is_contained(block->succs(), &cfg->getExit()))
        continue;
      if (llvm::none_of(*block, [](const clang::CFGElement &element) {
            const auto statement = element.getAs<clang::CFGStmt>();
            return statement &&
                   llvm::isa<clang::ReturnStmt>(statement->getStmt());
          }))
        leave(after, function.getBody()->getEndLoc());
    }
  }
  if (exits && report == nullptr)
    facts.leaves[function.getCanonicalDecl()].takes = std::move(*exits);
}

//===----------------------------------------------------------------------===//
// Uses
//===----------------------------------------------------------------------===//

/// Whether the place is changed there, or its address is given to something
/// that may change it.
bool Threads::writes(const clang::Expr *place, bool behind) const {
  for (unsigned step = 0; step < 64; ++step) {
    const clang::Expr *whole = place;
    const clang::Stmt *parent = parents->getParent(whole);
    while (parent != nullptr && llvm::isa<clang::ParenExpr>(parent)) {
      whole = llvm::cast<clang::Expr>(parent);
      parent = parents->getParent(whole);
    }
    if (parent == nullptr)
      return false;
    // (A pointer to `const` is stored or passed on.)
    if (whole->isPRValue() && whole->getType()->isPointerType() &&
        whole->getType()->getPointeeType().isConstQualified())
      return false;
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(parent)) {
      if (cast->getCastKind() == clang::CK_LValueToRValue &&
          (!behind || !cast->getType()->isPointerType() ||
           !saysOwner(whole->getType(), ast) ||
           kinds.shareable(cast->getType()->getPointeeType())))
        return false;
      // (An array, as a pointer to its first element; `(const T *)p`.)
      if (cast->getType()->isPointerType() &&
          cast->getType()->getPointeeType().isConstQualified())
        return false;
      place = cast;
      continue;
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(parent)) {
      if (member->isArrow() && !whole->getType()->isPointerType())
        return false;
      place = member;
      continue;
    }
    if (const auto *element =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(parent)) {
      if (element->getBase()->IgnoreParenCasts() != whole->IgnoreParenCasts())
        return false;
      place = element;
      continue;
    }
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(parent)) {
      if (unary->isIncrementDecrementOp())
        return true;
      if (unary->getOpcode() != clang::UO_AddrOf &&
          unary->getOpcode() != clang::UO_Deref)
        return false;
      place = unary;
      continue;
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(parent)) {
      if (binary->isAssignmentOp())
        return binary->getLHS()->IgnoreParens() == whole->IgnoreParens() ||
               whole->getType()->isPointerType();
      if (!binary->isAdditiveOp() || !binary->getType()->isPointerType())
        return false;
      place = binary;
      continue;
    }
    if (const auto *choice =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(parent)) {
      if (choice->getCond() == whole)
        return false;
      place = choice;
      continue;
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(parent)) {
      if (!whole->getType()->isPointerType())
        return false;
      const core::LibraryMatch row = rowOf(*call);
      for (unsigned i = 0; i < call->getNumArgs(); ++i)
        if (call->getArg(i)->IgnoreParens() == whole->IgnoreParens() &&
            row.entry != nullptr)
          if (const int at = row.rowArgument(i); at >= 0)
            if (const core::LibraryParam *param =
                    row.entry->param(static_cast<unsigned>(at)))
              return param->access != core::LibraryParam::Access::Read;
      return true;
    }
    return whole->getType()->isPointerType() &&
           llvm::isa<clang::DeclStmt, clang::InitListExpr, clang::ReturnStmt>(
               parent);
  }
  return true;
}

/// The value of `load`, a pointer, is only compared or tested.
bool Threads::onlyTested(const clang::Expr *load) const {
  const clang::Expr *whole = around(load);
  const clang::Stmt *parent = parents->getParent(whole);
  if (const auto *unary = llvm::dyn_cast_or_null<clang::UnaryOperator>(parent))
    return unary->getOpcode() == clang::UO_LNot;
  if (const auto *binary =
          llvm::dyn_cast_or_null<clang::BinaryOperator>(parent))
    return binary->isComparisonOp() || binary->isLogicalOp() ||
           (binary->isAssignmentOp() &&
            binary->getLHS()->IgnoreParens() == whole->IgnoreParens());
  return llvm::isa_and_nonnull<clang::IfStmt, clang::WhileStmt, clang::ForStmt,
                               clang::DoStmt>(parent);
}

void Threads::use(State &state, const clang::MemberExpr &member) {
  const auto *field = llvm::dyn_cast<clang::FieldDecl>(member.getMemberDecl());
  if (field == nullptr)
    return;
  if (use(state, member, *field) && !writes(&member) && !onlyTested(&member))
    for (const clang::FieldDecl *each : readWith(*field, ast))
      use(state, member, *each);
}

bool Threads::use(State &state, const clang::MemberExpr &member,
                  const clang::FieldDecl &read) {
  const clang::FieldDecl *field = &read;
  if (!kinds.locked(*field)) {
    // (`server->port = port;`, in a file that starts no thread.)
    Name whole;
    if (field == member.getMemberDecl() && sharedElsewhere(*field) &&
        (writes(&member) || writes(&member, /*behind=*/true)) &&
        !(objectOf(member, whole) &&
          (isAlone(state, whole) || aloneWith(state, whole))))
      facts.changed.try_emplace(field, member.getExprLoc());
    return true;
  }
  const bool itself = field == member.getMemberDecl();
  const clang::FieldDecl *lock = kinds.lockOf(*field->getParent());
  const std::string lockName =
      lock == nullptr ? std::string() : lockText(member, *lock);
  // (`p->n` in `p->busy[i]`.)
  const std::string subject = itself ? "'" + text(&member) + "'"
                                     : "'" + lockText(member, *field) +
                                           "', which '" + text(&member) +
                                           "' is read with,";
  Name object;
  if (!objectOf(member, object)) {
    if (lock == nullptr) // (It is some thread's own, or not changed.)
      return true;
    error(member.getExprLoc(), rule::LockHeld,
          subject + " is used and nothing says that '" + lockName + "' is held",
          {},
          "name the object in a local first, and take the lock of that: 'T *o "
          "= …; pthread_mutex_lock(&o->" +
              lock->getName().str() + ");'");
    return false;
  }
  if (lock != nullptr)
    checkStruct(*lock, member.getExprLoc());
  const clang::ParmVarDecl *parameter =
      object.behind ? llvm::dyn_cast_or_null<clang::ParmVarDecl>(object.root)
                    : nullptr;
  const bool changes = itself && writes(&member);
  if (parameter != nullptr && changes)
    facts.writes.insert(parameter);
  if (isAlone(state, object))
    return true;
  // (`main`, before it starts a thread and after it joined them.)
  const bool nobody = aloneWith(state, object);
  const bool header = inHeader(*field->getParent());
  // (Only its own threads have the object too, and nothing that a thread runs
  // uses the member: `pool->started`.)
  if (!header && object.behind && partOf(object, object.root) &&
      state.own.contains(object.root) &&
      !facts.threadParts.contains(field->getCanonicalDecl()) &&
      !facts.threadParts.contains(field->getParent()->getCanonicalDecl()))
    return true;
  if ((changes || (itself && writes(&member, /*behind=*/true))) && !nobody)
    facts.changed.try_emplace(field, member.getExprLoc());
  const auto held = lock == nullptr ? state.held.end()
                                    : state.held.find(holdKey(object, *lock));
  if (held != state.held.end() && !held->second.asked) {
    if (held->second.shared && changes)
      error(member.getExprLoc(), rule::LockHeld,
            subject + " is changed while '" + lockName + "' is held to read",
            held->second.at,
            "other threads read it at the same time; take the lock to write "
            "here");
    return true;
  }
  if (nobody) {
    ask(&member, subject + " is used without its lock");
    return true;
  }
  // (Each write of it that there is comes before other threads have the
  // object.)
  if (!changes && !facts.changed.contains(field) &&
      kinds.settles(field->getType())) {
    if (header && emit && report != nullptr && unit != nullptr &&
        lock != nullptr)
      facts.unlocked.try_emplace(field, member.getExprLoc());
    return true;
  }
  if (lock == nullptr) {
    error(member.getExprLoc(), rule::ThreadShare,
          subject + " may be used by two threads at once, and '" +
              shownType(ast.getCanonicalTagType(field->getParent()), ast) +
              "' has no lock",
          field->getLocation(),
          "make the member '_Atomic', or give the struct the lock that guards "
          "it; one that is not changed once other threads have the object "
          "needs none");
    return false;
  }
  std::optional<Want> want;
  std::string note =
      "take '" + lockName + "' before this and give it back after the last use";
  const auto other = llvm::find_if(state.held, [&](const auto &each) {
    return llvm::StringRef(each.first).ends_with("." + keyOf(lock));
  });
  if (held != state.held.end()) {
    note = "ask whether the call took the lock: 'if (trylock(…) == 0)'";
  } else if (parameter != nullptr && state.own.contains(parameter)) {
    note = "its threads may still run: join them before this, or " + note;
  } else if (parameterOf(object) != nullptr) {
    parameter = parameterOf(object);
    const auto given = facts.given.find(parameter);
    const bool known =
        given != facts.given.end() && given->second.neither == nullptr;
    const bool everyHeld = known && given->second.held != nullptr;
    const bool makes = facts.makes.contains(parameter);
    const bool ends = facts.joins.contains(parameter);
    if (!facts.releases.contains(parameter) &&
        (makes || everyHeld || (known && given->second.alone != nullptr))) {
      Want fix;
      fix.kind = Want::Kind::Says;
      fix.declaration = parameter;
      fix.annotation =
          everyHeld && !makes ? "WEAVEC_LOCKED" : "WEAVEC_UNSHARED";
      if (makes)
        fix.description = "it makes or destroys the lock";
      else if (everyHeld)
        fix.description = "every call here holds the lock";
      else if (ends)
        fix.description = "only threads of its own have it at every call here";
      else
        fix.description = "every call here has the object alone";
      want = std::move(fix);
    }
    note += "; or declare the parameter 'WEAVEC_LOCKED', if every caller holds "
            "it, or 'WEAVEC_UNSHARED', if no other thread has '" +
            parameter->getName().str() + "' yet";
  } else if (other != state.held.end()) {
    note = "'" + other->second.text +
           "' is held here: if it is the lock of the same object, name the "
           "object the same way in both";
  }
  error(member.getExprLoc(), rule::LockHeld,
        subject + " is used and '" + lockName + "' is not held here", {}, note,
        std::move(want));
  return false;
}

/// The whole of an object with a lock is read, or changed.
void Threads::useWhole(State &state, const clang::Expr *place,
                       clang::SourceLocation at, bool changes) {
  const clang::QualType type = place->getType();
  const clang::FieldDecl *lock = kinds.lockOf(type);
  const clang::RecordDecl *record = definitionOf(type);
  // (`*q = (struct queue){0};`: the literal is this function's.)
  if (record == nullptr ||
      llvm::isa<clang::CompoundLiteralExpr>(place->IgnoreParenCasts()))
    return;
  const bool loose = lock == nullptr && kinds.isLoose(*record);
  if (lock == nullptr && !loose &&
      !(changes && inHeader(*record) && kinds.mayLoosen(type)))
    return;
  Name object;
  const bool known = this->place(place->IgnoreParenCasts(), object);
  if (known && changes)
    if (const auto *parameter =
            llvm::dyn_cast_or_null<clang::ParmVarDecl>(object.root);
        parameter != nullptr && object.behind)
      facts.writes.insert(parameter);
  if (known && isAlone(state, object))
    return;
  if (known && aloneWith(state, object)) {
    ask(place, "'" + text(place) + "' is " + (changes ? "written" : "copied") +
                   " without its lock");
    return;
  }
  if (changes)
    for (const clang::FieldDecl *field : record->fields())
      if (!kinds.unchanging(*field))
        facts.changed.try_emplace(field, at);
  if (lock == nullptr) {
    // (Read: each member that nothing changes, and the atomic ones.)
    const auto guarded =
        llvm::find_if(record->fields(), [&](const clang::FieldDecl *field) {
          return kinds.guards(field->getType());
        });
    if (loose && changes)
      error(at, rule::ThreadShare,
            "'" + text(place) +
                "' is written as a whole, and another thread may have it",
            {},
            "do it before a thread is given the object, or after it is joined");
    else if (loose && guarded != record->field_end())
      error(at, rule::ThreadShare,
            "'" + text(place) + "' is copied as a whole, with what the lock " +
                "in '" + (*guarded)->getName().str() + "' guards",
            {}, "copy the members that are needed");
    return;
  }
  error(at, rule::LockHeld,
        "'" + text(place) + "' is " + (changes ? "written" : "copied") +
            " as a whole, with its lock, and another thread may have it",
        {},
        changes ? "do it before a thread is given the object, or assign its "
                  "members while '" +
                      lock->getName().str() + "' is held"
                : "copy the members that are needed, while '" +
                      lock->getName().str() + "' is held");
}

/// §2: what a lock guards goes from thread to thread: each member is safe to
/// send. Reported once, where the file first uses the struct.
void Threads::checkStruct(const clang::FieldDecl &lock,
                          clang::SourceLocation at) {
  const clang::RecordDecl *record = lock.getParent()->getDefinition();
  if (!emit || report == nullptr || !facts.checked.insert(record).second)
    return;
  kinds.givenAt = lock.getLocation();
  const std::optional<ThreadKinds::Stays> stays =
      kinds.stays(ast.getCanonicalTagType(record));
  if (!stays || stays->field == nullptr)
    return;
  if (assumes(stays->type->getPointeeType(), at)) {
    facts.checked.erase(record);
    return;
  }
  const bool erased = stays->type->getPointeeType()->isVoidType();
  error(at, rule::ThreadSend,
        "each thread that takes '" + lock.getName().str() + "' can reach '" +
            stays->field->getName().str() + "', a '" +
            shownType(stays->type, ast) +
            "' to something that is not safe to share",
        stays->field->getLocation(),
        erased ? "nothing says what it points to: give it a type with a lock, "
                 "or 'WEAVEC_OWNED'"
               : "own what it points to ('WEAVEC_OWNED'), copy what is "
                 "needed, or give its struct a lock");
}

/// `reference` is in the handle, `workers[i].thread`, that a call joins the
/// thread of `lend` by.
bool Threads::isJoined(const clang::DeclRefExpr &reference,
                       const Lend &lend) const {
  const clang::Stmt *each = &reference;
  while (llvm::isa_and_nonnull<clang::DeclRefExpr, clang::MemberExpr,
                               clang::ArraySubscriptExpr, clang::CastExpr,
                               clang::ParenExpr>(each))
    each = parents->getParent(each);
  const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(each);
  if (call == nullptr)
    return false;
  const core::LibraryMatch row = rowOf(*call);
  return row.entry != nullptr && row.entry->thread &&
         row.entry->thread->does == Does::Joins &&
         handleOf(call->getArg(row.entry->thread->argument)) == lend.handle;
}

/// `whole`, an array or a pointer, is used for another element than those that
/// were lent, or for one whose thread was joined.
bool Threads::isElsewhere(const Lend &lend, const clang::Expr &whole) const {
  const clang::Stmt *parent = parents->getParent(&whole);
  const clang::Expr *index = nullptr;
  if (const Element *known = itemOf(&whole))
    index = known->index;
  else if (const auto *element =
               llvm::dyn_cast_or_null<clang::ArraySubscriptExpr>(parent))
    index = element->getIdx();
  else if (const auto *sum =
               llvm::dyn_cast_or_null<clang::BinaryOperator>(parent);
           sum != nullptr && sum->isAdditiveOp())
    index = sum->getRHS();
  if (index == nullptr)
    return false;
  const clang::VarDecl *counter = variableOf(index);
  if (counter != nullptr && ((counter == lend.counter && lend.element &&
                              lend.slot == Slot::Earlier) ||
                             counter == lend.joined))
    return true;
  const auto at = constant(index);
  return at && lend.index && *at != *lend.index;
}

void Threads::lentUse(const State &state, const clang::DeclRefExpr &reference,
                      const clang::VarDecl &variable) {
  if (elementArrays.contains(&reference))
    return;
  // (`task->out`, which is `tasks[i].out`.)
  const Element *element = itemOf(&reference);
  const clang::VarDecl *array =
      element == nullptr ? nullptr : variableOf(element->array);
  for (const Lend &lend : state.lends) {
    if ((lend.object != &variable && lend.object != array) ||
        !lend.key.empty() || !lend.alone)
      continue;
    if (isJoined(reference, lend))
      continue;
    const clang::Expr *whole = around(&reference);
    const bool reads = lend.lookedAt;
    if (variable.getType()->isPointerType() && onlyTested(&reference))
      continue;
    if (isElsewhere(lend, *whole))
      continue;
    // (`pthread_create(&other, NULL, worker, &options)`)
    if (lend.lookedAt && isLookedAt(*whole))
      continue;
    // (Read by both: only a change is one.)
    if (reads) {
      // (`free(names.text);` changes what it owns.)
      bool changes = writes(&reference, /*behind=*/true);
      if (variable.getType()->isPointerType()) {
        const auto *parent =
            llvm::dyn_cast_or_null<clang::Expr>(parents->getParent(whole));
        changes = parent != nullptr && !onlyTested(&reference) &&
                  !variable.getType()->getPointeeType().isConstQualified() &&
                  writes(whole, /*behind=*/true);
      }
      if (!changes)
        continue;
    }
    const std::string name = variable.getName().str();
    if (loosened(variable))
      return;
    error(reference.getExprLoc(), rule::ThreadLent,
          reads ? "'" + name + "' is changed while a thread may still read it"
                : "'" + name + "' is used while a thread still has it",
          lend.by->getExprLoc(),
          reads ? "the thread that was started here is given a pointer to it: "
                  "join the thread before this, or give it a copy"
                : "it was lent to the thread that was started here: join the "
                  "thread before this");
    return;
  }
  for (const auto &[names, loan] : state.loans) {
    if (names.first != &variable || !loan.reads)
      continue;
    const clang::Expr *whole = around(&reference);
    if (variable.getType()->isPointerType()
            ? onlyTested(&reference) || !writes(whole, /*behind=*/true)
            : !writes(&reference, /*behind=*/true))
      continue;
    const std::string name = variable.getName().str();
    const std::string holder = names.second->getName().str();
    std::string note = "'" + holder;
    note += "', which threads share, was given a pointer to it here: change it "
            "before this, or after '";
    note += holder + "' is released, or give it a copy";
    error(reference.getExprLoc(), rule::ThreadLent,
          "'" + name + "' is changed while a thread may still read it",
          loan.by->getExprLoc(), note);
    return;
  }
  touched(state, reference, variable);
}

/// `place`, or its address, is given to a thread that only reads it.
bool Threads::isLookedAt(const clang::Expr &place) const {
  const clang::Stmt *each = &place;
  const clang::Stmt *parent = parents->getParent(each);
  while (llvm::isa_and_nonnull<clang::CastExpr, clang::ParenExpr,
                               clang::UnaryOperator, clang::MemberExpr,
                               clang::ArraySubscriptExpr>(parent)) {
    each = parent;
    parent = parents->getParent(each);
  }
  const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(parent);
  if (call == nullptr)
    return false;
  const core::LibraryMatch row = rowOf(*call);
  if (row.entry == nullptr || !row.entry->spawn ||
      call->getArg(row.entry->spawn->argument) != each)
    return false;
  const clang::FunctionDecl *runs =
      functionNamed(call->getArg(row.entry->spawn->function));
  return runs != nullptr && onlyReads(*runs, ast);
}

/// §7: a global that is not safe to share.
void Threads::useGlobal(State &state, const clang::DeclRefExpr &reference,
                        const clang::VarDecl &variable) {
  using Global = GlobalFacts::How;
  if (!emit || !variable.hasGlobalStorage())
    return;
  if (report == nullptr) {
    if (sharedByAll(variable, kinds, ast))
      return;
    GlobalFacts::Use use;
    use.at = &reference;
    use.in = function.getCanonicalDecl();
    use.how = placeUse(reference, *parents, ast);
    for (const auto &[key, hold] : state.held)
      if (hold.file != nullptr && !hold.asked)
        (hold.shared ? use.reading : use.held).insert(hold.file);
    use.after = state.after;
    use.alone = aloneFor(state, nullptr);
    facts.globals[variable.getCanonicalDecl()].uses.push_back(std::move(use));
    return;
  }
  const GlobalFacts *global = globalOf(&variable);
  if (global == nullptr || global->how == Global::Own ||
      global->how == Global::Open)
    return;
  const PlaceUse how = placeUse(reference, *parents, ast);
  const std::string name = variable.getName().str();
  if (global->how == Global::Locked) {
    const std::string lock = global->lock->getName().str();
    const auto held = state.held.find(keyOf(global->lock));
    if (held != state.held.end() && !held->second.asked) {
      if (held->second.shared && how != PlaceUse::Reads)
        error(reference.getExprLoc(), rule::LockHeld,
              "'" + name + "' is changed while '" + lock + "' is held to read",
              held->second.at,
              "other threads read it at the same time; take the lock to write "
              "here");
      return;
    }
    if (aloneFor(state, global->lock)) {
      ask(&reference, "'" + name + "' is used without '" + lock + "'");
      return;
    }
    std::string note = "it is held where '" + name + "' is used here: ";
    note += held != state.held.end()
                ? "ask whether the call took the lock: 'if (trylock(…) == 0)'"
                : "take it before this and give it back after the last use";
    error(reference.getExprLoc(), rule::LockHeld,
          "'" + name + "' is used and '" + lock + "' is not held here",
          global->obstacle.at, note);
    return;
  }
  if (global->how == Global::Once && how == PlaceUse::Reads &&
      !state.after.contains(global->lock) &&
      !facts.setsOnce.contains(function.getCanonicalDecl())) {
    if (aloneFor(state, nullptr))
      ask(&reference, "'" + name + "' is used");
    else
      error(reference.getExprLoc(), rule::ThreadShare,
            "'" + name + "' may not be set yet, or by another thread just now",
            global->obstacle.at,
            "set here, by what 'pthread_once' calls: call 'pthread_once(&" +
                global->lock->getName().str() + ", …)' before this");
    return;
  }
  if (how == PlaceUse::Reads)
    return;
  // (Threads only read it.)
  if (!state.running.empty() && global->checked) {
    error(
        reference.getExprLoc(), rule::ThreadShare,
        "'" + name + "' is changed while a thread may still read it",
        state.running.begin()->second.by->getExprLoc(),
        "started here: change it before this, or after the thread was joined; "
        "or hold a lock of the file at each use of it");
    return;
  }
  if (global->checked && global->how == Global::Settled)
    ask(&reference, "'" + name + "' is changed");
}

/// Whether `callee` uses its parameter `index`, a lock, only to take it or to
/// give it back.
bool Threads::onlyLocks(const clang::FunctionDecl *callee, unsigned index,
                        unsigned depth) const {
  const clang::FunctionDecl *body =
      callee == nullptr ? nullptr : callee->getDefinition();
  if (body == nullptr || depth > 8 || index >= body->getNumParams() ||
      !isOnlyCalled(*body, facts))
    return false;
  const clang::ParmVarDecl *lock = body->getParamDecl(index);
  const auto names = [&](const clang::Expr *e) {
    const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(strip(e));
    return name != nullptr && name->getDecl() == lock;
  };
  llvm::SmallVector<const clang::Stmt *, 16> left = {body->getBody()};
  while (!left.empty()) {
    const clang::Stmt *each = left.pop_back_val();
    if (each == nullptr)
      continue;
    if (const auto *e = llvm::dyn_cast<clang::DeclRefExpr>(each);
        e != nullptr && names(e))
      return false;
    const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
    for (const clang::Stmt *child : each->children()) {
      const auto *given = llvm::dyn_cast_or_null<clang::Expr>(child);
      if (call != nullptr && given != nullptr && given != call->getCallee() &&
          names(given)) {
        const core::LibraryMatch row = rowOf(*call);
        const auto at = llvm::find(call->arguments(), given);
        if ((row.entry != nullptr && row.entry->thread) ||
            onlyLocks(
                call->getDirectCallee(),
                static_cast<unsigned>(std::distance(call->arg_begin(), at)),
                depth + 1))
          continue;
      }
      left.push_back(child);
    }
  }
  return true;
}

/// `&p->lock`, for more than the functions that take it and give it back:
/// whoever has the address can do that unseen.
void Threads::lockAddress(const clang::UnaryOperator &address) {
  const clang::Expr *named = strip(address.getSubExpr());
  const clang::VarDecl *file = fileObject(&address);
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(named)) {
    const auto *field =
        llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    if (field == nullptr || field->getParent()->isUnion() ||
        kinds.lockOf(*field->getParent()->getDefinition()) != field)
      return;
  } else if (file == nullptr || !facts.guarding.contains(file)) {
    return;
  }
  const clang::Stmt *from = around(&address);
  if (const auto *call =
          llvm::dyn_cast_or_null<clang::CallExpr>(parents->getParent(from))) {
    const core::LibraryMatch row = rowOf(*call);
    if (row.entry != nullptr)
      return;
    for (unsigned i = 0; i < call->getNumArgs(); ++i)
      if (call->getArg(i) == from &&
          onlyLocks(call->getDirectCallee(), i, /*depth=*/0))
        return;
  }
  error(address.getExprLoc(), rule::LockHeld,
        "the address of the lock '" + text(address.getSubExpr()) +
            "' leaves the calls that take it and give it back",
        {},
        "whoever has it could give the lock back unseen: name the lock in each "
        "of those calls; a 'static' function that only takes it, or gives it "
        "back, may be given it too");
}

void Threads::named(State &state, const clang::DeclRefExpr &reference) {
  const auto *variable = llvm::dyn_cast<clang::VarDecl>(reference.getDecl());
  if (variable == nullptr)
    return;
  lentUse(state, reference, *variable);
  useGlobal(state, reference, *variable);
  const auto behind = state.behind.find(variable);
  if (behind == state.behind.end() || behind->second.ended == nullptr ||
      behind->second.owner || onlyTested(&reference))
    return;
  // (Another value is stored in it.)
  if (const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(
          parents->getParent(around(&reference)));
      assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
      assign->getLHS()->IgnoreParens() == &reference)
    return;
  error(reference.getExprLoc(), rule::StaleBorrow,
        "'" + variable->getName().str() +
            "' points into what a lock guards, which was given back",
        behind->second.ended->getExprLoc(),
        "given back here: use it before this, copy what is needed, or take the "
        "object out and own it");
}

//===----------------------------------------------------------------------===//
// Values
//===----------------------------------------------------------------------===//

/// What `value`, a pointer, leads into of what a held lock guards.
std::optional<Behind> Threads::leads(const State &state,
                                     const clang::Expr *value) const {
  value = strip(value);
  if (!value->getType()->isPointerType() && !value->getType()->isArrayType())
    return std::nullopt;
  if (const auto *choice = llvm::dyn_cast<clang::ConditionalOperator>(value)) {
    if (const auto yes = leads(state, choice->getTrueExpr()))
      return yes;
    return leads(state, choice->getFalseExpr());
  }
  const clang::QualType type = value->getType();
  const clang::QualType pointee =
      type->isPointerType() ? type->getPointeeType() : clang::QualType();
  const bool plain =
      pointee.isNull() ||
      (!kinds.shareable(pointee) &&
       !(pointee.isConstQualified() &&
         (kinds.frozen(pointee) || kinds.readable(pointee, /*note=*/false))));
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(value)) {
    const core::LibraryMatch row = rowOf(*call);
    const clang::QualType result = call->getCallReturnType(ast);
    if (saysOwner(result, ast) || (row.entry != nullptr && row.entry->owned))
      return std::nullopt;
    for (unsigned i = 0; i < call->getNumArgs(); ++i) {
      const clang::Expr *given = call->getArg(i);
      if (!given->getType()->isPointerType())
        continue;
      if (!resultPointsInto(*call, i) && (row.entry != nullptr || !plain))
        continue;
      if (std::optional<Behind> found = leads(state, given)) {
        found->owner = false;
        return found;
      }
      if (const std::optional<Name> object = pointeeName(given);
          object && !isAlone(state, *object))
        if (const clang::FieldDecl *lock =
                kinds.lockOf(strip(given)->getType()->isPointerType()
                                 ? strip(given)->getType()->getPointeeType()
                                 : given->getType()->getPointeeType()))
          if (const std::string key = holdKey(*object, *lock);
              state.held.contains(key))
            return Behind{.key = key};
    }
    // (`find(key)`, which looks in a table of the file under its lock.)
    if (plain)
      if (const clang::VarDecl *lock = searchedUnder(*call);
          lock != nullptr && state.held.contains(keyOf(lock)))
        return Behind{.key = keyOf(lock)};
    return std::nullopt;
  }
  const bool owner = saysOwner(type, ast) && value->isLValue();
  const auto *address = llvm::dyn_cast<clang::UnaryOperator>(value);
  const bool inside =
      type->isArrayType() ||
      (address != nullptr && address->getOpcode() == clang::UO_AddrOf) ||
      llvm::isa<clang::BinaryOperator>(value);
  if (!inside && !owner && !plain && !llvm::isa<clang::DeclRefExpr>(value))
    return std::nullopt;
  if (const std::optional<Guarded> found = guarded(value)) {
    if (isAlone(state, found->object))
      return std::nullopt;
    if (!state.held.contains(found->key))
      return std::nullopt;
    return Behind{.key = found->key, .owner = owner};
  }
  // `v->next`, `v`, `&v->part`.
  Name name;
  const bool reached =
      value->isLValue() ? place(value, name) : this->pointee(value, name);
  if (!reached || name.root == nullptr)
    return std::nullopt;
  const auto from = state.behind.find(name.root);
  if (from == state.behind.end())
    return std::nullopt;
  Behind behind = from->second;
  if (!llvm::isa<clang::DeclRefExpr>(value))
    behind.owner = owner;
  return behind;
}

/// The lock of the file that is held at each call of the function that `call`
/// calls, if it uses what the lock guards.
const clang::VarDecl *
Threads::searchedUnder(const clang::CallExpr &call) const {
  const clang::FunctionDecl *callee = call.getDirectCallee();
  if (callee == nullptr)
    return nullptr;
  const auto known = facts.entries.find(callee->getCanonicalDecl());
  const auto reach = facts.reach.find(callee->getCanonicalDecl());
  if (known == facts.entries.end() || reach == facts.reach.end())
    return nullptr;
  for (const clang::VarDecl *lock : known->second.held)
    if (llvm::any_of(reach->second.uses, [&](const auto &use) {
          const GlobalFacts *global =
              globalOf(llvm::dyn_cast<clang::VarDecl>(use.first));
          return global != nullptr && global->how == GlobalFacts::How::Locked &&
                 global->lock == lock;
        }))
      return lock;
  return nullptr;
}

void Threads::changed(State &state, const clang::ValueDecl &declaration,
                      bool stepped) {
  for (auto it = state.held.begin(); it != state.held.end();)
    it = it->second.mentions.contains(&declaration) ? state.held.erase(it)
                                                    : std::next(it);
  for (Lend &lend : state.lends) {
    if (lend.joined == &declaration)
      lend.joined = nullptr;
    if (lend.counter == &declaration && lend.slot != Slot::Whole)
      lend.slot = stepped ? Slot::Earlier : Slot::Whole;
  }
  std::vector<Lend> once;
  for (const Lend &lend : state.lends)
    if (!llvm::is_contained(once, lend))
      once.push_back(lend);
  state.lends = std::move(once);
}

/// The local pointer that takes the block that `call` returns.
const clang::VarDecl *Threads::takerOf(const clang::CallExpr &call) const {
  const clang::Expr *from = around(&call);
  const clang::Stmt *parent = parents->getParent(from);
  const clang::VarDecl *into = nullptr;
  if (const auto *declared = llvm::dyn_cast_or_null<clang::DeclStmt>(parent)) {
    for (const clang::Decl *each : declared->decls())
      if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
          variable != nullptr && variable->getInit() == from)
        into = variable;
  } else if (const auto *assign =
                 llvm::dyn_cast_or_null<clang::BinaryOperator>(parent);
             assign != nullptr && assign->getOpcode() == clang::BO_Assign) {
    into = variableOf(assign->getLHS());
  }
  return into != nullptr && isLocal(into) && into->getType()->isPointerType() &&
                 saysOwner(call.getCallReturnType(ast), ast)
             ? into
             : nullptr;
}

/// Amendment 28: `call` keeps the object that `given` points to in the block
/// that it returns, or in the one other object that it was given that may hold
/// it. `before`: the loans until then, and the object is the function's alone
/// when they and this one are over; null: it is not.
void Threads::lendTo(State &state, const clang::CallExpr &call,
                     const clang::Expr *given, clang::QualType type,
                     const Loans *before) {
  const std::optional<Name> object = pointeeName(given);
  if (!object || object->root == nullptr || !isLocal(object->root))
    return;
  const clang::QualType pointee = type->getPointeeType();
  const auto isThreads = [&](clang::QualType each) {
    return kinds.guards(each) || kinds.hasThreads(each);
  };
  const clang::VarDecl *holder = takerOf(call);
  clang::QualType holding;
  bool shared = false;
  if (holder != nullptr) {
    holding = call.getCallReturnType(ast)->getPointeeType();
  } else {
    for (const clang::Expr *other : call.arguments()) {
      const clang::QualType held = strip(other)->getType();
      if (strip(other) == strip(given) || !held->isPointerType() ||
          held->getPointeeType().isConstQualified())
        continue;
      const clang::QualType inside = held->getPointeeType();
      const std::optional<Name> into = pointeeName(other);
      if (!into || into->root == nullptr || !isLocal(into->root) ||
          into->root == object->root ||
          (definitionOf(inside) != nullptr && !kinds.mayKeep(inside, pointee)))
        continue;
      if (holder != nullptr)
        return;
      holder = into->root;
      holding = inside;
      // (Its threads have it: until they are joined.)
      shared = !isAlone(state, *into);
      // (Nobody else has either yet.)
      if (!shared && !holder->getType()->isPointerType())
        return;
    }
  }
  if (holder == nullptr || holder == object->root)
    return;
  if (before != nullptr)
    state.loans = *before;
  Loan &loan = state.loans[{object->root, holder}];
  loan.returns = before != nullptr;
  loan.by = &call;
  loan.shared = shared;
  loan.reads =
      loan.reads || (pointee.isConstQualified() && !kinds.shareable(pointee) &&
                     isThreads(holding) && kinds.mayKeep(holding, pointee));
}

/// Nobody has what `holder` pointed to any more.
void Threads::giveBackLoans(State &state, const clang::VarDecl *holder) {
  llvm::SmallVector<const clang::VarDecl *, 2> back;
  for (auto it = state.loans.begin(); it != state.loans.end();) {
    if (it->first.second != holder) {
      ++it;
      continue;
    }
    if (it->second.returns)
      back.push_back(it->first.first);
    it = state.loans.erase(it);
  }
  for (const clang::VarDecl *object : back)
    if (llvm::none_of(state.loans, [&](const auto &each) {
          return each.first.first == object;
        }))
      state.alone.insert(object);
}

/// The address that `pointer` is was kept: others may have the object.
void Threads::keep(State &state, const clang::Expr *pointer) {
  pointer = strip(pointer);
  if (!pointer->getType()->isPointerType() &&
      !pointer->getType()->isArrayType())
    return;
  if (const auto *choice =
          llvm::dyn_cast<clang::ConditionalOperator>(pointer)) {
    keep(state, choice->getTrueExpr());
    keep(state, choice->getFalseExpr());
    return;
  }
  const auto *address = llvm::dyn_cast<clang::UnaryOperator>(pointer);
  if (!llvm::isa<clang::DeclRefExpr>(pointer) &&
      (address == nullptr || address->getOpcode() != clang::UO_AddrOf))
    return;
  const std::optional<Name> object = pointeeName(pointer);
  if (!object || object->root == nullptr)
    return;
  if (const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(object->root))
    facts.keeps[parameter] = true;
  const clang::VarDecl *holder = holderOf(pointer);
  if (holder != nullptr && holder != object->root &&
      (isAlone(state, *object) || state.heldBy.contains(object->root))) {
    state.heldBy[object->root].insert(holder);
    return;
  }
  forgo(state, *object->root);
}

/// Each pointer in an object of type `holder` is declared WEAVEC_BORROWED: a
/// function that is given the object keeps none of them.
bool Threads::onlyBorrows(clang::QualType holder, unsigned depth) const {
  while (const clang::ArrayType *array = ast.getAsArrayType(holder))
    holder = array->getElementType();
  if (holder->isPointerType())
    return holder->isFunctionPointerType() ||
           hasAnnotation(annotationsOf(holder, ast), BorrowedAnnotation);
  const clang::RecordDecl *record = holder->getAsRecordDecl();
  if (record == nullptr)
    return true;
  record = record->getDefinition();
  return record != nullptr && !record->isUnion() && depth < 8 &&
         llvm::all_of(
             record->fields(),
             [&](const clang::FieldDecl *field) {
               return onlyBorrows(field->getType(), depth + 1);
             });
}

/// More than this function has `variable`, or what it holds, from here on.
void Threads::forgo(State &state, const clang::VarDecl &variable) {
  state.alone.erase(&variable);
  state.own.erase(&variable);
  for (auto &[names, loan] : state.loans)
    if (names.first == &variable)
      loan.returns = false;
  state.heldBy.erase(&variable);
  for (auto it = state.heldBy.begin(); it != state.heldBy.end();) {
    if (!it->second.contains(&variable)) {
      ++it;
      continue;
    }
    state.alone.erase(it->first);
    it = state.heldBy.erase(it);
  }
}

/// The local, a struct or an array, that `value` is stored in.
const clang::VarDecl *Threads::holderOf(const clang::Expr *value) const {
  const clang::Stmt *from = value;
  const clang::Stmt *parent = parents->getParent(from);
  while (llvm::isa_and_nonnull<clang::ParenExpr, clang::CastExpr,
                               clang::InitListExpr, clang::CompoundLiteralExpr>(
      parent)) {
    from = parent;
    parent = parents->getParent(from);
  }
  const clang::VarDecl *into = nullptr;
  if (const auto *declared = llvm::dyn_cast_or_null<clang::DeclStmt>(parent)) {
    for (const clang::Decl *each : declared->decls())
      if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
          variable != nullptr && variable->getInit() == from)
        into = variable;
  } else if (const auto *assign =
                 llvm::dyn_cast_or_null<clang::BinaryOperator>(parent);
             assign != nullptr && assign->getOpcode() == clang::BO_Assign) {
    Name to;
    if (place(assign->getLHS(), to) && !to.behind)
      into = to.root;
  }
  if (into == nullptr || !isLocal(into) || into->getType()->isPointerType())
    return nullptr;
  return into;
}

void Threads::assigned(State &state, const clang::VarDecl &variable,
                       const clang::Expr *value) {
  const std::optional<Behind> behind =
      value == nullptr ? std::nullopt : leads(state, value);
  bool alone = false;
  bool own = false;
  const clang::CallExpr *result = nullptr;
  if (value != nullptr) {
    const clang::Expr *from = strip(value);
    result = llvm::dyn_cast<clang::CallExpr>(from);
    if (variable.getType()->isPointerType()) {
      if (result != nullptr) {
        const core::LibraryMatch row = rowOf(*result);
        const bool made = saysOwner(result->getCallReturnType(ast), ast);
        // (`xcalloc`, of a `void *`, makes a block that nothing is in.)
        own = made && kinds.hasThreads(variable.getType()->getPointeeType()) &&
              !result->getCallReturnType(ast)->isVoidPointerType();
        alone = (row.entry != nullptr && row.entry->owned) || (made && !own);
        // (`pool_new`: its threads run already.)
      } else if (const std::optional<Name> object = pointeeName(from)) {
        alone = isAlone(state, *object);
      }
    }
  }
  changed(state, variable, /*stepped=*/false);
  // (It is another object, or holds another.)
  std::erase_if(state.loans, [&](const auto &each) {
    return variable.getType()->isPointerType() &&
           (each.first.first == &variable ||
            (each.first.second == &variable && each.second.by != result));
  });
  state.within.erase(&variable);
  leadsElsewhere(state, variable, value);
  if (variable.getType()->isPointerType()) {
    state.alone.erase(&variable);
    state.own.erase(&variable);
    if (alone && isLocal(&variable))
      state.alone.insert(&variable);
    if (own && isLocal(&variable))
      state.own.insert(&variable);
  }
  state.behind.erase(&variable);
  if (behind && isLocal(&variable))
    state.behind[&variable] = *behind;
  state.results.erase(&variable);
  // (`int started = pthread_create(…) == 0;`)
  bool zero = false;
  if (value != nullptr && variable.getType()->isIntegralOrEnumerationType()) {
    const clang::Expr *from = strip(value);
    while (true) {
      const auto *negated = llvm::dyn_cast<clang::UnaryOperator>(from);
      const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(from);
      if (negated != nullptr && negated->getOpcode() == clang::UO_LNot) {
        from = strip(negated->getSubExpr());
        zero = !zero;
      } else if (binary != nullptr && binary->isEqualityOp() &&
                 constant(binary->getRHS()) == 0) {
        from = strip(binary->getLHS());
        zero = zero != (binary->getOpcode() == clang::BO_EQ);
      } else {
        break;
      }
    }
    result = llvm::dyn_cast<clang::CallExpr>(from);
  }
  if (result != nullptr && isLocal(&variable))
    if (const core::LibraryMatch row = rowOf(*result);
        row.entry != nullptr && (row.entry->spawn || row.entry->thread))
      state.results[&variable] = {.call = result, .zero = zero};
}

/// `L = R`, where L is no variable.
void Threads::stored(State &state, const clang::BinaryOperator &assign) {
  const clang::Expr *to = strip(assign.getLHS());
  const clang::Expr *value = assign.getRHS();
  // (`e->prev = e->next = NULL;`)
  while (const auto *inner =
             llvm::dyn_cast<clang::BinaryOperator>(strip(value))) {
    if (inner->getOpcode() != clang::BO_Assign)
      break;
    value = inner->getRHS();
  }
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(to))
    changed(state, *member->getMemberDecl(), /*stepped=*/false);
  if (assign.getOpcode() == clang::BO_Assign)
    takesOut(state, assign);
  if (assign.getOpcode() != clang::BO_Assign ||
      !value->getType()->isPointerType() || isNull(value, ast))
    return;
  const std::optional<Behind> from = leads(state, value);
  const bool owner = saysOwner(to->getType(), ast);
  // What L is in.
  std::optional<std::string> into;
  bool alone = false;
  if (const std::optional<Guarded> found = guarded(to)) {
    alone = isAlone(state, found->object);
    into = found->key;
  }
  Name name;
  const bool named = place(to, name) && name.root != nullptr;
  if (!into && named) {
    if (const auto behind = state.behind.find(name.root);
        behind != state.behind.end()) {
      into = behind->second.key;
    } else if (from && isLocal(name.root) && !name.behind) {
      state.behind[name.root] = *from;
      return;
    }
  }
  if (from && !owner && !into && isLocal(name.root) &&
      partOf(name, name.root)) {
    // `j->prev = p->tail;`: `j` goes into the list.
    state.within.try_emplace(name.root,
                             State::Within{.key = from->key, .value = value});
    return;
  }
  if (from && !owner && (!into || (*into != from->key && !alone))) {
    error(value->getExprLoc(), rule::Escape,
          "'" + text(value) +
              "' points into what a lock guards, and is kept where the lock is "
              "not needed to use it",
          {},
          "copy what is needed; or take the object out of what the lock guards "
          "and own it",
          keptWant(name.root));
    return;
  }
  if (into && !alone && !owner && !from) {
    const clang::Expr *given = strip(value);
    const clang::QualType type = given->getType();
    const clang::QualType pointee = value->getType()->getPointeeType();
    const clang::VarDecl *variable = variableOf(given);
    const auto *call = llvm::dyn_cast<clang::CallExpr>(given);
    kinds.givenAt = value->getExprLoc();
    const bool own =
        saysOwner(type, ast) ||
        (variable != nullptr && state.alone.contains(variable)) ||
        (call != nullptr &&
         (saysOwner(call->getCallReturnType(ast), ast) ||
          (rowOf(*call).entry != nullptr && rowOf(*call).entry->owned)));
    if (!own && !type->isArrayType() && !pointee->isFunctionType() &&
        !llvm::isa<clang::StringLiteral>(given) && !kinds.shareable(pointee) &&
        !(pointee.isConstQualified() &&
          (kinds.frozen(pointee) || kinds.readable(pointee)))) {
      if (assumes(pointee, value->getExprLoc()))
        return;
      error(value->getExprLoc(), rule::ThreadShare,
            "each thread that takes the lock could use what '" + text(value) +
                "' points to, which this function's thread may use too",
            {},
            "give the block away (a 'WEAVEC_OWNED' parameter and member), copy "
            "what is needed, or give its struct a lock",
            keptWant(rootVariable(given)));
      return;
    }
  }
  // (The holder of a loan went on: nothing says until when.)
  if (const clang::VarDecl *moved = variableOf(strip(value));
      moved != nullptr && owner)
    std::erase_if(state.loans,
                  [&](const auto &each) { return each.first.second == moved; });
  // `p->head = j;`: from here on `j` points into what the lock guards.
  if (const clang::VarDecl *variable = variableOf(strip(value));
      into && !alone && owner && !from && variable != nullptr &&
      isLocal(variable)) {
    state.behind[variable] = Behind{.key = *into};
    if (const auto within = state.within.find(variable);
        within != state.within.end() && within->second.key == *into)
      state.within.erase(within);
  }
  // (`q->tail = &q->head;`: who has one has the other.)
  if (const std::optional<Name> object = pointeeName(value);
      object && object->root != nullptr && object->root == name.root &&
      partOf(*object, object->root) && partOf(name, name.root))
    return;
  keep(state, value);
}

//===----------------------------------------------------------------------===//
// Calls
//===----------------------------------------------------------------------===//

void Threads::giveBack(State &state, const std::string &key,
                       const clang::CallExpr &by) {
  keepsWithin(state, key);
  for (auto &[variable, behind] : state.behind)
    if (behind.key == key && behind.ended == nullptr)
      behind.ended = &by;
}

void Threads::keepsWithin(State &state, const std::string &key) {
  for (auto it = state.within.begin(); it != state.within.end();) {
    if (!key.empty() && it->second.key != key) {
      ++it;
      continue;
    }
    const clang::Expr *value = it->second.value;
    error(value->getExprLoc(), rule::Escape,
          "'" + text(value) +
              "' points into what a lock guards, and is kept where the lock is "
              "not needed to use it",
          {},
          "copy what is needed; or put '" + it->first->getName().str() +
              "' into what the lock guards before the lock is given back");
    it = state.within.erase(it);
  }
}

void Threads::takesOut(State &state, const clang::BinaryOperator &assign) {
  if (!replacing)
    replacing.emplace(function.getBody(), ast);
  const clang::MemberExpr *link = unlinkedBy(assign, *replacing, ast);
  // (A node that another goes in front of stays in the list.)
  if (link == nullptr || replacing->before(assign).link != nullptr)
    return;
  if (const auto behind =
          state.behind.find(variableOf(link->getBase()->IgnoreParenImpCasts()));
      behind != state.behind.end())
    behind->second.owner = true;
}

void Threads::unlend(State &state,
                     llvm::function_ref<bool(const Lend &)> which) {
  llvm::SmallVector<const clang::VarDecl *, 2> back;
  llvm::erase_if(state.lends, [&](const Lend &lend) {
    if (!which(lend))
      return false;
    if (lend.returns)
      back.push_back(lend.object);
    return true;
  });
  const auto over = [&](const clang::VarDecl *object) {
    return llvm::none_of(
        state.lends, [&](const Lend &lend) { return lend.object == object; });
  };
  for (const clang::VarDecl *object : back)
    if (over(object))
      state.alone.insert(object);
  for (const auto &[object, holders] : state.heldBy)
    if (over(object) && llvm::all_of(holders, over))
      state.alone.insert(object);
}

/// Threads of an object, whose handles are in it, were joined.
void Threads::joined(State &state, llvm::StringRef handle) {
  for (auto it = state.own.begin(); it != state.own.end();) {
    llvm::StringRef rest = handle;
    if (!rest.consume_front(keyOf(*it)) ||
        !(rest.starts_with("*") || rest.starts_with("."))) {
      ++it;
      continue;
    }
    state.alone.insert(*it);
    it = state.own.erase(it);
  }
}

void Threads::lockCall(State &state, const clang::CallExpr &call,
                       const core::LibThread &thread) {
  const clang::Expr *given = strip(call.getArg(thread.argument));
  if (thread.does == Does::Once) {
    if (const clang::VarDecl *flag = fileObject(given))
      state.after.insert(flag);
    return;
  }
  if (thread.does == Does::Quits) {
    // What the function returns, which its caller would not know of.
    const clang::Expr *value = call.getArg(thread.argument);
    const bool runs =
        function.getReturnType()->isVoidPointerType() &&
        function.getNumParams() == 1 && !function.isExternallyVisible() &&
        llvm::none_of(facts.reach, [&](const auto &each) {
          return each.second.calls.contains(function.getCanonicalDecl());
        });
    if (!isNull(value, ast) && !runs)
      error(value->getExprLoc(), rule::ThreadSend,
            "'" + text(value) + "' is what the thread returns, and '" +
                function.getName().str() +
                "' is no function that only threads run",
            {},
            "return it to the function that the thread starts with, which is "
            "'static' and has it as its result");
    leave(state, call.getExprLoc());
    return;
  }
  if (thread.does == Does::Joins || thread.does == Does::Detaches) {
    const clang::Expr *index = nullptr;
    const std::string handle = handleOf(given, &index);
    if (handle.empty())
      return;
    if (thread.does == Does::Joins) {
      if (facts.giving.contains(&call) &&
          isNull(call.getArg(*thread.result), ast))
        error(call.getExprLoc(), rule::ThreadSend,
              "the thread returns a block, and this join drops it", {},
              "take it, and release it: 'void *result = NULL; pthread_join(t, "
              "&result); free(result);'");
      if (index == nullptr || constant(index))
        over(state, elementOf(handle, index == nullptr ? std::nullopt
                                                       : constant(index)));
      if (index == nullptr) {
        joined(state, handle);
        unlend(state, [&](const Lend &lend) { return lend.handle == handle; });
        return;
      }
      const auto at = constant(index);
      if (at)
        unlend(state, [&](const Lend &lend) {
          return lend.handle == handle && lend.index == at;
        });
      for (Lend &lend : state.lends)
        if (lend.handle == handle && lend.paired)
          lend.joined = variableOf(index);
      return;
    }
    for (const Lend &lend : state.lends)
      if (lend.handle == handle && lend.key.empty() &&
          (lend.alone || !lend.object->getType()->isPointerType())) {
        error(call.getExprLoc(), rule::ThreadLent,
              "'" + lend.object->getName().str() +
                  "' is lent to a thread that nobody will join",
              lend.by->getExprLoc(),
              "the thread was started with it here: join it, or give it a "
              "block of its own (a 'void *WEAVEC_OWNED' parameter)");
        break;
      }
    llvm::erase_if(state.lends,
                   [&](const Lend &lend) { return lend.handle == handle; });
    return;
  }
  // (`&q->lock`, or a lock that is no member and guards nothing.)
  const auto *address = llvm::dyn_cast<clang::UnaryOperator>(given);
  const auto *member =
      address == nullptr || address->getOpcode() != clang::UO_AddrOf
          ? nullptr
          : llvm::dyn_cast<clang::MemberExpr>(strip(address->getSubExpr()));
  const auto *field =
      member == nullptr
          ? nullptr
          : llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
  Name object;
  // (`&lock`, a global, which guards what the file uses under it.)
  const clang::VarDecl *file = member == nullptr ? fileObject(given) : nullptr;
  // (`static void xlock(pthread_mutex_t *m)`: the caller's matter.)
  const auto *wrapped = llvm::dyn_cast_or_null<clang::ParmVarDecl>(
      member == nullptr && file == nullptr ? variableOf(given) : nullptr);
  if (wrapped != nullptr && !isOnlyCalled(function, facts))
    return;
  if (file == nullptr && wrapped == nullptr &&
      (field == nullptr || field->getParent()->isUnion() ||
       kinds.lockOf(*field->getParent()->getDefinition()) != field ||
       !objectOf(*member, object)))
    return;
  std::string key;
  std::string name;
  if (file != nullptr) {
    key = keyOf(file);
    name = file->getName().str();
  } else if (wrapped != nullptr) {
    key = keyOf(wrapped) + "*";
    name = "*" + wrapped->getName().str();
    if (thread.does == Does::MakesLock)
      return;
  } else {
    key = holdKey(object, *field);
    name = text(member);
  }
  const auto held = state.held.find(key);
  if (file != nullptr && thread.does == Does::MakesLock) {
    facts.fileMakes.insert({function.getCanonicalDecl(), file});
    if (facts.guarding.contains(file) && !aloneFor(state, file))
      error(call.getExprLoc(), rule::ThreadShare,
            "'" + name +
                "' is made or destroyed, and another thread may use it",
            {},
            "do it before a thread is started, or after each was joined; its "
            "initializer makes it too ('PTHREAD_MUTEX_INITIALIZER')");
    else if (facts.guarding.contains(file))
      ask(given, "'" + name + "' is made or destroyed");
    return;
  }
  // (A lock that nothing is used under is the program's own affair.)
  const bool quiet = file != nullptr && !facts.guarding.contains(file);
  const auto relock = [&] {
    facts.givesUp.insert(function.getCanonicalDecl());
    if (report == nullptr)
      facts.leaves[function.getCanonicalDecl()].relocks.emplace(
          key, holdNamed(name, file));
  };
  switch (thread.does) {
  case Does::Locks:
  case Does::TryLocks: {
    if (held != state.held.end() && !held->second.asked) {
      if (quiet)
        return;
      llvm::StringRef why = "taken here; a second time waits for itself for "
                            "ever";
      if (held->second.inferred)
        why = "each call of this function in the file is made while it is held";
      else if (held->second.given)
        why = "the caller holds it: 'WEAVEC_LOCKED' says so here";
      error(call.getExprLoc(), rule::LockHeld,
            "'" + name + "' is taken and is held already", held->second.at,
            why.str());
      return;
    }
    Hold hold;
    hold.text = name;
    hold.at = call.getExprLoc();
    hold.by = &call;
    hold.mentions = object.mentions;
    hold.shared = thread.shared;
    hold.asked = thread.does == Does::TryLocks;
    hold.file = file;
    // (Amendment 28: what a `WEAVEC_LOCKED` parameter says is so again.)
    const State &first = entry();
    if (const auto before = first.held.find(key); before != first.held.end())
      hold.given = before->second.given && !hold.asked;
    state.held[key] = std::move(hold);
    return;
  }
  case Does::Unlocks:
    if (held != state.held.end() && held->second.given)
      relock();
    if (held == state.held.end() || held->second.inferred) {
      const bool leaves = leavesToCaller(key, file);
      if (leaves && report == nullptr)
        facts.leaves[function.getCanonicalDecl()].gives.emplace(
            key, holdNamed(name, file));
      facts.givesUp.insert(function.getCanonicalDecl());
      if (!leaves && !quiet)
        error(call.getExprLoc(), rule::LockHeld,
              "'" + name + "' is given back and is not held here", {},
              "it was not taken on every path to this call");
    }
    if (held != state.held.end())
      state.held.erase(held);
    giveBack(state, key, call);
    return;
  case Does::Waits:
    if (held == state.held.end() && !quiet)
      error(call.getExprLoc(), rule::LockHeld,
            "'" + name + "' is not held here, and the wait gives it back", {},
            parameterOf(object) != nullptr
                ? "take it before the test of what is waited for; or, if each "
                  "caller holds it, declare the parameter 'WEAVEC_LOCKED'"
                : "take it before the test of what is waited for");
    if (held == state.held.end() || held->second.given || held->second.inferred)
      relock();
    giveBack(state, key, call);
    return;
  case Does::MakesLock: {
    const clang::ParmVarDecl *parameter = parameterOf(object);
    if (parameter != nullptr)
      facts.makes.insert(parameter);
    if (isAlone(state, object))
      return;
    if (object.root != nullptr && object.root->hasGlobalStorage()) {
      facts.fileMakes.insert(
          {function.getCanonicalDecl(), object.root->getCanonicalDecl()});
      if (aloneWith(state, object)) {
        ask(given, "'" + name + "' is made or destroyed");
        return;
      }
    }
    std::optional<Want> want;
    if (parameter != nullptr && facts.releases.contains(parameter)) {
      error(
          call.getExprLoc(), rule::ThreadShare,
          "'" + name +
              "' is made or destroyed, and another thread may have the object",
          {},
          hasAnnotation(annotationsOf(parameter->getType(), ast),
                        OwnedAnnotation)
              ? "nothing here shows that the threads whose handles are in '" +
                    parameter->getName().str() +
                    "' have ended: join them in this function, or in one of "
                    "this file that it calls"
              : "the function releases '" + parameter->getName().str() +
                    "': declare it 'WEAVEC_OWNED', and no other thread has it");
      return;
    }
    if (parameter != nullptr) {
      Want fix;
      fix.kind = Want::Kind::Says;
      fix.declaration = parameter;
      fix.annotation = "WEAVEC_UNSHARED";
      fix.description = "it makes or destroys the lock";
      want = std::move(fix);
    }
    error(call.getExprLoc(), rule::ThreadShare,
          "'" + name +
              "' is made or destroyed, and another thread may have the object",
          {},
          parameter != nullptr
              ? "declare the parameter 'WEAVEC_UNSHARED': no other thread has "
                "the object while the function runs"
              : "do it before a thread is given the object, or after each was "
                "joined; a global's lock is made by its initializer "
                "('PTHREAD_MUTEX_INITIALIZER')",
          std::move(want));
    return;
  }
  case Does::Joins:
  case Does::Detaches:
  case Does::Quits:
  case Does::Once:
    return;
  }
}

/// §5: a thread is started.
void Threads::start(State &state, const clang::CallExpr &call,
                    const core::LibSpawn &spawn) {
  {
    const clang::Expr *index = nullptr;
    const std::string handle = handleOf(call.getArg(spawn.handle), &index);
    const auto [at, added] = state.running.try_emplace(
        elementOf(handle, index == nullptr ? std::nullopt : constant(index)));
    at->second.by = &call;
    at->second.again |= !added;
  }
  const clang::FunctionDecl *runs = functionNamed(call.getArg(spawn.function));
  if (runs == nullptr) {
    error(
        call.getExprLoc(), rule::NotModeled,
        "the thread runs a function that the call does not name", {},
        "name it: 'pthread_create(&t, NULL, worker, argument)'; what it is to "
        "do can be a member of what it is given");
    return;
  }
  if (saysOwner(runs->getReturnType(), ast)) {
    const std::string handle = handleOf(call.getArg(spawn.handle));
    const Results &known = results[handle];
    const auto self =
        llvm::find_if(known.starts, [&](const Results::Each &each) {
          return each.call == &call;
        });
    // Joined where another thread's result may come.
    const bool taken =
        !handle.empty() && self != known.starts.end() &&
        llvm::any_of(known.joins, [&](const Results::Each &join) {
          return join.meets(*self);
        });
    if (!taken)
      error(call.getArg(spawn.function)->getExprLoc(), rule::ThreadSend,
            "the thread returns a block, and nothing in '" +
                function.getName().str() + "' takes it",
            {},
            "take it where this function joins the thread, 'pthread_join(t, "
            "&result)', or store it in what the thread is given, and return "
            "NULL");
    else if (llvm::any_of(known.joins, [&](const Results::Each &join) {
               return join.meets(*self) &&
                      llvm::any_of(known.starts,
                                   [&](const Results::Each &each) {
                                     return !each.gives && each.meets(join);
                                   });
             }))
      error(call.getArg(spawn.function)->getExprLoc(), rule::ThreadSend,
            "the thread returns a block, and another with the same handle does "
            "not",
            {}, "give each its own handle");
  }
  const clang::Expr *given = call.getArg(spawn.argument);
  const clang::Expr *argument = strip(given);
  // (`struct task *task = &tasks[i];`)
  if (itemOf(argument) != nullptr)
    argument = strip(variableOf(argument)->getInit());
  if (isNull(given, ast) || argument->getType()->isIntegerType())
    return;
  const clang::QualType pointee = argument->getType()->isPointerType()
                                      ? argument->getType()->getPointeeType()
                                      : argument->getType();
  const bool gives = givesThread(call, spawn.argument);
  const auto cannotGo = [&](const ThreadKinds::Stays &stays) {
    if (stays.type->isPointerType() &&
        assumes(stays.type->getPointeeType(), given->getExprLoc()))
      return;
    const std::string what =
        stays.field == nullptr
            ? "'" + text(given) + "'"
            : "'" + stays.field->getName().str() + "' in what it is given";
    // (Without the annotations beside the '*'.)
    const clang::QualType type =
        stays.type->isPointerType()
            ? ast.getPointerType(stays.type->getPointeeType())
            : stays.type;
    error(given->getExprLoc(), rule::ThreadSend,
          "the thread cannot have " + what + ": this thread may go on using " +
              "what that '" + shownType(type, ast) + "' points to",
          stays.field == nullptr ? clang::SourceLocation()
                                 : stays.field->getLocation(),
          "own what it points to ('WEAVEC_OWNED'), give its struct a lock, or "
          "make it a pointer to 'const'");
  };
  if (pointee->isVoidType()) {
    cannotGo({.field = nullptr, .type = argument->getType()});
    return;
  }
  const std::optional<Name> object = pointeeName(argument);
  const bool shares = kinds.shareable(pointee);
  const clang::RecordDecl *record = definitionOf(pointee);
  if (record != nullptr)
    facts.sent.insert(record);
  if (!shares || (record != nullptr && kinds.isLoose(*record))) {
    kinds.givenAt = given->getExprLoc();
    const auto stays = kinds.staying(pointee);
    for (const ThreadKinds::Stays &each : stays) {
      // (What it points to is lent as well: §5.)
      if (!gives && object && object->root != nullptr &&
          each.field != nullptr && each.field->getParent() == record &&
          each.field->getType()->isPointerType() &&
          isLentToo(*object->root, *each.field))
        continue;
      cannotGo(each);
      return;
    }
  }
  if (gives)
    return;
  const clang::VarDecl *root = object ? object->root : nullptr;
  if (shares && root != nullptr && !isLocal(root) && !object->behind)
    return;
  Lend lend;
  lend.by = &call;
  const clang::Expr *handleIndex = nullptr;
  lend.handle = handleOf(call.getArg(spawn.handle), &handleIndex);
  // (The object holds the handle, or what owns the object does: §6.)
  if (shares && object && root != nullptr && object->owned) {
    const llvm::StringRef handle = lend.handle;
    llvm::StringRef rest = handle;
    if (handle.starts_with(object->key) ||
        (object->behind && rest.consume_front(keyOf(root)) &&
         rest.starts_with("*") && object->key != keyOf(root) + "*")) {
      // (If it is not started, the object is as it was.)
      state.shared[root] = state.alone.erase(root) != 0 ? &call : nullptr;
      if (state.shared[root] != nullptr)
        state.own.insert(root);
      return;
    }
  }
  const bool local =
      isLocal(root) &&
      (!object->behind || (root->getType()->isPointerType() &&
                           state.alone.contains(root) && object->owned));
  const bool kept =
      root != nullptr && object->behind &&
      hasAnnotation(annotationsOf(root->getType(), ast), EscapesAnnotation);
  if (shares && !local && kept)
    return;
  if (!local && !(shares && isLocal(root))) {
    error(given->getExprLoc(), rule::ThreadSend,
          "the thread is given '" + text(given) +
              "', which this function does not have for itself",
          {},
          shares
              ? "the object must live as long as the thread: a local that is "
                "joined before the function returns, a global, or a "
                "'WEAVEC_ESCAPES' parameter"
              : "lend it a local, give it a block of its own (a 'void "
                "*WEAVEC_OWNED' parameter), or put a lock in the struct");
    return;
  }
  lend.object = root;
  lend.alone = !shares;
  lend.lookedAt = !shares && onlyReads(*runs, ast);
  lend.returns = state.alone.contains(root);
  // Which element it is.
  const clang::Expr *index = nullptr;
  // (`lines[i]`, which is an array.)
  if (const auto *row = llvm::dyn_cast<clang::ArraySubscriptExpr>(argument);
      row != nullptr && row->getType()->isArrayType()) {
    index = row->getIdx();
  } else if (const auto *address =
                 llvm::dyn_cast<clang::UnaryOperator>(argument);
             address != nullptr && address->getOpcode() == clang::UO_AddrOf) {
    if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(
            strip(address->getSubExpr())))
      index = element->getIdx();
  } else if (const auto *sum = llvm::dyn_cast<clang::BinaryOperator>(argument);
             sum != nullptr && sum->isAdditiveOp()) {
    index = sum->getRHS();
  }
  if (index != nullptr) {
    lend.counter = variableOf(index);
    lend.index = constant(index);
    lend.element = true;
    lend.paired = handleIndex != nullptr && lend.counter != nullptr &&
                  lend.counter == variableOf(handleIndex);
  } else if (handleIndex != nullptr) {
    lend.counter = variableOf(handleIndex);
    lend.index = constant(handleIndex);
  }
  if (lend.counter != nullptr)
    lend.slot = Slot::Current;
  if (shares)
    state.alone.erase(root);
  for (const auto &[held, holders] : state.heldBy)
    if (holders.contains(root))
      state.alone.erase(held);
  const auto have = llvm::find_if(state.lends, [&](const Lend &each) {
    return each.by == &call && each.object == root && each.key.empty() &&
           each.slot == lend.slot;
  });
  lend.again = have != state.lends.end();
  if (have != state.lends.end())
    *have = lend;
  else
    state.lends.push_back(lend);
  // (Of a struct with a lock, what its pointers to 'const' lead to: amendment
  // 28.)
  lendParts(state, lend, argument, spawn.argument);
}

//===----------------------------------------------------------------------===//
// What a lent struct points to
//===----------------------------------------------------------------------===//

/// A key without the indexes of elements.
static std::string pathOf(llvm::StringRef key) {
  std::string path;
  unsigned depth = 0;
  for (const char each : key) {
    depth += each == '[' ? 1 : 0;
    if (depth == 0)
      path += each;
    depth -= each == ']' ? 1 : 0;
  }
  return path;
}

/// The place `inner` is `outer`, or a part of it.
static bool within(llvm::StringRef inner, llvm::StringRef outer) {
  return inner.consume_front(outer) &&
         (inner.empty() || !llvm::isAlnum(inner.front()));
}

static bool related(llvm::StringRef a, llvm::StringRef b) {
  return within(a, b) || within(b, a);
}

/// Whether `value` is in, or was read from, a struct that has a lock.
bool Threads::readsGuarded(const clang::Expr *value) const {
  for (;;) {
    value = strip(value);
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(value)) {
      const auto *field =
          llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
      if (field != nullptr && kinds.lockOf(*field->getParent()) != nullptr)
        return true;
      value = member->getBase();
    } else if (const auto *element =
                   llvm::dyn_cast<clang::ArraySubscriptExpr>(value)) {
      value = element->getBase();
    } else if (const auto *unary =
                   llvm::dyn_cast<clang::UnaryOperator>(value)) {
      value = unary->getSubExpr();
    } else if (const auto *binary =
                   llvm::dyn_cast<clang::BinaryOperator>(value);
               binary != nullptr && binary->isAdditiveOp()) {
      value = binary->getLHS()->getType()->isPointerType() ? binary->getLHS()
                                                           : binary->getRHS();
    } else {
      return false;
    }
  }
}

/// The pointers that `value`, of the type `type`, puts in the place `from`.
void Threads::addLinks(std::vector<Link> &into, const clang::VarDecl &holder,
                       const std::string &from, clang::QualType type,
                       const clang::FieldDecl *member,
                       const clang::Expr *value) const {
  value = strip(value);
  if (const auto *choice =
          llvm::dyn_cast<clang::AbstractConditionalOperator>(value)) {
    addLinks(into, holder, from, type, member, choice->getTrueExpr());
    addLinks(into, holder, from, type, member, choice->getFalseExpr());
    return;
  }
  if (const auto *literal = llvm::dyn_cast<clang::CompoundLiteralExpr>(value)) {
    addLinks(into, holder, from, type, member, literal->getInitializer());
    return;
  }
  if (const clang::ArrayType *array = ast.getAsArrayType(type)) {
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(value))
      for (const clang::Expr *each : list->inits())
        addLinks(into, holder, from, array->getElementType(), member, each);
    return;
  }
  if (const clang::RecordDecl *record = definitionOf(type)) {
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(value)) {
      if (list->isSyntacticForm() && list->getSemanticForm() != nullptr)
        list = list->getSemanticForm();
      if (record->isUnion())
        return;
      unsigned at = 0;
      for (const clang::FieldDecl *field : record->fields())
        if (!field->isUnnamedBitField() && at < list->getNumInits())
          addLinks(into, holder, from + "." + keyOf(field), field->getType(),
                   field, list->getInit(at++));
      return;
    }
    // (A copy: each of its pointers leads where the other's does.)
    Name other;
    other.anyElement = true;
    const bool named = place(value, other) && other.root != nullptr;
    const std::string source = named ? pathOf(other.key) : std::string();
    for (const clang::FieldDecl *field : record->fields())
      if (field->getType()->isPointerType() &&
          !field->getType()->isFunctionPointerType())
        into.push_back(
            {.holder = &holder,
             .from = from + "." + keyOf(field) + "*",
             .root = other.root,
             .to = named ? source + "." + keyOf(field) + "*" : std::string(),
             .member = field,
             .writes = !field->getType()->getPointeeType().isConstQualified(),
             .owner = saysOwner(field->getType(), ast),
             .guarded =
                 readsGuarded(value) || kinds.lockOf(*record) != nullptr});
    return;
  }
  if (!type->isPointerType() || type->isFunctionPointerType() ||
      isNull(value, ast) || llvm::isa<clang::StringLiteral>(value) ||
      llvm::isa<clang::ImplicitValueInitExpr>(value))
    return;
  Link link{.holder = &holder,
            .from = from + "*",
            .root = nullptr,
            .to = {},
            .member = member,
            .writes = !type->getPointeeType().isConstQualified(),
            .owner = saysOwner(type, ast),
            .guarded = readsGuarded(value)};
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(value)) {
    bool found = false;
    for (unsigned i = 0; i < call->getNumArgs(); ++i)
      if (call->getArg(i)->getType()->isPointerType() &&
          resultPointsInto(*call, i))
        if (const auto object = pointeeName(call->getArg(i), true);
            object && object->root != nullptr) {
          link.root = object->root;
          link.to = pathOf(object->key);
          into.push_back(link);
          found = true;
        }
    if (!found)
      into.push_back(link);
    return;
  }
  if (const auto object = pointeeName(value, true);
      object && object->root != nullptr) {
    link.root = object->root;
    link.to = pathOf(object->key);
  }
  into.push_back(link);
}

/// Every pointer that the function puts in a local, or in what one leads to.
const std::vector<Link> &Threads::linksOf() {
  if (links)
    return *links;
  links.emplace();
  llvm::SmallVector<const clang::Stmt *, 32> left = {function.getBody()};
  while (!left.empty()) {
    const clang::Stmt *statement = left.pop_back_val();
    if (statement == nullptr)
      continue;
    if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(statement)) {
      for (const clang::Decl *each : declared->decls())
        if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(each)) {
          blockOf[variable] = parents->getParent(declared);
          if (variable->hasInit())
            addLinks(*links, *variable, keyOf(variable), variable->getType(),
                     nullptr, variable->getInit());
        }
    } else if (const auto *assign =
                   llvm::dyn_cast<clang::BinaryOperator>(statement);
               assign != nullptr && assign->getOpcode() == clang::BO_Assign) {
      const clang::Expr *place = strip(assign->getLHS());
      const auto *member = llvm::dyn_cast<clang::MemberExpr>(place);
      Name to;
      to.anyElement = true;
      if (this->place(place, to) && to.root != nullptr)
        addLinks(*links, *to.root, pathOf(to.key), place->getType(),
                 member == nullptr ? nullptr
                                   : llvm::dyn_cast<clang::FieldDecl>(
                                         member->getMemberDecl()),
                 assign->getRHS());
    }
    llvm::append_range(left, statement->children());
  }
  return *links;
}

/// Amendment 31: what `link` leads to is only read, and what that leads to is
/// too: it is a pointer to `const`, whose type says so.
bool Threads::readsBeyond(const Link &link) {
  if (link.deep || link.writes)
    return link.deep;
  const clang::QualType type =
      link.member == nullptr ? link.holder->getType() : link.member->getType();
  return type->isPointerType() && type->getPointeeType().isConstQualified() &&
         (kinds.frozen(type->getPointeeType()) ||
          kinds.readable(type->getPointeeType()));
}

/// What the pointers in the place `from` lead to, at any distance.
std::vector<Link> Threads::leadsTo(const std::string &from) {
  std::vector<Link> found;
  const auto add = [&](const std::string &path, const Link *by) {
    for (const Link &link : linksOf()) {
      if (link.to.empty() || !within(link.from, path) || link.to == path ||
          llvm::any_of(found,
                       [&](const Link &each) { return each.to == link.to; }))
        continue;
      Link next = link;
      // (The same memory by another name.)
      if (by != nullptr && link.from == path) {
        next.member = by->member;
        next.writes = by->writes;
        next.owner = by->owner;
        next.deep = by->deep;
      } else if (by != nullptr && readsBeyond(*by)) {
        next.writes = false;
        next.deep = true;
      }
      found.push_back(std::move(next));
    }
  };
  add(from, nullptr);
  for (std::size_t i = 0; i < found.size() && found.size() < 64; ++i) {
    // (A copy: `add` may move the vector.)
    // NOLINTNEXTLINE(performance-unnecessary-copy-initialization)
    const Link by = found[i];
    add(by.to, &by);
  }
  return found;
}

/// The names in the function that lead to the memory at `key`, or into it.
std::vector<Threads::Alias> Threads::aliasesOf(const std::string &key) {
  std::vector<Alias> found = {{.root = nullptr, .path = key}};
  for (std::size_t i = 0; i < found.size() && found.size() < 64; ++i) {
    const std::string path = found[i].path;
    const bool reads = found[i].reads;
    for (const Link &link : linksOf()) {
      if (link.to.empty() || !related(link.to, path))
        continue;
      std::string alias = link.from;
      if (llvm::StringRef rest = path; rest.consume_front(link.to))
        alias += rest.str();
      const bool onlyReads = reads || !link.writes;
      if (llvm::none_of(found, [&](const Alias &each) {
            return each.path == alias && each.reads == onlyReads;
          }))
        found.push_back({.root = link.holder,
                         .path = std::move(alias),
                         .reads = onlyReads});
    }
  }
  return found;
}

/// The bound that `field` declares, as the program compares it.
std::optional<SafeUnit::LentPart>
Threads::partIn(const clang::FieldDecl &field) const {
  const clang::QualType type = field.getType();
  const clang::RecordDecl *record = field.getParent();
  if (!type->isPointerType() || type->isFunctionPointerType() ||
      saysOwner(type, ast) || record->isUnion())
    return std::nullopt;
  const clang::ASTRecordLayout &layout = ast.getASTRecordLayout(record);
  const auto offsetOf = [&](const clang::FieldDecl &each) {
    return layout.getFieldOffset(each.getFieldIndex()) / 8;
  };
  const clang::QualType pointee = type->getPointeeType();
  SafeUnit::LentPart part;
  part.name = field.getName().str();
  part.offset = offsetOf(field);
  part.writes = !pointee.isConstQualified();
  part.constant = 1;
  part.elementSize = pointee->isIncompleteType() || pointee->isFunctionType()
                         ? 0
                         : static_cast<std::uint64_t>(
                               ast.getTypeSizeInChars(pointee).getQuantity());
  bool declared = false;
  for (const TypeAnnotation &annotation : annotationsOf(type, ast)) {
    const llvm::StringRef name = annotation.name;
    const bool sized =
        name == SizedByAnnotation || name == SizedByOrNullAnnotation;
    const bool ended = name == EndedByAnnotation;
    if (!sized && !ended && name != CountedByAnnotation &&
        name != CountedByOrNullAnnotation)
      continue;
    declared = true;
    if (sized || ended)
      part.elementSize = 1;
    if (!llvm::StringRef(annotation.argument).getAsInteger(0, part.constant))
      continue;
    const auto count =
        llvm::find_if(record->fields(), [&](const clang::FieldDecl *each) {
          return each->getName() == annotation.argument && !each->isBitField();
        });
    if (count == record->field_end())
      return std::nullopt;
    const clang::QualType counted = count->getType();
    if (ended ? !counted->isPointerType() : !counted->isIntegerType())
      return std::nullopt;
    part.countOffset = static_cast<std::int64_t>(offsetOf(**count));
    part.countWidth =
        static_cast<unsigned>(ast.getTypeSizeInChars(counted).getQuantity());
    part.countSigned = counted->isSignedIntegerType();
    part.ended = ended;
  }
  if (part.elementSize == 0 ||
      (!declared && facts.indexed.contains(field.getCanonicalDecl())))
    return std::nullopt;
  return part;
}

/// Every pointer that the function puts in `field` of `lent` leads to an
/// object that it knows: that is lent too.
bool Threads::isLentToo(const clang::VarDecl &lent,
                        const clang::FieldDecl &field) {
  bool some = false;
  for (const Link &link : linksOf()) {
    if (link.holder != &lent || link.member == nullptr ||
        link.member->getCanonicalDecl() != field.getCanonicalDecl())
      continue;
    // (Another thread may take the lock, and change what it guards.)
    if (link.to.empty() || link.root == &lent || link.guarded)
      return false;
    // (Any function may name a global of the file.)
    if (!isLocal(link.root) &&
        !(link.root->isStaticLocal() && (mine || function.isMain())))
      return false;
    some = true;
  }
  return some;
}

/// §5: what the lent struct points to, as the function filled it, is lent too:
/// each member's memory for as far as it says, to read or to change.
void Threads::lendParts(State &state, const Lend &whole,
                        const clang::Expr *argument, unsigned index) {
  const clang::VarDecl &holder = *whole.object;
  std::string from = keyOf(&holder);
  if (holder.getType()->isPointerType())
    from += '*';
  const clang::RecordDecl *record =
      definitionOf(argument->getType()->isPointerType()
                       ? argument->getType()->getPointeeType()
                       : ast.getBaseElementType(argument->getType()));
  const std::vector<Link> targets = leadsTo(from);
  std::vector<Lend> made;
  for (const Link &target : targets) {
    if (target.root == &holder)
      continue;
    clang::QualType type = target.member == nullptr ? target.root->getType()
                                                    : target.member->getType();
    type = type->isPointerType() ? type->getPointeeType()
                                 : ast.getBaseElementType(type);
    if (kinds.shareable(type))
      continue;
    const std::optional<SafeUnit::LentPart> part =
        target.member != nullptr && target.member->getParent() == record
            ? partIn(*target.member)
            : std::nullopt;
    Lend lend = whole;
    lend.object = target.root;
    lend.holder = &holder;
    lend.key = target.to;
    lend.alone = false;
    lend.returns = false;
    lend.read = !target.writes;
    lend.bounded = part.has_value();
    lend.owner = target.owner;
    lend.hidden = kinds.hidden(type);
    for (const Lend &other : state.lends) {
      if (other.key.empty() || (other.read && lend.read) ||
          (other.bounded && lend.bounded) ||
          other.elsewhere.contains(target.root) ||
          llvm::none_of(aliasesOf(other.key), [&](const auto &alias) {
            return related(alias.path, lend.key);
          }))
        continue;
      if (assumes(type, whole.by->getExprLoc()))
        return;
      const std::string name = target.root->getName().str();
      std::optional<Want> want;
      if (target.member != nullptr && !lend.bounded)
        if (const clang::Expr *indexed =
                facts.indexed.lookup(target.member->getCanonicalDecl())) {
          Want fix;
          fix.kind = Want::Kind::Bound;
          fix.declaration = target.member;
          fix.expression = indexed;
          want = std::move(fix);
        }
      const std::string member =
          target.member == nullptr ? "it" : target.member->getNameAsString();
      error(whole.by->getExprLoc(), rule::ThreadLent,
            "the thread is given '" + name + "' to " +
                (lend.read ? "read, and another may still change it"
                           : "change, and another may still use it"),
            other.by->getExprLoc(),
            "started here: join that thread before this; or give each its own "
            "part, and say how much that is: 'WEAVEC_COUNTED_BY(n)' on '" +
                member + "', where 'n' is another member",
            std::move(want));
      break;
    }
    made.push_back(std::move(lend));
  }
  for (Lend &lend : made) {
    // (`q = other;` before this)
    for (const auto &[pointer, value] : state.pointers)
      if (pointer != lend.object && !leadsThere(lend, *pointer, value))
        lend.elsewhere.insert(pointer);
    const auto have = llvm::find_if(state.lends, [&](const Lend &each) {
      return each.by == lend.by && each.object == lend.object &&
             each.key == lend.key && each.slot == lend.slot;
    });
    if (have != state.lends.end())
      *have = std::move(lend);
    else
      state.lends.push_back(std::move(lend));
  }
  if (record != nullptr && !made.empty())
    compareParts(*whole.by, index, *record, /*starts=*/true);
}

/// The program compares the parts that argument `index` of `call`, a pointer
/// to a `record`, says it has with those of the threads that run.
void Threads::compareParts(const clang::CallExpr &call, unsigned index,
                           const clang::RecordDecl &record, bool starts) {

  if (!emit || unit == nullptr)
    return;
  SafeUnit::LentParts parts;
  parts.starts = starts;
  for (const clang::FieldDecl *field : record.fields())
    if (field->getType()->isPointerType() &&
        !kinds.shareable(field->getType()->getPointeeType()))
      if (std::optional<SafeUnit::LentPart> part = partIn(*field))
        parts.parts.push_back(std::move(*part));

  if (!parts.parts.empty() &&
      llvm::none_of(unit->lent, [&](const SafeUnit::Lent &each) {
        return each.call == &call && each.index == index;
      }))
    unit->lent.push_back({.call = &call, .index = index, .parts = parts});
}

/// What the function does, where it names something that leads to the memory at
/// `path`, with that memory.
Touch Threads::touch(const clang::DeclRefExpr &reference,
                     const std::string &path) const {
  const clang::Expr *at = &reference;
  // (A pointer into something, or the place itself.)
  bool pointer = false;
  const auto name = [&]() -> std::string {
    Name found;
    found.anyElement = true;
    if (pointer ? pointee(at, found) : place(at->IgnoreParens(), found))
      return pathOf(found.key);
    return path;
  };
  for (unsigned step = 0; step < 64; ++step) {
    const clang::Stmt *parent = parents->getParent(at);
    if (parent == nullptr)
      return Touch::No;
    if (const auto *paren = llvm::dyn_cast<clang::ParenExpr>(parent)) {
      at = paren;
      continue;
    }
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(parent)) {
      const bool toPointer = cast->getType()->isPointerType();
      if (!pointer && cast->getCastKind() != clang::CK_ArrayToPointerDecay &&
          (within(name(), path) || !toPointer))
        return within(name(), path) &&
                       cast->getCastKind() == clang::CK_LValueToRValue
                   ? Touch::Reads
                   : Touch::No;
      if (!toPointer)
        return Touch::No;
      pointer = true;
      at = cast;
      continue;
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(parent)) {
      pointer = false;
      at = member;
      continue;
    }
    if (const auto *element =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(parent)) {
      if (element->getBase() != at)
        return Touch::No;
      pointer = false;
      at = element;
      continue;
    }
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(parent)) {
      if (unary->isIncrementDecrementOp())
        return within(name(), path) ? Touch::Changes : Touch::No;
      if (unary->getOpcode() == clang::UO_AddrOf)
        pointer = true;
      else if (unary->getOpcode() == clang::UO_Deref)
        pointer = false;
      else
        return Touch::No;
      at = unary;
      continue;
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(parent)) {
      if (binary->isAssignmentOp())
        return binary->getLHS() == at && !pointer && within(name(), path)
                   ? Touch::Changes
                   : Touch::No;
      if (!pointer || !binary->getType()->isPointerType())
        return Touch::No;
      at = binary;
      continue;
    }
    if (const auto *choice =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(parent)) {
      if (choice->getCond() == at)
        return Touch::No;
      at = choice;
      continue;
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(parent)) {
      const auto given = llvm::find(call->arguments(), at);
      if (!pointer || given == call->arg_end() || !related(name(), path))
        return Touch::No;
      const auto index =
          static_cast<unsigned>(std::distance(call->arg_begin(), given));
      const core::LibraryMatch row = rowOf(*call);
      if (row.entry != nullptr) {
        if (row.entry->spawn || row.entry->thread)
          return Touch::No;
        const int which = row.rowArgument(index);
        const core::LibraryParam *param =
            which < 0 ? nullptr
                      : row.entry->param(static_cast<unsigned>(which));
        return param != nullptr &&
                       param->access == core::LibraryParam::Access::Read &&
                       param->effect == core::LibraryParam::Effect::Borrow
                   ? Touch::Reads
                   : Touch::Changes;
      }
      if (!within(name(), path))
        return Touch::Passed;
      return at->getType()->getPointeeType().isConstQualified()
                 ? Touch::Reads
                 : Touch::Changes;
    }
    return Touch::No;
  }
  return Touch::Changes;
}

/// `reference` names something that leads to what a thread was lent by way of a
/// member of a struct.
void Threads::touched(const State &state, const clang::DeclRefExpr &reference,
                      const clang::VarDecl &variable) {
  for (const Lend &lend : state.lends) {
    if (lend.key.empty() || lend.elsewhere.contains(&variable))
      continue;
    // (`parts[i].out[k]`, after the thread of `parts[i]` was joined: that is
    // apart from the others', as it was found where they started.)
    // One that was not lent yet has its own block; or the program compares it
    // when it is.
    if (lend.holder == &variable) {
      Lend element = lend;
      element.element = lend.element && (lend.owner || !lend.bounded);
      if (isElsewhere(element, *around(&reference)))
        continue;
    }
    for (const auto &[root, path, reads] : aliasesOf(lend.key)) {
      if ((root == nullptr ? lend.object : root) != &variable)
        continue;
      const Touch how = touch(reference, path);
      // (A function that is given a struct with a pointer to `const` reads.)
      if (how == Touch::No || (lend.read && (how == Touch::Reads ||
                                             (how == Touch::Passed && reads))))
        continue;
      if (how == Touch::Passed && passesPart(reference, lend))
        continue;
      if (lend.hidden != nullptr &&
          assumes(ast.getCanonicalTagType(lend.hidden), reference.getExprLoc()))
        return;
      const std::string name = lend.object->getName().str();
      std::string what = "'" + name;
      what += lend.read ? "' is changed" : "' is used";
      if (lend.object != &variable) {
        what += " by way of '";
        what += variable.getName();
        what += '\'';
      }
      what += lend.read ? " while a thread may still read it"
                        : " while a thread may still change it";
      error(reference.getExprLoc(), rule::ThreadLent, what,
            lend.by->getExprLoc(),
            lend.bounded
                ? "the thread that was started here is given a part of it: "
                  "join the thread before this, or pass this one's part to a "
                  "function in such a struct too"
                : "the thread that was started here is given a pointer to it: "
                  "join the thread before this, or give it a copy");
      return;
    }
  }
}

/// `sort(&right)`, while a thread sorts the left half: the program compares
/// them.
bool Threads::passesPart(const clang::DeclRefExpr &reference,
                         const Lend &lend) {
  const clang::Stmt *each = &reference;
  while (llvm::isa_and_nonnull<clang::Expr>(each) &&
         !llvm::isa<clang::CallExpr>(each))
    each = parents->getParent(each);
  const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(each);
  if (call == nullptr || !lend.bounded)
    return false;
  for (unsigned i = 0; i < call->getNumArgs(); ++i) {
    const clang::Expr *given = strip(call->getArg(i));
    const std::optional<Name> object = pointeeName(given, true);
    if (!given->getType()->isPointerType() || !object ||
        object->root != reference.getDecl())
      continue;
    const clang::RecordDecl *record =
        definitionOf(given->getType()->getPointeeType());
    if (record == nullptr)
      return false;
    // Each way there is a member that says how much of it.
    const std::string from = pathOf(object->key);
    const auto aliases = aliasesOf(lend.key);
    for (const Link &link : linksOf())
      if (!link.to.empty() && within(link.from, from) &&
          llvm::any_of(aliases,
                       [&](const auto &alias) {
                         return related(link.to, alias.path);
                       }) &&
          (link.member == nullptr || link.member->getParent() != record ||
           !partIn(*link.member)))
        return false;
    compareParts(*call, i, *record, /*starts=*/false);
    return true;
  }
  return false;
}

/// The pointer `variable` is given another value: what a thread was lent by way
/// of it is not where it leads now.
void Threads::leadsElsewhere(State &state, const clang::VarDecl &variable,
                             const clang::Expr *value) {
  if (!variable.getType()->isPointerType())
    return;
  if (value != nullptr)
    state.pointers[&variable] = value;
  else
    state.pointers.erase(&variable);
  for (Lend &lend : state.lends) {
    if (lend.key.empty())
      continue;
    if (value != nullptr && leadsThere(lend, variable, value))
      lend.elsewhere.erase(&variable);
    else
      lend.elsewhere.insert(&variable);
  }
}

/// Whether `variable`, which is given `value`, leads to what was lent.
bool Threads::leadsThere(const Lend &lend, const clang::VarDecl &variable,
                         const clang::Expr *value) {
  std::vector<Link> there;
  addLinks(there, variable, keyOf(&variable), variable.getType(), nullptr,
           value);
  const auto aliases = aliasesOf(lend.key);
  return llvm::any_of(there, [&](const Link &link) {
    // (`p = p + 1`)
    if (link.root == &variable)
      return !lend.elsewhere.contains(&variable);
    return !link.to.empty() && llvm::any_of(aliases, [&](const auto &alias) {
      return related(alias.path, link.to);
    });
  });
}

/// `unlink(t, e)`, where `e` must be one of those in `t`.
void Threads::oneOf(const State &state, const clang::CallExpr &call,
                    unsigned index, unsigned table,
                    const clang::ParmVarDecl *parameter) {
  const clang::Expr *given = call.getArg(index);
  const clang::Expr *whole = call.getArg(table);
  const std::optional<Name> object = pointeeName(whole);
  if (object && isAlone(state, *object))
    return;
  if (const std::optional<Behind> behind = leads(state, given);
      behind && isWithin(state, whole, behind->key))
    return;
  error(given->getExprLoc(), rule::ThreadShare,
        "nothing says that '" + text(given) + "' is one of those in '" +
            text(whole) + "', which the call takes it for",
        parameter == nullptr ? clang::SourceLocation()
                             : parameter->getLocation(),
        "give it one that was found in '" + text(whole) +
            "' while its lock is held, or one that this function has for "
            "itself",
        keptWant(rootVariable(given)));
}

void Threads::call(State &state, const clang::CallExpr &call) {
  const core::LibraryMatch row = rowOf(call);
  if (row.entry != nullptr && row.entry->thread) {
    lockCall(state, call, *row.entry->thread);
    return;
  }
  if (row.entry != nullptr && row.entry->spawn) {
    start(state, call, *row.entry->spawn);
    return;
  }
  const clang::FunctionDecl *callee = call.getDirectCallee();
  if (row.entry != nullptr) {
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      const clang::Expr *given = strip(call.getArg(i));
      const int at = row.rowArgument(i);
      const core::LibraryParam *param =
          at < 0 ? nullptr : row.entry->param(static_cast<unsigned>(at));
      if (param == nullptr || !given->getType()->isPointerType())
        continue;
      if (param->effect == core::LibraryParam::Effect::Release)
        gone(state, given);
      if (param->effect == core::LibraryParam::Effect::Release ||
          param->effect == core::LibraryParam::Effect::Realloc)
        released(state, given, call);
      else if (param->access != core::LibraryParam::Access::None)
        if (const clang::FieldDecl *lock =
                kinds.lockOf(given->getType()->getPointeeType())) {
          const std::optional<Name> object = pointeeName(given);
          if (object && !isAlone(state, *object))
            error(given->getExprLoc(), rule::LockHeld,
                  "'" + callee->getName().str() + "' is given the whole of '" +
                      text(given) +
                      "', with its lock, and another thread may have it",
                  {},
                  "do it before a thread is given the object, or use its "
                  "members while '" +
                      lock->getName().str() + "' is held");
        }
    }
    return;
  }
  const auto *prototype = call.getCallee()->getType()->isPointerType()
                              ? call.getCallee()
                                    ->getType()
                                    ->getPointeeType()
                                    ->getAs<clang::FunctionProtoType>()
                              : nullptr;
  std::vector<clang::QualType> types;
  if (callee != nullptr)
    types = parameterTypes(*callee);
  else if (prototype != nullptr)
    types = prototype->getParamTypes().vec();
  llvm::SmallVector<const clang::VarDecl *, 1> over;
  for (unsigned i = 0; i < call.getNumArgs(); ++i) {
    const clang::ParmVarDecl *parameter =
        callee != nullptr && i < callee->getNumParams()
            ? callee->getParamDecl(i)
            : nullptr;
    clang::QualType type;
    if (parameter != nullptr)
      type = parameter->getType();
    else if (prototype != nullptr && i < prototype->getNumParams())
      type = prototype->getParamType(i);
    if (type.isNull() || !type->isPointerType())
      continue;
    const clang::Expr *given = call.getArg(i);
    const std::vector<TypeAnnotation> says = annotationsOf(type, ast);
    const std::optional<Name> object = pointeeName(given);
    // (The function may keep what is in it, unless it is borrowed there.)
    if (object && llvm::any_of(state.heldBy, [&](const auto &each) {
          return each.second.contains(object->root) &&
                 !onlyBorrows(object->root->getType());
        }))
      forgo(state, *object->root);
    const clang::FieldDecl *lock = kinds.lockOf(type->getPointeeType());
    const clang::ParmVarDecl *body = parameter;
    if (callee != nullptr && callee->getDefinition() != nullptr &&
        i < callee->getDefinition()->getNumParams())
      body = callee->getDefinition()->getParamDecl(i);
    // (The function joins the threads that have the object too.)
    const bool ends = body != nullptr && facts.joins.contains(body) && object &&
                      object->owned && state.own.contains(object->root);
    if (ends)
      over.push_back(object->root);
    if (kinds.guards(type->getPointeeType()) && !isNull(given, ast)) {
      bool alone = (object && isAlone(state, *object)) || ends;
      const auto held = object && lock != nullptr
                            ? state.held.find(holdKey(*object, *lock))
                            : state.held.end();
      const bool holds = held != state.held.end() && !held->second.asked;
      if (parameter != nullptr && callee->hasBody()) {
        ThreadFacts::Given &each = facts.given[body];
        const clang::CallExpr *&without = alone ? each.alone : each.neither;
        (holds ? each.held : without) = &call;
      }
      const std::string called =
          callee == nullptr
              ? "the call"
              : (llvm::Twine("'") + callee->getName() + "'").str();
      if (holds && held->second.shared &&
          !type->getPointeeType().isConstQualified()) {
        const clang::FunctionDecl *definition =
            callee == nullptr ? nullptr : callee->getDefinition();
        if (definition == nullptr ||
            facts.writes.contains(definition->getParamDecl(i)))
          error(given->getExprLoc(), rule::LockHeld,
                (llvm::Twine("'") + held->second.text +
                 "' is held to read, and " + called +
                 " may change what it guards")
                    .str(),
                held->second.at,
                "take the lock to write here; or declare the parameter 'const'"
                ", if the function changes nothing");
      }
      const std::string name = text(given);
      if (hasAnnotation(says, LockedAnnotation) && lock != nullptr && !holds &&
          !alone)
        error(given->getExprLoc(), rule::LockHeld,
              (llvm::Twine(called) + " is called and the lock of '" + name +
               "' is not held here")
                  .str(),
              parameter == nullptr ? clang::SourceLocation()
                                   : parameter->getLocation(),
              "the parameter is 'WEAVEC_LOCKED': take '" +
                  lock->getName().str() + "' before the call");
      if (hasAnnotation(says, UnsharedAnnotation) && !alone && object &&
          object->root != nullptr && object->root->hasGlobalStorage()) {
        // (It makes the lock, or destroys it.)
        facts.fileMakes.insert(
            {function.getCanonicalDecl(), object->root->getCanonicalDecl()});
        alone = aloneWith(state, *object);
        if (alone)
          ask(given,
              (llvm::Twine(called) + " is called with '" + name + "'").str());
      }
      if (hasAnnotation(says, UnsharedAnnotation) && !alone) {
        const auto *own =
            object ? llvm::dyn_cast_or_null<clang::ParmVarDecl>(object->root)
                   : nullptr;
        std::optional<Want> want;
        if (object && partOf(*object, own) && !facts.releases.contains(own)) {
          Want fix;
          fix.kind = Want::Kind::Says;
          fix.declaration = own;
          fix.annotation = "WEAVEC_UNSHARED";
          fix.description = "it is passed on as such";
          want = std::move(fix);
        }
        error(given->getExprLoc(), rule::ThreadShare,
              (llvm::Twine(called) + " needs '" + name +
               "' for itself, and another thread may have it")
                  .str(),
              parameter == nullptr ? clang::SourceLocation()
                                   : parameter->getLocation(),
              "the parameter is 'WEAVEC_UNSHARED': call it before a thread is "
              "given the object, or after each was joined",
              std::move(want));
      }
    }
    if (hasAnnotation(says, OwnedAnnotation))
      if (const std::optional<Name> block = pointeeName(given);
          block && block->root != nullptr &&
          block->key == keyOf(block->root) + "*") {
        // (`push(p, j)`, while the lock is held.)
        if (const auto within = state.within.find(block->root);
            within != state.within.end() &&
            llvm::any_of(call.arguments(), [&](const clang::Expr *other) {
              return other != given &&
                     isWithin(state, other, within->second.key);
            }))
          state.within.erase(within);
        if (const auto *root = llvm::dyn_cast<clang::ParmVarDecl>(block->root))
          facts.releases.insert(root);
      }
    if (hasAnnotation(says, EscapesAnnotation) ||
        hasAnnotation(says, OwnedAnnotation)) {
      if (hasAnnotation(says, EscapesAnnotation) &&
          !hasAnnotation(says, OwnedAnnotation)) {
        if (const std::optional<unsigned> table = tableOf(types, i);
            table && *table < call.getNumArgs() && !isNull(strip(given), ast) &&
            !(object && isAlone(state, *object))) {
          oneOf(state, call, i, *table, parameter);
        } else if (const std::optional<Behind> behind = leads(state, given)) {
          // (Kept in the object that it is in.)
          const bool same =
              llvm::any_of(call.arguments(), [&](const clang::Expr *other) {
                return other != given && isWithin(state, other, behind->key);
              });
          if (!same)
            error(given->getExprLoc(), rule::Escape,
                  "'" + text(given) +
                      "' points into what a lock guards, and the call keeps it",
                  parameter == nullptr ? clang::SourceLocation()
                                       : parameter->getLocation(),
                  "copy what is needed; or take the object out of what the "
                  "lock guards and own it");
        }
      }
      // (`queue_init(&q)`, which keeps it in the object itself.)
      const clang::FunctionDecl *definition =
          callee == nullptr ? nullptr : callee->getDefinition();
      if (definition != nullptr && !definition->isWeak() &&
          i < definition->getNumParams())
        if (const auto known = facts.keeps.find(definition->getParamDecl(i));
            known != facts.keeps.end() && !known->second)
          continue;
      // (By whom it was kept before: only `lendTo` knows until when.)
      const auto loans = state.loans;
      const bool returns =
          object && (isAlone(state, *object) ||
                     llvm::any_of(loans, [&](const auto &loan) {
                       return loan.first.first == object->root &&
                              loan.second.returns;
                     }));
      keep(state, given);
      if (!hasAnnotation(says, OwnedAnnotation))
        lendTo(state, call, given, type, returns ? &loans : nullptr);
    }
  }
  for (const clang::VarDecl *each : over)
    if (state.own.erase(each) != 0)
      state.alone.insert(each);
  // (`pool_free(p)`: its threads were joined.)
  if (!state.loans.empty())
    for (unsigned i = 0; i < call.getNumArgs() && i < types.size(); ++i)
      if (const std::vector<TypeAnnotation> says = annotationsOf(types[i], ast);
          hasAnnotation(says, OwnedAnnotation) &&
          !hasAnnotation(says, EscapesAnnotation))
        gone(state, call.getArg(i));
  if (callee != nullptr)
    called(state, call, *callee);
}

/// What a function of the file does with locks for its caller, and with the
/// caller's threads.
void Threads::called(State &state, const clang::CallExpr &call,
                     const clang::FunctionDecl &callee) {
  const clang::FunctionDecl *definition = callee.getDefinition();
  if (definition == nullptr)
    return;
  const clang::FunctionDecl *first = definition->getCanonicalDecl();
  if (emit && report == nullptr && first != function.getCanonicalDecl()) {
    ThreadFacts::Entry entry;
    entry.alone = aloneFor(state, nullptr);
    for (const auto &[key, hold] : state.held)
      if (hold.file != nullptr && !hold.asked && !hold.shared)
        entry.held.insert(hold.file);
    facts.calledWith[first].push_back(std::move(entry));
  }
  const unsigned count =
      std::min(call.getNumArgs(), definition->getNumParams());
  for (unsigned i = 0; i < count; ++i)
    if (facts.joins.contains(definition->getParamDecl(i)))
      if (const std::optional<Name> handles = pointeeName(call.getArg(i)))
        over(state, handles->key);
  const auto leaves = facts.left.find(first);
  if (leaves == facts.left.end())
    return;
  // The caller's name of a lock that the function calls `key`.
  struct Renamed {
    std::string key;
    std::string text;
    Name object;
    const clang::VarDecl *file = nullptr;
  };
  const auto renamed = [&](llvm::StringRef key,
                           llvm::StringRef text) -> std::optional<Renamed> {
    for (unsigned i = 0; i < count; ++i) {
      const clang::ParmVarDecl *parameter = definition->getParamDecl(i);
      llvm::StringRef rest = key;
      if (!rest.consume_front(keyOf(parameter) + "*"))
        continue;
      const std::optional<Name> object = pointeeName(call.getArg(i));
      if (!object)
        return std::nullopt;
      text.consume_front("*");
      text.consume_front(parameter->getName());
      std::string named = this->text(call.getArg(i));
      if (const auto *address =
              llvm::dyn_cast<clang::UnaryOperator>(strip(call.getArg(i)));
          address != nullptr && address->getOpcode() == clang::UO_AddrOf) {
        named = this->text(address->getSubExpr());
        if (text.consume_front("->"))
          named += '.';
      }
      return Renamed{.key = object->key + rest.str(),
                     .text = named + text.str(),
                     .object = *object,
                     .file =
                         rest.empty() ? fileObject(call.getArg(i)) : nullptr};
    }
    return Renamed{
        .key = key.str(), .text = text.str(), .object = {}, .file = nullptr};
  };
  const std::string name = callee.getName().str();
  const auto matters = [&](const Renamed &lock) {
    return lock.file == nullptr || facts.guarding.contains(lock.file);
  };
  for (const auto &[key, given] : leaves->second.relocks)
    if (const auto lock = renamed(key, given.text)) {
      const auto held = state.held.find(lock->key);
      if (report == nullptr && held != state.held.end() &&
          (held->second.given || held->second.inferred))
        facts.leaves[function.getCanonicalDecl()].relocks.emplace(
            lock->key,
            holdNamed(lock->text,
                      lock->file != nullptr ? lock->file : given.file));
      giveBack(state, lock->key, call);
    }
  for (const auto &[key, given] : leaves->second.gives)
    if (auto lock = renamed(key, given.text)) {
      if (given.file != nullptr)
        lock->file = given.file;
      const auto held = state.held.find(lock->key);
      if (held == state.held.end() || held->second.inferred) {
        if (leavesToCaller(lock->key, lock->file)) {
          if (report == nullptr)
            facts.leaves[function.getCanonicalDecl()].gives.emplace(
                lock->key, holdNamed(lock->text, lock->file));
        } else if (matters(*lock)) {
          error(call.getExprLoc(), rule::LockHeld,
                "'" + name + "' gives back '" + lock->text +
                    "', which is not held here",
                {}, "it was not taken on every path to this call");
        }
      }
      if (held != state.held.end())
        state.held.erase(held);
      giveBack(state, lock->key, call);
    }
  for (const auto &[key, taken] : leaves->second.takes)
    if (auto lock = renamed(key, taken.text)) {
      if (taken.file != nullptr)
        lock->file = taken.file;
      Hold hold;
      hold.text = lock->text;
      hold.at = call.getExprLoc();
      hold.by = &call;
      hold.mentions = lock->object.mentions;
      hold.shared = taken.shared;
      hold.file = lock->file;
      const auto [at, added] = state.held.try_emplace(lock->key, hold);
      if (!added && !at->second.asked && matters(*lock))
        error(call.getExprLoc(), rule::LockHeld,
              "'" + name + "' takes '" + lock->text +
                  "', which is held already",
              at->second.at,
              "taken here; a second time waits for itself for ever");
      at->second = std::move(hold);
    }
}

//===----------------------------------------------------------------------===//
// Statements
//===----------------------------------------------------------------------===//

void Threads::transfer(State &state, const clang::Stmt *statement) {
  step(state, statement);
  llvm::SmallVector<const clang::VarDecl *, 2> joinedHolders;
  for (const auto &[names, loan] : state.loans)
    if (loan.shared && state.alone.contains(names.second))
      joinedHolders.push_back(names.second);
  for (const clang::VarDecl *holder : joinedHolders)
    giveBackLoans(state, holder);
}

void Threads::step(State &state, const clang::Stmt *statement) {
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(statement)) {
    use(state, *member);
  } else if (const auto *reference =
                 llvm::dyn_cast<clang::DeclRefExpr>(statement)) {
    named(state, *reference);
  } else if (const auto *cast =
                 llvm::dyn_cast<clang::ImplicitCastExpr>(statement)) {
    if (cast->getCastKind() == clang::CK_LValueToRValue &&
        cast->getType()->isRecordType() && !cast->getSubExpr()->isPRValue())
      useWhole(state, cast->getSubExpr(), cast->getExprLoc(),
               /*changes=*/false);
  } else if (const auto *called = llvm::dyn_cast<clang::CallExpr>(statement)) {
    call(state, *called);
  } else if (const auto *list =
                 llvm::dyn_cast<clang::InitListExpr>(statement)) {
    for (const clang::Expr *each : list->inits())
      if (each->getType()->isPointerType())
        keep(state, each);
  } else if (const auto *declared =
                 llvm::dyn_cast<clang::DeclStmt>(statement)) {
    for (const clang::Decl *each : declared->decls()) {
      const auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
      if (variable == nullptr || !variable->hasLocalStorage())
        continue;
      assigned(state, *variable, variable->getInit());
      if (!variable->getType()->isPointerType())
        state.alone.insert(variable);
    }
  } else if (const auto *binary =
                 llvm::dyn_cast<clang::BinaryOperator>(statement)) {
    if (!binary->isAssignmentOp())
      return;
    behindShared(state, binary->getLHS());
    if (binary->getType()->isRecordType())
      useWhole(state, binary->getLHS(), binary->getExprLoc(), /*changes=*/true);
    const clang::VarDecl *variable = variableOf(binary->getLHS());
    if (const GlobalFacts *global = globalOf(variable);
        global != nullptr && global->how == GlobalFacts::How::Locked) {
      changed(state, *variable, /*stepped=*/false);
      stored(state, *binary);
    } else if (variable != nullptr) {
      if (binary->getOpcode() != clang::BO_Assign)
        changed(state, *variable, /*stepped=*/true);
      else if (variable->getType()->isPointerType() ||
               variable->getType()->isIntegerType())
        assigned(state, *variable, binary->getRHS());
      if (!isLocal(variable) && variable->getType()->isPointerType())
        keep(state, binary->getRHS());
    } else {
      stored(state, *binary);
    }
  } else if (const auto *unary =
                 llvm::dyn_cast<clang::UnaryOperator>(statement)) {
    if (unary->getOpcode() == clang::UO_AddrOf)
      lockAddress(*unary);
    if (unary->isIncrementDecrementOp()) {
      behindShared(state, unary->getSubExpr());
      if (const clang::VarDecl *variable = variableOf(unary->getSubExpr()))
        changed(state, *variable, /*stepped=*/unary->isIncrementOp());
    }
  } else if (const auto *returned =
                 llvm::dyn_cast<clang::ReturnStmt>(statement)) {
    leave(state, returned->getReturnLoc());
  }
}

/// A local's scope ends.
void Threads::ended(State &state, const clang::VarDecl &variable,
                    const clang::Stmt *scope) {
  const clang::SourceLocation at =
      scope == nullptr ? variable.getLocation() : scope->getEndLoc();
  const bool pointer = variable.getType()->isPointerType();
  for (const Lend &lend : state.lends)
    if (lend.object == &variable && !pointer && !loosened(variable) &&
        // (The struct that leads there ends too.)
        (lend.key.empty() ||
         blockOf.lookup(lend.holder) != blockOf.lookup(&variable))) {
      error(at, rule::ThreadLent,
            "'" + variable.getName().str() +
                "' ends here, and a thread may still use it",
            lend.by->getExprLoc(),
            "the thread was started with it here: join it before this");
      break;
    }
  llvm::erase_if(state.lends, [&](const Lend &lend) {
    return lend.object == &variable && !pointer;
  });
  changed(state, variable, /*stepped=*/false);
}

/// The block that `pointer` points to is gone, and its threads with it.
void Threads::gone(State &state, const clang::Expr *pointer) const {
  if (const std::optional<Name> object = pointeeName(pointer);
      object && object->root != nullptr &&
      object->key == keyOf(object->root) + "*")
    giveBackLoans(state, object->root);
}

/// The block that `pointer` points to is released.
void Threads::released(State &state, const clang::Expr *pointer,
                       const clang::CallExpr &call) {
  const std::optional<Name> object = pointeeName(pointer);
  if (!object || object->root == nullptr)
    return;
  if (object->key == keyOf(object->root) + "*") {
    state.within.erase(object->root);
    if (const auto *parameter =
            llvm::dyn_cast<clang::ParmVarDecl>(object->root))
      facts.releases.insert(parameter);
    for (const Lend &lend : state.lends)
      if (lend.object == object->root && !lend.alone && lend.key.empty()) {
        error(call.getExprLoc(), rule::ThreadLent,
              "'" + text(pointer) +
                  "' is released while a thread may still use it",
              lend.by->getExprLoc(),
              "the thread was started with it here: join it before this");
        return;
      }
  }
  if (object->owned && state.own.contains(object->root) &&
      kinds.hasThreads(object->root->getType()->isPointerType()
                           ? object->root->getType()->getPointeeType()
                           : object->root->getType()))
    error(call.getExprLoc(), rule::ThreadLent,
          "'" + text(pointer) +
              "' is released, and the threads whose handles are in '" +
              object->root->getName().str() + "' may still use it",
          object->root->getLocation(),
          "join them first, on every path to this");
}

/// `e->count = n`, where `e` was found in what a lock guards that is held to
/// read.
void Threads::behindShared(const State &state, const clang::Expr *place) {
  Name name;
  if (!this->place(place, name) || name.root == nullptr || !name.behind)
    return;
  const auto behind = state.behind.find(name.root);
  if (behind == state.behind.end())
    return;
  const auto held = state.held.find(behind->second.key);
  if (held != state.held.end() && held->second.shared)
    error(place->getExprLoc(), rule::LockHeld,
          "'" + text(place) + "' is changed while '" + held->second.text +
              "' is held to read",
          held->second.at,
          "other threads read it at the same time; take the lock to write "
          "here");
}

/// The function returns.
void Threads::leave(State &state, clang::SourceLocation at) {
  keepsWithin(state, {});
  const auto known = facts.left.find(function.getCanonicalDecl());
  std::map<std::string, Hold> taken;
  for (const auto &[key, hold] : state.held)
    if (!hold.given && !hold.asked && !hold.inferred &&
        leavesToCaller(key, hold.file))
      taken.emplace(key, hold);
  if (emit && !exits)
    exits = std::move(taken);
  else if (emit)
    for (auto it = exits->begin(); it != exits->end();)
      it = taken.contains(it->first) ? std::next(it) : exits->erase(it);
  for (const auto &[key, hold] : state.held)
    if (!hold.given && !hold.asked && !hold.inferred && emit &&
        (hold.file == nullptr || facts.guarding.contains(hold.file)) &&
        (known == facts.left.end() || !known->second.takes.contains(key))) {
      error(at, rule::LockHeld, "returning while '" + hold.text + "' is held",
            hold.at, "taken here: give it back before each return");
      break;
    }
  for (const auto &[key, hold] : entry().held)
    if (!state.held.contains(key) && !hold.inferred)
      error(at, rule::LockHeld,
            "returning while '" + hold.text +
                "' is not held, which the caller goes on to hold",
            hold.at, "the parameter is 'WEAVEC_LOCKED': take the lock again");
  for (const Lend &lend : state.lends) {
    if (!lend.key.empty() || loosened(*lend.object))
      continue;
    const std::string name = lend.object->getName().str();
    error(at, rule::ThreadLent,
          "returning while a thread may still use '" + name + "'",
          lend.by->getExprLoc(),
          "the thread was started with it here: join it before each return");
    break;
  }
  state.lends.clear();
  for (auto it = state.held.begin(); it != state.held.end();)
    it = it->second.given ? std::next(it) : state.held.erase(it);
}

/// What the way that `condition` went says of the call whose result it tests.
void Threads::refine(State &state, const clang::Stmt *condition,
                     bool holds) const {
  const auto *tested = llvm::dyn_cast<clang::Expr>(condition);
  // Whether the result is zero there; unknown: neither.
  std::optional<bool> zero;
  while (tested != nullptr) {
    tested = strip(tested);
    const auto *negated = llvm::dyn_cast<clang::UnaryOperator>(tested);
    if (negated == nullptr || negated->getOpcode() != clang::UO_LNot)
      break;
    tested = negated->getSubExpr();
    holds = !holds;
  }
  if (tested == nullptr)
    return;
  zero = !holds;
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(tested);
      binary != nullptr && binary->isComparisonOp()) {
    const clang::Expr *left = binary->getLHS();
    const clang::Expr *right = binary->getRHS();
    if (constant(left))
      std::swap(left, right);
    const auto against = constant(right);
    if (!against)
      return;
    const clang::BinaryOperatorKind op = binary->getOpcode();
    zero.reset();
    if (op == clang::BO_EQ || op == clang::BO_NE) {
      const bool equal = holds == (op == clang::BO_EQ);
      if (*against == 0)
        zero = equal;
      else if (equal)
        zero = false;
    } else if (*against == 0 && holds &&
               (op == clang::BO_LT || op == clang::BO_GT)) {
      zero = false;
    }
    tested = strip(left);
  }
  if (!zero || tested == nullptr)
    return;
  // (`if (!p)`: `pool_new` made nothing, and kept nothing.)
  if (*zero)
    if (const clang::VarDecl *variable = variableOf(tested);
        variable != nullptr && variable->getType()->isPointerType())
      giveBackLoans(state, variable);
  if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(tested);
      assign != nullptr && assign->getOpcode() == clang::BO_Assign)
    tested = strip(assign->getRHS());
  const auto *call = llvm::dyn_cast<clang::CallExpr>(tested);
  if (call == nullptr)
    if (const clang::VarDecl *variable = variableOf(tested))
      if (const auto found = state.results.find(variable);
          found != state.results.end()) {
        call = found->second.call;
        zero = *zero != found->second.zero;
      }
  if (call == nullptr)
    return;
  for (auto it = state.held.begin(); it != state.held.end();) {
    if (it->second.by != call) {
      ++it;
      continue;
    }
    if (*zero) {
      it->second.asked = false;
      ++it;
    } else {
      it = state.held.erase(it);
    }
  }
  if (*zero)
    return;
  for (auto it = state.running.begin(); it != state.running.end();)
    it = it->second.by == call && !it->second.again ? state.running.erase(it)
                                                    : std::next(it);
  for (auto &[variable, by] : state.shared)
    if (by == call) {
      by = nullptr;
      if (state.own.erase(variable) != 0)
        state.alone.insert(variable);
    }
  unlend(state, [&](const Lend &lend) {
    // (The ones that an earlier turn of the loop started run.)
    return lend.by == call && lend.slot != Slot::Earlier && !lend.again;
  });
}

void checkThreads(clang::ASTContext &ast, const clang::FunctionDecl &function,
                  ThreadKinds &kinds, ThreadFacts &facts,
                  const RuleReport *report, FixPlanner *fixes, SafeUnit *unit) {
  Threads(ast, function, kinds, report, facts, fixes, unit).run();
}

} // namespace weavec::frontend

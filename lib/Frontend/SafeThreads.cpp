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

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ParentMap.h"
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

/// What the table says of a type that the C library names by a typedef.
static std::optional<llvm::StringRef>
libraryType(clang::QualType type, const clang::ASTContext &ast) {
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
    return pointee->isFunctionType() || shareable(pointee) ||
           (pointee.isConstQualified() && frozen(pointee));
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
  return mayLoosen(type) &&
         loose.insert(definitionOf(type)->getCanonicalDecl()).second;
}

bool ThreadKinds::mayLoosen(clang::QualType type) {
  const clang::RecordDecl *record = definitionOf(type);
  return record != nullptr && !record->isUnion() &&
         lockOf(*record) == nullptr &&
         ast.getSourceManager().isInMainFile(
             ast.getSourceManager().getExpansionLoc(record->getLocation())) &&
         llvm::any_of(record->fields(), [](const clang::FieldDecl *field) {
           return field->getType()->isAtomicType();
         });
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

bool ThreadKinds::synchronized(const clang::FieldDecl &field, unsigned depth) {
  const clang::QualType type = field.getType();
  return (type.isConstQualified() && frozen(type, depth + 1)) || handle(type) ||
         shareable(type, depth + 1);
}

bool ThreadKinds::shareable(clang::QualType type, unsigned depth) {
  while (const clang::ArrayType *array = ast.getAsArrayType(type))
    type = array->getElementType();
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
      owns(field->getType(), types);
}

std::optional<ThreadKinds::Stays> ThreadKinds::stays(clang::QualType type) {
  llvm::SmallPtrSet<const clang::Type *, 16> own;
  owns(type, own);
  llvm::SmallPtrSet<const clang::RecordDecl *, 16> seen;
  return stays(type, own, seen);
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
    if (own.contains(
            pointee.getCanonicalType().getUnqualifiedType().getTypePtr()) ||
        shareable(pointee) || (pointee.isConstQualified() && frozen(pointee)))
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

//===----------------------------------------------------------------------===//
// Calls that the ownership rules read too
//===----------------------------------------------------------------------===//

/// The function that argument `function` of a call names.
static const clang::FunctionDecl *functionNamed(const clang::Expr *argument) {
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
  auto *owned = clang::AnnotateTypeAttr::CreateImplicit(ast, OwnedAnnotation,
                                                        &argument, 1);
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
};

/// The object that `field` of `object` is in.
struct Member {
  const clang::MemberExpr *expr = nullptr;
  const clang::FieldDecl *field = nullptr;
  Name object;
};

struct Hold {
  std::string text;
  clang::SourceLocation at;
  const clang::CallExpr *by = nullptr;
  llvm::SmallSetVector<const clang::ValueDecl *, 4> mentions;
  bool shared = false;
  /// A `WEAVEC_LOCKED` parameter's: the caller took it.
  bool given = false;
  /// By a call whose result was not asked for yet (`trylock`).
  bool asked = false;
  bool operator==(const Hold &other) const {
    return at == other.at && by == other.by && shared == other.shared &&
           given == other.given && asked == other.asked;
  }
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

/// Which element of an array a thread was lent, by a loop's counter.
enum class Slot : std::uint8_t { Whole, Current, Earlier };

struct Lend {
  const clang::VarDecl *object = nullptr;
  /// The function keeps off it; else it is safe to share.
  bool alone = false;
  /// Only read by the thread (what the lent struct points to).
  bool read = false;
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

struct State {
  std::map<std::string, Hold> held;
  /// The objects that no other thread has, by the variable that is one or
  /// points to one.
  std::set<const clang::VarDecl *> alone;
  /// Those that only its own threads have too (§6): theirs alone once they
  /// were joined.
  std::set<const clang::VarDecl *> own;
  /// The call that started the only thread of one of `own`; null: there may be
  /// more.
  std::map<const clang::VarDecl *, const clang::CallExpr *> shared;
  /// Objects of the function whose address is only in another local of it
  /// (`works[i].map = &map;`): they are shared while that one is lent.
  std::map<const clang::VarDecl *, const clang::VarDecl *> heldBy;
  std::map<const clang::VarDecl *, Behind> behind;
  std::vector<Lend> lends;
  /// The variables that hold the result of a call that takes a lock or starts
  /// a thread.
  std::map<const clang::VarDecl *, const clang::CallExpr *> results;
  bool operator==(const State &) const = default;
};

class Threads {
public:
  Threads(clang::ASTContext &ast, const clang::FunctionDecl &function,
          ThreadKinds &kinds, const RuleReport *report, ThreadFacts &facts,
          FixPlanner *fixes)
      : ast(ast), function(function), kinds(kinds), report(report),
        facts(facts), fixes(fixes) {}

  void run();

private:
  clang::ASTContext &ast;
  const clang::FunctionDecl &function;
  ThreadKinds &kinds;
  const RuleReport *report;
  ThreadFacts &facts;
  FixPlanner *fixes;
  std::unique_ptr<clang::ParentMap> parents;
  std::unique_ptr<clang::CFG> cfg;
  bool emit = false;
  std::set<std::pair<unsigned, std::string>> reported;
  /// The handles that each loop joins.
  llvm::DenseMap<const clang::Stmt *, std::set<std::string>> joinedBy;
  std::map<const clang::VarDecl *, std::set<const clang::VarDecl *>> pointedBy;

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
      text += "(";
      if (!indexText(binary->getLHS(), text, name))
        return false;
      text += binary->getOpcodeStr().str();
      if (!indexText(binary->getRHS(), text, name))
        return false;
      text += ")";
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
    name.key += "*";
    if (name.behind || name.root == nullptr ||
        !llvm::isa<clang::DeclRefExpr>(e))
      name.owned &= saysOwner(e->getType(), ast);
    name.behind = true;
    return true;
  }

  [[nodiscard]] std::optional<Name>
  pointeeName(const clang::Expr *pointer) const {
    Name name;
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
    const clang::MemberExpr *member = nullptr;
    const clang::FieldDecl *lock = nullptr;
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
          found.member = member;
          found.lock = kinds.lockOf(*field->getParent());
          if (!objectOf(*member, found.object))
            return std::nullopt;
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
        return std::nullopt;
      }
    }
    return std::nullopt;
  }

  static std::string holdKey(const Name &object, const clang::FieldDecl &lock) {
    return object.key + "." + keyOf(&lock);
  }

  /// How the source writes `e`.
  [[nodiscard]] std::string text(const clang::Expr *e) const {
    const clang::CharSourceRange range = clang::Lexer::makeFileCharRange(
        clang::CharSourceRange::getTokenRange(e->getSourceRange()),
        ast.getSourceManager(), ast.getLangOpts());
    return clang::Lexer::getSourceText(range, ast.getSourceManager(),
                                       ast.getLangOpts())
        .str();
  }

  /// `q->lock`, for a use of `q->head`.
  [[nodiscard]] std::string lockText(const clang::MemberExpr &member,
                                     const clang::FieldDecl &lock) const {
    return text(member.getBase()) + (member.isArrow() ? "->" : ".") +
           lock.getName().str();
  }

  //===--------------------------------------------------------------------===//
  // The transfer
  //===--------------------------------------------------------------------===//

  void transfer(State &state, const clang::Stmt *statement);
  void use(State &state, const clang::MemberExpr &member);
  void useWhole(State &state, const clang::Expr *place,
                clang::SourceLocation at, bool changes);
  void behindShared(const State &state, const clang::Expr *place);
  /// The object is not lent, but shared: a struct whose members are atomic, or
  /// are not changed while threads have it (`struct ticker`).
  bool loosened(const clang::VarDecl &object) {
    const clang::QualType type = object.getType();
    return kinds.loosen(type->isPointerType() ? type->getPointeeType() : type);
  }
  void forgo(State &state, const clang::VarDecl &variable) const;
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
  void changed(State &state, const clang::ValueDecl &declaration, bool stepped);
  void keep(State &state, const clang::Expr *pointer);
  void released(State &state, const clang::Expr *pointer,
                const clang::CallExpr &call);
  static void joined(State &state, llvm::StringRef handle);
  void ended(State &state, const clang::VarDecl &variable,
             const clang::Stmt *scope);
  void unlend(State &state, llvm::function_ref<bool(const Lend &)> which) const;
  [[nodiscard]] const std::set<const clang::VarDecl *> &
  readBy(const clang::VarDecl &lent);
  void lentUse(const State &state, const clang::DeclRefExpr &reference,
               const clang::VarDecl &variable);
  void checkStruct(const clang::FieldDecl &lock, clang::SourceLocation at);
  void leave(State &state, clang::SourceLocation at);
  void refine(State &state, const clang::Stmt *condition, bool holds) const;
  void giveBack(State &state, const std::string &key,
                const clang::CallExpr &by) const;
  [[nodiscard]] std::optional<Behind> leads(const State &state,
                                            const clang::Expr *value) const;
  [[nodiscard]] bool writes(const clang::Expr *place) const;
  [[nodiscard]] bool onlyTested(const clang::Expr *load) const;
  [[nodiscard]] State entry() const;
  [[nodiscard]] bool concerned() const;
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
State Threads::entry() const {
  State state;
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
  std::set<const clang::VarDecl *> own;
  for (const clang::VarDecl *each : before.own)
    if (from.own.contains(each) || from.alone.contains(each))
      own.insert(each);
  for (const clang::VarDecl *each : from.own)
    if (before.alone.contains(each))
      own.insert(each);
  into.own = std::move(own);
  for (const auto &[variable, holder] : from.heldBy) {
    const auto [at, added] = into.heldBy.try_emplace(variable, holder);
    if (!added && at->second != holder) {
      into.alone.erase(variable);
      into.heldBy.erase(at);
    }
  }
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
  for (const Lend &lend : from.lends) {
    if (llvm::is_contained(into.lends, lend))
      continue;
    // (The loan of one call: the state that says less.)
    const auto same = llvm::find_if(into.lends, [&](const Lend &each) {
      return each.by == lend.by && each.object == lend.object &&
             each.read == lend.read && each.slot == lend.slot;
    });
    if (same == into.lends.end()) {
      into.lends.push_back(lend);
      continue;
    }
    if (same->joined != lend.joined)
      same->joined = nullptr;
    same->again |= lend.again;
  }
  for (auto it = into.results.begin(); it != into.results.end();) {
    const auto other = from.results.find(it->first);
    it = other != from.results.end() && other->second == it->second
             ? std::next(it)
             : into.results.erase(it);
  }
  return !(before == into);
}

/// Whether anything in the function has to do with a lock or a thread.
bool Threads::concerned() const {
  const auto concerns = [&](clang::QualType type) {
    const std::vector<TypeAnnotation> says = annotationsOf(type, ast);
    const clang::QualType pointee =
        type->isPointerType() ? type->getPointeeType() : type;
    return hasAnnotation(says, LockedAnnotation) ||
           hasAnnotation(says, UnsharedAnnotation) ||
           kinds.lockOf(pointee) != nullptr || kinds.hasThreads(pointee);
  };
  if (llvm::any_of(function.parameters(), [&](const clang::ParmVarDecl *each) {
        return concerns(each->getType());
      }))
    return true;
  const auto walk = [&](const clang::Stmt *statement,
                        const auto &self) -> bool {
    if (statement == nullptr)
      return false;
    if (const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(statement);
        name != nullptr && concerns(name->getType()))
      return true;
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(statement);
        member != nullptr)
      if (const auto *field =
              llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
          field != nullptr && !field->getParent()->isUnion() &&
          kinds.lockOf(*field->getParent()->getDefinition()) != nullptr)
        return true;
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(statement)) {
      const core::LibraryMatch row = rowOf(*call);
      if (row.entry != nullptr && (row.entry->spawn || row.entry->thread))
        return true;
      if (const clang::FunctionDecl *callee = call->getDirectCallee();
          callee != nullptr &&
          llvm::any_of(callee->parameters(),
                       [&](const clang::ParmVarDecl *each) {
                         return concerns(each->getType());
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
  // (`workers[i].thread`)
  std::string members;
  for (const auto *member = llvm::dyn_cast<clang::MemberExpr>(handle);
       member != nullptr && !member->isArrow();
       member = llvm::dyn_cast<clang::MemberExpr>(strip(member->getBase()))) {
    members = "." + keyOf(member->getMemberDecl()) + members;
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
  llvm::SmallVector<const clang::Stmt *, 4> loops;
  findJoins(body, loops);

  std::map<const clang::CFGBlock *, State> states;
  std::deque<const clang::CFGBlock *> left = {&cfg->getEntry()};
  states[&cfg->getEntry()] = entry();
  const auto through = [&](const clang::CFGBlock *block) {
    State state = states[block];
    for (const clang::CFGElement &element : *block) {
      if (const auto statement = element.getAs<clang::CFGStmt>())
        transfer(state, statement->getStmt());
      else if (const auto ends = element.getAs<clang::CFGLifetimeEnds>())
        ended(state, *ends->getVarDecl(), ends->getTriggerStmt());
    }
    return state;
  };
  const auto onward = [&](const clang::CFGBlock *block, State state,
                          unsigned edge) {
    const clang::Stmt *condition =
        block->succ_size() == 2 ? block->getLastCondition() : nullptr;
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
        }
    return state;
  };
  for (unsigned step = 0; !left.empty() && step < 20000; ++step) {
    const clang::CFGBlock *block = left.front();
    left.pop_front();
    const State after = through(block);
    unsigned edge = 0;
    for (const clang::CFGBlock::AdjacentBlock &next : block->succs()) {
      const unsigned at = edge++;
      if (next.getReachableBlock() == nullptr)
        continue;
      const bool first = !states.contains(next);
      if (meet(states[next], onward(block, after, at), first) &&
          !llvm::is_contained(left, next.getReachableBlock()))
        left.push_back(next);
    }
  }
  emit = true;
  for (const clang::CFGBlock *block : llvm::reverse(*cfg)) {
    if (!states.contains(block))
      continue;
    State after = through(block);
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

//===----------------------------------------------------------------------===//
// Uses
//===----------------------------------------------------------------------===//

/// Whether the place is changed there, or its address is given to something
/// that may change it.
bool Threads::writes(const clang::Expr *place) const {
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
      if (cast->getCastKind() == clang::CK_LValueToRValue)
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
  if (field == nullptr || !kinds.locked(*field))
    return;
  const clang::FieldDecl *lock = kinds.lockOf(*field->getParent());
  const std::string lockName =
      lock == nullptr ? std::string() : lockText(member, *lock);
  const std::string name = text(&member);
  Name object;
  if (!objectOf(member, object)) {
    if (lock == nullptr) // (It is some thread's own, or not changed.)
      return;
    error(member.getExprLoc(), rule::LockHeld,
          "'" + name + "' is used and nothing says that '" + lockName +
              "' is held",
          {},
          "name the object in a local first, and take the lock of that: 'T *o "
          "= …; pthread_mutex_lock(&o->" +
              lock->getName().str() + ");'");
    return;
  }
  if (lock != nullptr)
    checkStruct(*lock, member.getExprLoc());
  const clang::ParmVarDecl *parameter =
      object.behind ? llvm::dyn_cast_or_null<clang::ParmVarDecl>(object.root)
                    : nullptr;
  const bool changes = writes(&member);
  if (parameter != nullptr && changes)
    facts.writes.insert(parameter);
  if (isAlone(state, object))
    return;
  const bool whole = ast.getSourceManager().isInMainFile(
      ast.getSourceManager().getExpansionLoc(
          field->getParent()->getDefinition()->getLocation()));
  // (Only its own threads have the object too, and nothing that a thread runs
  // uses the member: `pool->started`.)
  if (whole && object.behind && partOf(object, object.root) &&
      state.own.contains(object.root) &&
      !facts.threadParts.contains(field->getCanonicalDecl()) &&
      !facts.threadParts.contains(field->getParent()->getCanonicalDecl()))
    return;
  if (changes)
    facts.changed.insert(field);
  const auto held = lock == nullptr ? state.held.end()
                                    : state.held.find(holdKey(object, *lock));
  if (held != state.held.end() && !held->second.asked) {
    if (held->second.shared && changes)
      error(member.getExprLoc(), rule::LockHeld,
            "'" + name + "' is changed while '" + lockName +
                "' is held to read",
            held->second.at,
            "other threads read it at the same time; take the lock to write "
            "here");
    return;
  }
  // (Each write of it that there is comes before other threads have the
  // object.)
  if (!changes && !facts.changed.contains(field) &&
      kinds.settles(field->getType()) && whole)
    return;
  if (lock == nullptr) {
    error(member.getExprLoc(), rule::ThreadShare,
          "'" + name + "' may be used by two threads at once, and '" +
              shownType(ast.getCanonicalTagType(field->getParent()), ast) +
              "' has no lock",
          field->getLocation(),
          "make the member '_Atomic', or give the struct the lock that guards "
          "it; one that is not changed once other threads have the object "
          "needs none");
    return;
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
        "'" + name + "' is used and '" + lockName + "' is not held here", {},
        note, std::move(want));
}

/// The whole of an object with a lock is read, or changed.
void Threads::useWhole(State &state, const clang::Expr *place,
                       clang::SourceLocation at, bool changes) {
  const clang::QualType type = place->getType();
  const clang::FieldDecl *lock = kinds.lockOf(type);
  if (lock == nullptr)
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
  if (changes)
    for (const clang::FieldDecl *field : lock->getParent()->fields())
      facts.changed.insert(field);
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
  const std::optional<ThreadKinds::Stays> stays =
      kinds.stays(ast.getCanonicalTagType(record));
  if (!stays || stays->field == nullptr)
    return;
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

void Threads::lentUse(const State &state, const clang::DeclRefExpr &reference,
                      const clang::VarDecl &variable) {
  for (const Lend &lend : state.lends) {
    if (lend.object != &variable || (!lend.alone && !lend.read))
      continue;
    if (!lend.read && isJoined(reference, lend))
      continue;
    const clang::Expr *whole = around(&reference);
    if (lend.read) {
      // (Read by both: only a change is one.)
      bool changes = writes(&reference);
      if (variable.getType()->isPointerType()) {
        const auto *parent =
            llvm::dyn_cast_or_null<clang::Expr>(parents->getParent(whole));
        changes = parent != nullptr && !onlyTested(&reference) &&
                  !variable.getType()->getPointeeType().isConstQualified() &&
                  writes(whole);
      }
      if (!changes)
        continue;
    } else {
      if (variable.getType()->isPointerType() && onlyTested(&reference))
        continue;
      const auto *element = llvm::dyn_cast_or_null<clang::ArraySubscriptExpr>(
          parents->getParent(whole));
      const clang::Expr *index =
          element == nullptr ? nullptr : element->getIdx();
      if (const auto *sum = llvm::dyn_cast_or_null<clang::BinaryOperator>(
              parents->getParent(whole));
          sum != nullptr && sum->isAdditiveOp())
        index = sum->getRHS();
      if (index != nullptr) {
        // (Another element than the ones that were lent; or one whose thread
        // was joined.)
        const clang::VarDecl *counter = variableOf(index);
        if (counter != nullptr && ((counter == lend.counter && lend.element &&
                                    lend.slot == Slot::Earlier) ||
                                   counter == lend.joined))
          continue;
        if (const auto at = constant(index);
            at && lend.index && *at != *lend.index)
          continue;
      }
    }
    const std::string name = variable.getName().str();
    if (!lend.read && loosened(variable))
      return;
    error(reference.getExprLoc(), rule::ThreadLent,
          lend.read
              ? "'" + name + "' is changed while a thread may still read it"
              : "'" + name + "' is used while a thread still has it",
          lend.by->getExprLoc(),
          lend.read
              ? "the thread that was started here is given a pointer to it: "
                "join the thread before this, or give it a copy"
              : "it was lent to the thread that was started here: join the "
                "thread before this");
    return;
  }
}

void Threads::named(State &state, const clang::DeclRefExpr &reference) {
  const auto *variable = llvm::dyn_cast<clang::VarDecl>(reference.getDecl());
  if (variable == nullptr)
    return;
  lentUse(state, reference, *variable);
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
  const bool plain = pointee.isNull() ||
                     (!kinds.shareable(pointee) &&
                      !(pointee.isConstQualified() && kinds.frozen(pointee)));
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(value)) {
    const core::LibraryMatch row = rowOf(*call);
    const clang::QualType result = call->getCallReturnType(ast);
    if (saysOwner(result, ast) || (row.entry != nullptr && row.entry->owned))
      return std::nullopt;
    for (unsigned i = 0; i < call->getNumArgs(); ++i) {
      const clang::Expr *given = call->getArg(i);
      if (!given->getType()->isPointerType() ||
          !(resultPointsInto(*call, i) || (row.entry == nullptr && plain)))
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
    const std::string key = holdKey(found->object, *found->lock);
    if (!state.held.contains(key))
      return std::nullopt;
    return Behind{.key = key, .owner = owner};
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
  const clang::VarDecl *holder = holderOf(pointer);
  if (holder != nullptr && holder != object->root && isAlone(state, *object) &&
      !state.heldBy.contains(object->root)) {
    state.heldBy[object->root] = holder;
    return;
  }
  if (const auto held = state.heldBy.find(object->root);
      holder != nullptr && held != state.heldBy.end() && held->second == holder)
    return;
  forgo(state, *object->root);
}

/// More than this function has `variable`, or what it holds, from here on.
void Threads::forgo(State &state, const clang::VarDecl &variable) const {
  state.alone.erase(&variable);
  state.own.erase(&variable);
  state.heldBy.erase(&variable);
  for (auto it = state.heldBy.begin(); it != state.heldBy.end();) {
    if (it->second != &variable) {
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
  return isLocal(into) && !into->getType()->isPointerType() ? into : nullptr;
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
        own = made && kinds.hasThreads(variable.getType()->getPointeeType());
        alone = (row.entry != nullptr && row.entry->owned) || (made && !own);
        // (`pool_new`: its threads run already.)
      } else if (const std::optional<Name> object = pointeeName(from)) {
        alone = isAlone(state, *object);
      }
    }
  }
  changed(state, variable, /*stepped=*/false);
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
  if (result != nullptr && isLocal(&variable))
    if (const core::LibraryMatch row = rowOf(*result);
        row.entry != nullptr && (row.entry->spawn || row.entry->thread))
      state.results[&variable] = result;
}

/// `L = R`, where L is no variable.
void Threads::stored(State &state, const clang::BinaryOperator &assign) {
  const clang::Expr *to = strip(assign.getLHS());
  const clang::Expr *value = assign.getRHS();
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(to))
    changed(state, *member->getMemberDecl(), /*stepped=*/false);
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
    into = holdKey(found->object, *found->lock);
  }
  Name name;
  if (!into && place(to, name) && name.root != nullptr) {
    if (const auto behind = state.behind.find(name.root);
        behind != state.behind.end())
      into = behind->second.key;
    else if (from && isLocal(name.root) && !name.behind) {
      state.behind[name.root] = *from;
      return;
    }
  }
  if (from && !owner && (!into || (*into != from->key && !alone))) {
    error(value->getExprLoc(), rule::Escape,
          "'" + text(value) +
              "' points into what a lock guards, and is kept where the lock is "
              "not needed to use it",
          {},
          "copy what is needed; or take the object out of what the lock guards "
          "and own it");
    return;
  }
  if (into && !alone && !owner && !from) {
    const clang::Expr *given = strip(value);
    const clang::QualType type = given->getType();
    const clang::QualType pointee = value->getType()->getPointeeType();
    const clang::VarDecl *variable = variableOf(given);
    const auto *call = llvm::dyn_cast<clang::CallExpr>(given);
    const bool own =
        saysOwner(type, ast) ||
        (variable != nullptr && state.alone.contains(variable)) ||
        (call != nullptr &&
         (saysOwner(call->getCallReturnType(ast), ast) ||
          (rowOf(*call).entry != nullptr && rowOf(*call).entry->owned)));
    if (!own && !type->isArrayType() && !pointee->isFunctionType() &&
        !llvm::isa<clang::StringLiteral>(given) && !kinds.shareable(pointee) &&
        !(pointee.isConstQualified() && kinds.frozen(pointee))) {
      error(value->getExprLoc(), rule::ThreadShare,
            "each thread that takes the lock could use what '" + text(value) +
                "' points to, which this function's thread may use too",
            {},
            "give the block away (a 'WEAVEC_OWNED' parameter and member), copy "
            "what is needed, or give its struct a lock");
      return;
    }
  }
  // `p->head = j;`: from here on `j` points into what the lock guards.
  if (const clang::VarDecl *variable = variableOf(strip(value));
      into && !alone && owner && !from && variable != nullptr &&
      isLocal(variable))
    state.behind[variable] = Behind{.key = *into};
  keep(state, value);
}

//===----------------------------------------------------------------------===//
// Calls
//===----------------------------------------------------------------------===//

void Threads::giveBack(State &state, const std::string &key,
                       const clang::CallExpr &by) const {
  for (auto &[variable, behind] : state.behind)
    if (behind.key == key && behind.ended == nullptr)
      behind.ended = &by;
}

void Threads::unlend(State &state,
                     llvm::function_ref<bool(const Lend &)> which) const {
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
  for (const auto &[object, holder] : state.heldBy)
    if (over(holder))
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
  if (thread.does == Does::Joins || thread.does == Does::Detaches) {
    const clang::Expr *index = nullptr;
    const std::string handle = handleOf(given, &index);
    if (handle.empty())
      return;
    if (thread.does == Does::Joins) {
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
      if (lend.handle == handle && !lend.read &&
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
  if (field == nullptr || field->getParent()->isUnion() ||
      kinds.lockOf(*field->getParent()->getDefinition()) != field ||
      !objectOf(*member, object))
    return;
  const std::string key = holdKey(object, *field);
  const std::string name = text(member);
  const auto held = state.held.find(key);
  switch (thread.does) {
  case Does::Locks:
  case Does::TryLocks: {
    if (held != state.held.end() && !held->second.asked) {
      error(call.getExprLoc(), rule::LockHeld,
            "'" + name + "' is taken and is held already", held->second.at,
            held->second.given
                ? "the caller holds it: 'WEAVEC_LOCKED' says so here"
                : "taken here; a second time waits for itself for ever");
      return;
    }
    Hold hold;
    hold.text = name;
    hold.at = call.getExprLoc();
    hold.by = &call;
    hold.mentions = object.mentions;
    hold.shared = thread.shared;
    hold.asked = thread.does == Does::TryLocks;
    state.held[key] = std::move(hold);
    return;
  }
  case Does::Unlocks:
    if (held == state.held.end())
      error(call.getExprLoc(), rule::LockHeld,
            "'" + name + "' is given back and is not held here", {},
            "it was not taken on every path to this call");
    else
      state.held.erase(held);
    giveBack(state, key, call);
    return;
  case Does::Waits:
    if (held == state.held.end())
      error(call.getExprLoc(), rule::LockHeld,
            "'" + name + "' is not held here, and the wait gives it back", {},
            "take it before the test of what is waited for");
    giveBack(state, key, call);
    return;
  case Does::MakesLock: {
    const clang::ParmVarDecl *parameter = parameterOf(object);
    if (parameter != nullptr)
      facts.makes.insert(parameter);
    if (isAlone(state, object))
      return;
    std::optional<Want> want;
    if (parameter != nullptr && facts.releases.contains(parameter)) {
      error(
          call.getExprLoc(), rule::ThreadShare,
          "'" + name +
              "' is made or destroyed, and another thread may have the object",
          {},
          "the function releases '" + parameter->getName().str() +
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
    return;
  }
}

/// §5: a thread is started.
void Threads::start(State &state, const clang::CallExpr &call,
                    const core::LibSpawn &spawn) {
  const clang::FunctionDecl *runs = functionNamed(call.getArg(spawn.function));
  if (runs == nullptr) {
    error(
        call.getExprLoc(), rule::NotModeled,
        "the thread runs a function that the call does not name", {},
        "name it: 'pthread_create(&t, NULL, worker, argument)'; what it is to "
        "do can be a member of what it is given");
    return;
  }
  if (saysOwner(runs->getReturnType(), ast))
    error(call.getArg(spawn.function)->getExprLoc(), rule::ThreadSend,
          "the thread returns a block, and no one owns what 'pthread_join' "
          "gives",
          {}, "store the result in what the thread is given, and return NULL");
  const clang::Expr *given = call.getArg(spawn.argument);
  const clang::Expr *argument = strip(given);
  if (isNull(given, ast) || argument->getType()->isIntegerType())
    return;
  const clang::QualType pointee = argument->getType()->isPointerType()
                                      ? argument->getType()->getPointeeType()
                                      : argument->getType();
  const bool gives = givesThread(call, spawn.argument);
  const auto cannotGo = [&](const ThreadKinds::Stays &stays) {
    const std::string what =
        stays.field == nullptr
            ? "'" + text(given) + "'"
            : "'" + stays.field->getName().str() + "' in what it is given";
    error(given->getExprLoc(), rule::ThreadSend,
          "the thread cannot have " + what + ", a '" +
              shownType(stays.type, ast) +
              "' to something that this thread may use too",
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
  if (!shares || (record != nullptr && kinds.isLoose(*record)))
    if (const std::optional<ThreadKinds::Stays> stays = kinds.stays(pointee)) {
      cannotGo(*stays);
      return;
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
  lend.returns = state.alone.contains(root);
  // Which element it is.
  const clang::Expr *index = nullptr;
  if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(argument);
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
  for (const auto &[held, holder] : state.heldBy)
    if (holder == root)
      state.alone.erase(held);
  const auto have = llvm::find_if(state.lends, [&](const Lend &each) {
    return each.by == &call && each.object == root && !each.read &&
           each.slot == lend.slot;
  });
  lend.again = have != state.lends.end();
  if (have != state.lends.end())
    *have = lend;
  else
    state.lends.push_back(lend);
  // What the lent struct points to, as the function filled it, is read.
  if (!shares)
    for (const clang::VarDecl *pointed : readBy(*root))
      if (pointed != root) {
        Lend read = lend;
        read.object = pointed;
        read.alone = false;
        read.returns = false;
        read.read = true;
        if (!llvm::is_contained(state.lends, read))
          state.lends.push_back(read);
      }
}

/// The locals whose address, or whose value if they are pointers, the function
/// puts in a member of `lent`.
const std::set<const clang::VarDecl *> &
Threads::readBy(const clang::VarDecl &lent) {
  const auto [found, first] = pointedBy.try_emplace(&lent);
  std::set<const clang::VarDecl *> &into = found->second;
  if (!first)
    return into;
  const auto values = [&](const clang::Expr *value, const auto &self) -> void {
    value = strip(value);
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(value)) {
      if (list->isSyntacticForm() && list->getSemanticForm() != nullptr)
        list = list->getSemanticForm();
      // (What a member owns was moved there.)
      const clang::RecordDecl *record = definitionOf(list->getType());
      unsigned at = 0;
      for (const clang::Expr *each : list->inits()) {
        const clang::FieldDecl *field =
            record == nullptr || record->isUnion() ||
                    at >= record->getNumFields()
                ? nullptr
                : *std::next(record->field_begin(), at);
        ++at;
        if (field == nullptr || !saysOwner(field->getType(), ast))
          self(each, self);
      }
      return;
    }
    if (const auto *literal =
            llvm::dyn_cast<clang::CompoundLiteralExpr>(value)) {
      self(literal->getInitializer(), self);
      return;
    }
    if (!value->getType()->isPointerType() && !value->getType()->isArrayType())
      return;
    if (const std::optional<Name> object = pointeeName(value);
        object && isLocal(object->root) &&
        !kinds.shareable(object->root->getType()->isPointerType()
                             ? object->root->getType()->getPointeeType()
                             : object->root->getType()))
      into.insert(object->root);
  };
  const auto walk = [&](const clang::Stmt *statement,
                        const auto &self) -> void {
    if (statement == nullptr)
      return;
    if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(statement)) {
      for (const clang::Decl *each : declared->decls())
        if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
            variable == &lent && variable->hasInit())
          values(variable->getInit(), values);
    } else if (const auto *assign =
                   llvm::dyn_cast<clang::BinaryOperator>(statement);
               assign != nullptr && assign->getOpcode() == clang::BO_Assign) {
      Name to;
      if (place(assign->getLHS(), to) && to.root == &lent &&
          !saysOwner(assign->getLHS()->getType(), ast))
        values(assign->getRHS(), values);
    }
    for (const clang::Stmt *child : statement->children())
      self(child, self);
  };
  walk(function.getBody(), walk);
  return into;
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
    // (The function may keep what is in it.)
    if (object && llvm::any_of(state.heldBy, [&](const auto &each) {
          return each.second == object->root;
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
      const bool alone = (object && isAlone(state, *object)) || ends;
      const auto held = object && lock != nullptr
                            ? state.held.find(holdKey(*object, *lock))
                            : state.held.end();
      const bool holds = held != state.held.end() && !held->second.asked;
      if (parameter != nullptr && callee->hasBody()) {
        ThreadFacts::Given &each = facts.given[body];
        const clang::CallExpr *&which =
            holds ? each.held : (alone ? each.alone : each.neither);
        which = &call;
      }
      if (holds && held->second.shared &&
          !type->getPointeeType().isConstQualified()) {
        const clang::FunctionDecl *definition =
            callee == nullptr ? nullptr : callee->getDefinition();
        if (definition == nullptr ||
            facts.writes.contains(definition->getParamDecl(i)))
          error(given->getExprLoc(), rule::LockHeld,
                "'" + held->second.text + "' is held to read, and " +
                    (callee == nullptr ? "the call"
                                       : "'" + callee->getName().str() + "'") +
                    " may change what it guards",
                held->second.at,
                "take the lock to write here; or declare the parameter 'const'"
                ", if the function changes nothing");
      }
      const std::string name = text(given);
      const std::string called =
          callee == nullptr ? "the call" : "'" + callee->getName().str() + "'";
      if (hasAnnotation(says, LockedAnnotation) && lock != nullptr && !holds &&
          !alone)
        error(given->getExprLoc(), rule::LockHeld,
              called + " is called and the lock of '" + name +
                  "' is not held here",
              parameter == nullptr ? clang::SourceLocation()
                                   : parameter->getLocation(),
              "the parameter is 'WEAVEC_LOCKED': take '" +
                  lock->getName().str() + "' before the call");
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
              called + " needs '" + name +
                  "' for itself, and another thread may have it",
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
          block->key == keyOf(block->root) + "*")
        if (const auto *mine = llvm::dyn_cast<clang::ParmVarDecl>(block->root))
          facts.releases.insert(mine);
    if (hasAnnotation(says, EscapesAnnotation) ||
        hasAnnotation(says, OwnedAnnotation)) {
      if (hasAnnotation(says, EscapesAnnotation) &&
          !hasAnnotation(says, OwnedAnnotation))
        if (const std::optional<Behind> behind = leads(state, given)) {
          // (Kept in the object that it is in.)
          const bool same =
              llvm::any_of(call.arguments(), [&](const clang::Expr *other) {
                if (other == given)
                  return false;
                if (const auto also = leads(state, other))
                  return also->key == behind->key;
                const std::optional<Name> whole = pointeeName(other);
                const clang::FieldDecl *of =
                    !other->getType()->isPointerType()
                        ? nullptr
                        : kinds.lockOf(other->getType()->getPointeeType());
                return whole && of != nullptr &&
                       holdKey(*whole, *of) == behind->key;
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
      keep(state, given);
    }
  }
  for (const clang::VarDecl *each : over)
    if (state.own.erase(each) != 0)
      state.alone.insert(each);
}

//===----------------------------------------------------------------------===//
// Statements
//===----------------------------------------------------------------------===//

void Threads::transfer(State &state, const clang::Stmt *statement) {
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
    if (const clang::VarDecl *variable = variableOf(binary->getLHS())) {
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
  for (const Lend &lend : state.lends)
    if (lend.object == &variable && !lend.read &&
        !variable.getType()->isPointerType() && !loosened(variable)) {
      error(at, rule::ThreadLent,
            "'" + variable.getName().str() +
                "' ends here, and a thread may still use it",
            lend.by->getExprLoc(),
            "the thread was started with it here: join it before this");
      break;
    }
  llvm::erase_if(state.lends, [&](const Lend &lend) {
    return lend.object == &variable &&
           (lend.read || !variable.getType()->isPointerType());
  });
  changed(state, variable, /*stepped=*/false);
}

/// The block that `pointer` points to is released.
void Threads::released(State &state, const clang::Expr *pointer,
                       const clang::CallExpr &call) {
  const std::optional<Name> object = pointeeName(pointer);
  if (!object || object->root == nullptr)
    return;
  if (object->key == keyOf(object->root) + "*") {
    if (const auto *parameter =
            llvm::dyn_cast<clang::ParmVarDecl>(object->root))
      facts.releases.insert(parameter);
    for (const Lend &lend : state.lends)
      if (lend.object == object->root && !lend.alone && !lend.read) {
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
  for (const auto &[key, hold] : state.held)
    if (!hold.given && !hold.asked && emit) {
      error(at, rule::LockHeld, "returning while '" + hold.text + "' is held",
            hold.at, "taken here: give it back before each return");
      break;
    }
  for (const auto &[key, hold] : entry().held)
    if (!state.held.contains(key))
      error(at, rule::LockHeld,
            "returning while '" + hold.text +
                "' is not held, which the caller goes on to hold",
            hold.at, "the parameter is 'WEAVEC_LOCKED': take the lock again");
  for (const Lend &lend : state.lends) {
    if (lend.read || loosened(*lend.object))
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
    } else if (*against == 0 && (op == clang::BO_LT || op == clang::BO_GT)) {
      if (holds)
        zero = false;
    }
    tested = strip(left);
  }
  if (!zero || tested == nullptr)
    return;
  if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(tested);
      assign != nullptr && assign->getOpcode() == clang::BO_Assign)
    tested = strip(assign->getRHS());
  const auto *call = llvm::dyn_cast<clang::CallExpr>(tested);
  if (call == nullptr)
    if (const clang::VarDecl *variable = variableOf(tested))
      if (const auto found = state.results.find(variable);
          found != state.results.end())
        call = found->second;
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

//===----------------------------------------------------------------------===//
// Globals (§7)
//===----------------------------------------------------------------------===//

static std::string typeText(clang::QualType type) {
  if (type->isPointerType())
    type = type->getPointeeType();
  return type.getCanonicalType().getUnqualifiedType().getAsString();
}

/// Whether any thread may use `variable` as it is.
static bool sharedByAll(const clang::VarDecl &variable, ThreadKinds &kinds,
                        const clang::ASTContext &ast) {
  const clang::QualType type = ast.getBaseElementType(variable.getType());
  return !variable.hasGlobalStorage() ||
         variable.getTLSKind() != clang::VarDecl::TLS_None ||
         ast.getSourceManager().isInSystemHeader(variable.getLocation()) ||
         kinds.shareable(type) ||
         (type.isConstQualified() && kinds.frozen(type));
}

namespace {
/// What the bodies and the initializers of a file say of functions.
class ReachFinder final : public clang::RecursiveASTVisitor<ReachFinder> {
public:
  ReachFinder(const clang::ASTContext &ast, ThreadKinds &kinds,
              ThreadFacts &facts)
      : ast(ast), kinds(kinds), facts(facts) {}

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool TraverseDecl(clang::Decl *declaration) {
    if (declaration == nullptr ||
        (!llvm::isa<clang::TranslationUnitDecl>(declaration) &&
         ast.getSourceManager().isInSystemHeader(declaration->getLocation())))
      return true;
    const auto *function = llvm::dyn_cast<clang::FunctionDecl>(declaration);
    ThreadFacts::Reach *outer = into;
    if (function != nullptr && function->doesThisDeclarationHaveABody())
      into = &facts.reach[function->getCanonicalDecl()];
    const bool more = RecursiveASTVisitor::TraverseDecl(declaration);
    into = outer;
    return more;
  }
  bool
  TraverseUnaryExprOrTypeTraitExpr(clang::UnaryExprOrTypeTraitExpr * /*size*/) {
    return true;
  }
  bool VisitDeclRefExpr(clang::DeclRefExpr *reference) {
    if (const auto *function =
            llvm::dyn_cast<clang::FunctionDecl>(reference->getDecl())) {
      if (!called.contains(reference))
        facts.taken[typeText(function->getType())].insert(
            function->getCanonicalDecl());
    } else if (const auto *variable =
                   llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
               variable != nullptr && into != nullptr &&
               !sharedByAll(*variable, kinds, ast)) {
      into->uses.try_emplace(variable->getCanonicalDecl(),
                             reference->getLocation());
    }
    return true;
  }
  bool VisitMemberExpr(clang::MemberExpr *member) {
    if (into != nullptr)
      into->parts.insert(member->getMemberDecl()->getCanonicalDecl());
    return true;
  }
  bool VisitCastExpr(clang::CastExpr *cast) {
    if (into == nullptr)
      return true;
    // A copy of a struct, or its bytes.
    clang::QualType from = cast->getSubExpr()->getType();
    if (from->isPointerType() && cast->getType()->isPointerType() &&
        cast->getCastKind() == clang::CK_BitCast)
      from = from->getPointeeType();
    else if (cast->getCastKind() != clang::CK_LValueToRValue)
      return true;
    if (const clang::RecordDecl *record = from->getAsRecordDecl())
      into->parts.insert(record->getCanonicalDecl());
    return true;
  }
  bool VisitCallExpr(clang::CallExpr *call) {
    if (into == nullptr)
      return true;
    const clang::FunctionDecl *callee = call->getDirectCallee();
    if (callee == nullptr) {
      into->through.insert(typeText(call->getCallee()->getType()));
      return true;
    }
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
            call->getCallee()->IgnoreParenImpCasts()))
      called.insert(named);
    const core::LibraryMatch row = rowOf(*call);
    if (row.entry == nullptr) {
      if (callee->getBuiltinID() == 0)
        into->calls.insert(callee->getCanonicalDecl());
      return true;
    }
    if (row.entry->thread && row.entry->thread->does == Does::Joins)
      if (const clang::ParmVarDecl *parameter =
              rootParameter(call->getArg(row.entry->thread->argument)))
        facts.joins.insert(parameter);
    if (row.entry->unshared)
      into->uses.try_emplace(callee, call->getExprLoc());
    for (unsigned i = 0; i < call->getNumArgs(); ++i) {
      if (!call->getArg(i)->getType()->isFunctionPointerType())
        continue;
      const clang::FunctionDecl *given = functionNamed(call->getArg(i));
      if (row.entry->spawn && row.entry->spawn->function == i) {
        if (given != nullptr)
          facts.started.try_emplace(given->getCanonicalDecl(),
                                    call->getExprLoc());
      } else if (given != nullptr) {
        // (`qsort(…, compare)` calls it.)
        into->calls.insert(given->getCanonicalDecl());
      } else {
        into->through.insert(typeText(call->getArg(i)->getType()));
      }
    }
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

private:
  /// `pool` of `pool->threads[i]`.
  static const clang::ParmVarDecl *rootParameter(const clang::Expr *e) {
    for (unsigned step = 0; step < 32; ++step) {
      e = e->IgnoreParenCasts();
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
        e = member->getBase();
      else if (const auto *element =
                   llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
        e = element->getBase();
      else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e))
        e = unary->getSubExpr();
      else
        break;
    }
    const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(e);
    return name == nullptr
               ? nullptr
               : llvm::dyn_cast<clang::ParmVarDecl>(name->getDecl());
  }

  const clang::ASTContext &ast;
  ThreadKinds &kinds;
  ThreadFacts &facts;
  ThreadFacts::Reach *into = nullptr;
  llvm::SmallPtrSet<const clang::DeclRefExpr *, 16> called;
};
} // namespace

/// What a use of a global, or of a function with a state of its own, says.
static std::string usedText(const clang::NamedDecl &used,
                            llvm::StringRef user) {
  if (llvm::isa<clang::FunctionDecl>(used))
    return ("'" + used.getName() +
            "' keeps a state of its own between calls, and two threads may "
            "call it at once, in '" +
            user + "'")
        .str();
  return ("'" + used.getName() + "' may be used by two threads at once, in '" +
          user + "'")
      .str();
}

void findThreadReach(const clang::ASTContext &ast,
                     const std::vector<const clang::FunctionDecl *> &safe,
                     ThreadKinds &kinds, ThreadFacts &facts, SafeUnit &unit) {
  ReachFinder(ast, kinds, facts).TraverseDecl(ast.getTranslationUnitDecl());
  for (const clang::FunctionDecl *function : safe)
    facts.reach[function->getCanonicalDecl()].safe = true;
  // From `first`: the functions of the file, and what is not in it.
  const auto follow =
      [&](llvm::ArrayRef<const clang::FunctionDecl *> first,
          llvm::function_ref<void(const clang::FunctionDecl *)> then,
          std::set<std::string> &elsewhere) {
        std::vector<const clang::FunctionDecl *> left(first.begin(),
                                                      first.end());
        std::set<const clang::FunctionDecl *> seen(first.begin(), first.end());
        const auto add = [&](const clang::FunctionDecl *each) {
          if (seen.insert(each).second)
            left.push_back(each);
        };
        while (!left.empty()) {
          const clang::FunctionDecl *each = left.back();
          left.pop_back();
          const auto found = facts.reach.find(each);
          if (found == facts.reach.end()) {
            if (each->getIdentifier() != nullptr)
              elsewhere.insert(each->getName().str());
            continue;
          }
          then(each);
          for (const clang::FunctionDecl *next : found->second.calls)
            add(next);
          for (const std::string &type : found->second.through) {
            elsewhere.insert("*" + type);
            if (const auto same = facts.taken.find(type);
                same != facts.taken.end())
              for (const clang::FunctionDecl *next : same->second)
                add(next);
          }
        }
      };
  for (const auto &[start, at] : facts.started) {
    // (One of this file that is not safe may give its argument on.)
    if (const auto body = facts.reach.find(start);
        (body == facts.reach.end() || body->second.safe) &&
        start->getNumParams() == 1 &&
        !saysOwner(start->getParamDecl(0)->getType(), ast))
      unit.threadBorrows.insert(start->getName());
    std::set<std::string> elsewhere;
    const clang::FunctionDecl *from = start;
    follow(
        {start},
        [&](const clang::FunctionDecl *each) {
          facts.run.try_emplace(each, from);
          const std::set<const clang::Decl *> &parts = facts.reach[each].parts;
          facts.threadParts.insert(parts.begin(), parts.end());
        },
        elsewhere);
  }
  // For the link, and `weavec check`.
  const clang::SourceManager &sources = ast.getSourceManager();
  const auto placeOf = [&](clang::SourceLocation at) {
    const clang::PresumedLoc presumed = sources.getPresumedLoc(at);
    return presumed.isInvalid()
               ? std::string()
               : presumed.getFilename() +
                     (":" + std::to_string(presumed.getLine()) + ":" +
                      std::to_string(presumed.getColumn()));
  };
  const auto record = [&](std::string name, clang::SourceLocation at,
                          llvm::ArrayRef<const clang::FunctionDecl *> first,
                          bool started) {
    SafeUnit::ThreadReach reach;
    std::set<std::string> elsewhere;
    follow(
        first,
        [&](const clang::FunctionDecl *each) {
          const ThreadFacts::Reach &found = facts.reach[each];
          if (!found.safe || started)
            return;
          for (const auto &[used, where] : found.uses)
            reach.uses.push_back({.message = usedText(*used, each->getName()),
                                  .place = placeOf(where)});
        },
        elsewhere);
    if (!started)
      elsewhere.erase(name);
    if (elsewhere.empty() && reach.uses.empty())
      return;
    reach.name = std::move(name);
    reach.place = placeOf(at);
    reach.started = started;
    reach.calls.assign(elsewhere.begin(), elsewhere.end());
    unit.threadReach.push_back(std::move(reach));
  };
  for (const auto &[start, at] : facts.started)
    record(start->getName().str(), at, {start}, /*started=*/true);
  std::map<std::string, const clang::FunctionDecl *> shared;
  for (const auto &[function, reach] : facts.reach)
    if (function->getIdentifier() != nullptr && function->isExternallyVisible())
      shared.emplace(function->getName().str(), function);
  for (const auto &[name, function] : shared)
    record(name, function->getLocation(), {function}, /*started=*/false);
  for (const auto &[type, functions] : facts.taken) {
    const std::vector<const clang::FunctionDecl *> each(functions.begin(),
                                                        functions.end());
    record("*" + type, each.front()->getLocation(), each, /*started=*/false);
  }
}

void checkThreadGlobals(const clang::FunctionDecl &function,
                        const ThreadFacts &facts, const RuleReport &report,
                        FixPlanner *fixes) {
  const auto run = facts.run.find(function.getCanonicalDecl());
  const auto reach = facts.reach.find(function.getCanonicalDecl());
  if (run == facts.run.end() || reach == facts.reach.end())
    return;
  const std::string first = run->second->getName().str();
  const std::string why =
      run->second == function.getCanonicalDecl()
          ? "a thread runs '" + first + "'"
          : "a thread runs '" + first + "', which may call this function";
  for (const auto &[used, at] : reach->second.uses) {
    if (llvm::isa<clang::FunctionDecl>(used)) {
      report(at, rule::ThreadShare, usedText(*used, function.getName()), {},
             why + ": use the form that is given its state ('strtok_r', "
                   "'localtime_r', 'strerror_r', 'rand_r')");
      continue;
    }
    if (fixes != nullptr) {
      Want want;
      want.kind = Want::Kind::Const;
      want.declaration = used;
      fixes->want(at, std::move(want));
    }
    report(at, rule::ThreadShare, usedText(*used, function.getName()),
           used->getLocation(),
           why +
               ": put it in a struct with the lock that guards it, make it "
               "'_Atomic' or 'const', or '_Thread_local' if each thread is to "
               "have its own");
  }
}

void checkThreads(clang::ASTContext &ast, const clang::FunctionDecl &function,
                  ThreadKinds &kinds, ThreadFacts &facts,
                  const RuleReport *report, FixPlanner *fixes) {
  Threads(ast, function, kinds, report, facts, fixes).run();
}

} // namespace weavec::frontend

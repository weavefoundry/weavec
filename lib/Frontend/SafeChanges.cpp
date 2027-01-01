//===- SafeChanges.cpp - Changes of owners no rule follows ---------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0062. Three questions about one function, answered from its text alone
// (no order of its statements but which locals are read after a call):
//
//   - where may a pointer lead from (`Origin`): from what a parameter or a
//     local owns, which the rules of ownership follow, or through a reference,
//     a global or an unknown call, which they do not;
//   - what may a call release (`Change`): the types of the blocks, by a path
//     that is followed and by another;
//   - what is borrowed there: the pointers that are read afterwards, and those
//     the call is given.
//
// A type is a bit of a word (§2), so that sets of types are words, here and
// when the program runs. The marks are placed before the function's code is
// made, when the functions that follow it in the file are not known; `decide`
// says what each does with every body at hand.
//
//===----------------------------------------------------------------------===//

#include "SafeChanges.h"

#include "SafeCheckImpl.h"
#include "SafeCxxKinds.h"
#include "SafeTypes.h"
#include "weavec/Core/LibrarySpec.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Attr.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ParentMap.h"
#include "clang/Analysis/CFG.h"
#include "clang/Basic/SourceManager.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/Sequence.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/Support/xxhash.h"

#include <map>
#include <numeric>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace weavec::frontend {

//===----------------------------------------------------------------------===//
// Sets of types
//===----------------------------------------------------------------------===//

namespace {

/// §1: what a pointer to a type leads to.
struct Reach {
  /// The blocks its owners own, and those own in turn: their types, and all
  /// that they hold by value.
  TypeSet owned;
  TypeSet below;
  /// Of those, the types with a pointer in them: a reference to one is a way
  /// to change what is below it.
  TypeSet leading;
  /// The same of what its references lead to, however far.
  TypeSet beyond;
};

/// Where a pointer may have come from.
struct Origin {
  /// Through a reference, or from a call that does not say.
  bool reference = false;
  /// It may point into a block (not only at a variable).
  bool block = false;
  /// What it pointed to before it was converted to another type of pointer.
  std::uint64_t was = 0;
  /// Amendment 6: it was a pointer to a part of the object, which is all that a
  /// caller knows of.
  bool widened = false;
  /// RFC 0068 amendment 1: it leads through an object of an aliased struct,
  /// which other pointers may lead to.
  bool aliased = false;
  /// The variables it starts at, or may lead to through what is there.
  DeclSet<const clang::VarDecl *> globals;
  DeclSet<const clang::VarDecl *> locals;
  std::set<unsigned> parameters;

  void add(const Origin &other) {
    reference = reference || other.reference;
    block = block || other.block;
    was |= other.was;
    widened = widened || other.widened;
    aliased = aliased || other.aliased;
    globals.insert(other.globals.begin(), other.globals.end());
    locals.insert(other.locals.begin(), other.locals.end());
    parameters.insert(other.parameters.begin(), other.parameters.end());
  }
};

/// One argument, or the place an assignment names, below which owners change.
struct ChangedAt {
  Origin from;
  /// The blocks that are changed through owners alone.
  TypeSet types;
  /// (Their own types alone.)
  TypeSet blocks;
  /// And through a reference that is found there.
  TypeSet beyond;
  /// The argument's number (-1: none).
  int argument = -1;
  /// Amendment 9: a block that its one owner gives up, with what it owns.
  bool given = false;
};

/// What an operation may do.
struct Change {
  std::vector<ChangedAt> at;
  /// What a function that the library calls back changes by its own paths.
  TypeSet back;
  /// A callee may change what a global leads to, by its name.
  bool globals = false;
};

/// What the body of a function of the file does, for its callers.
struct Facts {
  TypeSet unfollowed;
  bool globals = false;
  std::set<unsigned> parameters;
  /// The globals it reads, and those its callees do (`unknown`: any).
  DeclSet<const clang::VarDecl *> named;
  bool unknown = false;
  /// What the pointers that they read out of memory point to.
  std::uint64_t reads = 0;
  /// Where what it returns came from.
  Origin result;
  /// The owners it is given that it stores below something else.
  std::set<unsigned> kept;

  bool operator==(const Facts &other) const {
    return unfollowed == other.unfollowed && globals == other.globals &&
           parameters == other.parameters && named == other.named &&
           unknown == other.unknown && reads == other.reads &&
           kept == other.kept && result.reference == other.result.reference &&
           result.block == other.result.block &&
           result.was == other.result.was &&
           result.widened == other.result.widened &&
           result.aliased == other.result.aliased &&
           result.globals == other.result.globals &&
           result.parameters == other.result.parameters;
  }
};

/// What a mark is for: what is held while a call runs (`call`), or, §5, a
/// value that is given up: its block kept (`value`), or the place it was read
/// from emptied after `call` (`left`).
struct Purpose {
  const clang::CallExpr *call = nullptr;
  const clang::Expr *value = nullptr;
  bool left = false;

  auto operator<=>(const Purpose &other) const {
    return std::tie(call, value, left) <=>
           std::tie(other.call, other.value, other.left);
  }
  bool operator==(const Purpose &other) const = default;
};

} // namespace

static bool isCharacter(const clang::Type *type) {
  return type->isCharType() ||
         type->isSpecificBuiltinType(clang::BuiltinType::SChar);
}

static const clang::Type *keyOf(clang::QualType type) {
  return type.getCanonicalType().getTypePtr();
}

static clang::QualType elementOf(clang::QualType type,
                                 const clang::ASTContext &ast) {
  while (const clang::ArrayType *array = ast.getAsArrayType(type))
    type = array->getElementType();
  return type;
}

/// Whether `type` is of a header of the system's: no owner of the program is
/// below it.
static bool isSystems(const clang::RecordDecl &record,
                      const clang::ASTContext &ast) {
  return ast.getSourceManager().isInSystemHeader(record.getLocation());
}

template <typename VisitT>
static void visitAll(const clang::Stmt *statement, VisitT visit) {
  llvm::SmallVector<const clang::Stmt *, 32> left = {statement};
  while (!left.empty()) {
    const clang::Stmt *next = left.pop_back_val();
    if (next == nullptr)
      continue;
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(next);
        call != nullptr && asksObjectSize(*call))
      continue;
    visit(*next);
    const std::size_t from = left.size();
    for (const clang::Stmt *child : next->children())
      left.push_back(child);
    std::reverse(left.begin() + static_cast<std::ptrdiff_t>(from), left.end());
  }
}

static const clang::VarDecl *variableIn(const clang::Expr *expression) {
  const auto *named =
      llvm::dyn_cast<clang::DeclRefExpr>(expression->IgnoreParens());
  return named == nullptr ? nullptr
                          : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
}

/// The place that a pointer is read from (null: not from a place).
static const clang::Expr *placeRead(const clang::Expr *value) {
  if (value == nullptr || !value->getType()->isPointerType() ||
      value->getType()->isFunctionPointerType())
    return nullptr;
  const clang::Expr *from = value->IgnoreParens();
  while (const auto *cast = llvm::dyn_cast<clang::CastExpr>(from)) {
    if (cast->getCastKind() == clang::CK_LValueToRValue)
      return cast->getSubExpr()->IgnoreParens();
    // (`(void *)count`)
    if (cast->getCastKind() == clang::CK_IntegralToPointer)
      return nullptr;
    from = cast->getSubExpr()->IgnoreParens();
  }
  return nullptr;
}

void eachGiven(const clang::Stmt &statement, const clang::ASTContext &ast,
               llvm::function_ref<void(const clang::Expr &value)> visit) {
  const auto given = [&](const clang::Expr *value) {
    // (`c = n->left ? n->left : n->right;`: what each arm reads.)
    llvm::SmallVector<const clang::Expr *, 2> arms = {value};
    while (!arms.empty()) {
      const clang::Expr *arm = arms.pop_back_val();
      if (arm == nullptr)
        continue;
      const auto *choice =
          llvm::dyn_cast<clang::ConditionalOperator>(arm->IgnoreParenCasts());
      if (choice != nullptr)
        arms.append({choice->getFalseExpr(), choice->getTrueExpr()});
      else if (placeRead(arm) != nullptr)
        visit(*arm);
    }
  };
  visitAll(&statement, [&](const clang::Stmt &each) {
    if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(&each)) {
      for (const clang::Decl *one : declared->decls())
        if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(one))
          given(variable->getInit());
    } else if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(&each)) {
      for (const clang::Expr *value : list->inits())
        given(value);
    } else if (const auto *assign =
                   llvm::dyn_cast<clang::BinaryOperator>(&each)) {
      if (assign->getOpcode() == clang::BO_Assign)
        given(assign->getRHS());
    } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(&each)) {
      for (const clang::Expr *argument : call->arguments())
        given(argument);
    }
    // (RFC 0064: a share, where the count goes down.)
    if (const std::optional<CountStep> step = countStep(each, ast);
        step && step->by < 0 && !ast.getLangOpts().CPlusPlus)
      given(step->object);
  });
}

bool givesPointer(const clang::Stmt &statement, const clang::ASTContext &ast) {
  bool found = false;
  eachGiven(statement, ast, [&](const clang::Expr &) { found = true; });
  return found;
}

/// The type an argument points to, before it was converted to `void *`.
static clang::QualType givenPointee(const clang::Expr *argument,
                                    const clang::ASTContext &ast) {
  const clang::QualType type = argument->IgnoreParenCasts()->getType();
  if (const clang::ArrayType *array = ast.getAsArrayType(type))
    return array->getElementType();
  return type->isPointerType() ? type->getPointeeType() : clang::QualType();
}

//===----------------------------------------------------------------------===//
// The analysis
//===----------------------------------------------------------------------===//

class UnfollowedChanges::Impl {
public:
  Impl(clang::ASTContext &ast, SafeUnit &unit, TypeMarks &marks)
      : ast(ast), unit(unit), marks(marks) {}

  void find(clang::FunctionDecl &function);
  void mark(clang::FunctionDecl &function);
  void decide();

private:
  /// What a function's text says once: its operations and what each pointer
  /// variable is given.
  struct Body {
    const clang::FunctionDecl *function = nullptr;
    /// Its calls, and what else changes an owner in memory.
    std::vector<const clang::Expr *> operations;
    /// The pointers it stores in memory, and those it returns.
    std::vector<const clang::Expr *> stored;
    std::vector<const clang::Expr *> returned;
    /// What each local pointer is given; and each local struct or array, for
    /// the pointers in it.
    DeclMap<const clang::VarDecl *, std::vector<const clang::Expr *>> values;
    /// The locals in which something else may put a pointer.
    llvm::SmallPtrSet<const clang::VarDecl *, 8> addressed;
    llvm::SmallPtrSet<const clang::VarDecl *, 8> filled;
    /// The globals it names, and whether it calls what no contract says.
    DeclSet<const clang::VarDecl *> globals;
    std::uint64_t reads = 0;
    /// The locals a pointer to which, or to whose block, was stored.
    DeclSet<const clang::VarDecl *> escaped;
    /// The locals that are read after their block was given to an owner that
    /// was reached through a reference, or to a callee, which may do so.
    DeclSet<const clang::VarDecl *> shared;
    /// For each operation: the locals that are read after it, and the values
    /// of the same expression that were computed before it.
    std::map<const clang::Expr *, std::vector<const clang::VarDecl *>> live;
    std::map<const clang::Expr *, std::vector<const clang::Expr *>> pending;
    /// §5: the values it reads from places that may own, and the calls that
    /// are statements and are given one, with its place.
    std::vector<const clang::Expr *> given;
    /// Of those, the arguments that a call only borrows.
    std::set<const clang::Expr *> lent;
    std::map<const clang::CallExpr *, const clang::Expr *> emptied;
  };

  clang::ASTContext &ast;
  SafeUnit &unit;
  TypeMarks &marks;
  /// Every body is known.
  bool whole = false;
  DeclMap<const clang::FunctionDecl *, Body> bodies;
  DeclMap<const clang::FunctionDecl *, Facts> facts;
  std::map<Purpose, std::uint64_t> placed;
  std::map<const void *, Reach> reaches;
  /// Amendment 5: known once every body is.
  std::optional<WholeObjects> wholes;
  llvm::SmallPtrSet<const clang::FunctionDecl *, 16> marked;

  // Types.
  [[nodiscard]] bool isOwner(clang::QualType type) const {
    return !type.isNull() && type->isPointerType() &&
           hasAnnotation(annotationsOf(type, ast), OwnedAnnotation);
  }
  enum class Path : std::uint8_t { Owned, Constant, Reference };
  struct Seen {
    std::set<std::pair<const clang::RecordDecl *, Path>> records;
  };
  /// Calls `visit` with `pointee`, and with each struct that what a pointer to
  /// it points to may be a part of.
  template <typename VisitT>
  void eachWhole(clang::QualType pointee, VisitT visit) const {
    visit(pointee);
    if (wholes)
      for (clang::QualType larger : wholes->of(elementOf(pointee, ast))) {
        if (pointee.isConstQualified())
          larger.addConst();
        visit(larger);
      }
  }
  /// `blockTypes` of what a pointer to a `pointee` points to.
  [[nodiscard]] TypeSet typesAt(clang::QualType pointee) const {
    TypeSet types;
    eachWhole(pointee,
              [&](clang::QualType each) { types.add(blockTypes(each, ast)); });
    return types;
  }
  void reachFrom(clang::QualType type, Path path, Reach &out, Seen &seen) const;
  void follow(clang::QualType pointer, Path path, Reach &out, Seen &seen) const;
  const Reach &reachOf(clang::QualType pointee);
  /// The types of the block of a `pointee` and of those below.
  [[nodiscard]] TypeSet blocksOf(clang::QualType pointee) {
    TypeSet blocks = {.bits = typeBit(pointee, ast)};
    blocks.add(reachOf(pointee.getUnqualifiedType()).owned);
    return blocks;
  }
  /// And all that they hold: what ends with them.
  [[nodiscard]] TypeSet treeOf(clang::QualType pointee) {
    TypeSet tree = typesAt(pointee);
    tree.add(reachOf(pointee.getUnqualifiedType()).below);
    return tree;
  }
  [[nodiscard]] std::uint64_t insideOf(clang::QualType type,
                                       unsigned depth = 0) const;
  [[nodiscard]] bool holdsPointer(clang::QualType type,
                                  unsigned depth = 0) const;

  // Origins.
  using Visiting = llvm::SmallPtrSet<const clang::VarDecl *, 8>;
  Origin placeOrigin(const Body &body, const clang::Expr *place,
                     Visiting &visiting);
  Origin valueOrigin(const Body &body, const clang::Expr *value,
                     Visiting &visiting);
  Origin variableOrigin(const Body &body, const clang::VarDecl &variable,
                        Visiting &visiting);
  Origin callOrigin(const Body &body, const clang::CallExpr &call,
                    Visiting &visiting);
  [[nodiscard]] bool unexpected(const Body &body, const Origin &from) const;
  /// Whether an object of `type`, or a block below it that its owners lead to,
  /// is of an aliased struct.
  [[nodiscard]] bool leadsToAliased(clang::QualType type) const;
  [[nodiscard]] bool isGiven(clang::QualType type) const;
  /// Whether an object of type `larger` may have what a pointer to a `part`
  /// points to as a part.
  [[nodiscard]] bool widens(clang::QualType part,
                            clang::QualType larger) const {
    return wholes && !part.isNull() && !larger.isNull() &&
           llvm::is_contained(wholes->of(part),
                              larger.getCanonicalType().getUnqualifiedType());
  }
  /// The variable that holds `place` by value (null: none); and if it is a
  /// local struct or array.
  [[nodiscard]] const clang::VarDecl *holderOf(const clang::Expr *place) const;
  [[nodiscard]] const clang::VarDecl *localOf(const clang::Expr *place) const;
  /// Whether the rules of ownership follow a pointer from `origin`, and no
  /// other path leads there but from the same variable.
  [[nodiscard]] static bool follows(const Body &body, const Origin &origin) {
    return !origin.reference && origin.globals.empty() &&
           llvm::none_of(origin.locals, [&](const clang::VarDecl *local) {
             return body.escaped.contains(local) || body.shared.contains(local);
           });
  }
  Origin originOf(const Body &body, const clang::Expr *value) {
    Visiting visiting;
    return valueOrigin(body, value, visiting);
  }
  Origin originOf(const Body &body, const clang::VarDecl &variable) {
    Visiting visiting;
    return variableOrigin(body, variable, visiting);
  }

  // Operations.
  [[nodiscard]] const clang::FunctionDecl *
  definitionOf(const clang::FunctionDecl *callee) const;
  Change changeOf(const Body &body, const clang::Expr &operation);
  Change callChange(const Body &body, const clang::CallExpr &call);
  Facts factsOf(const Body &body);
  void findEscaped(Body &body);
  void findShared(Body &body);
  [[nodiscard]] static Visiting sameAs(const Body &body,
                                       const clang::Expr *value);
  [[nodiscard]] bool keeps(const clang::CallExpr &call, unsigned index);
  [[nodiscard]] bool mayKeep(const clang::CallExpr &call, unsigned index);
  [[nodiscard]] std::uint64_t
  keptIn(clang::QualType type,
         llvm::SmallPtrSetImpl<const clang::RecordDecl *> &seen) const;
  /// §5: whether what `call` runs may read an owner of a `pointee` that no
  /// owner it is given owns.
  [[nodiscard]] bool mayRead(const clang::CallExpr &call,
                             const clang::Type *pointee);
  using Walked = DeclSet<std::pair<const clang::RecordDecl *, bool>>;
  [[nodiscard]] bool ownerIn(clang::QualType type, const clang::Type *pointee,
                             bool owned, Walked &seen) const;
  void decideLeft();

  // Marks.
  void collect(Body &body);
  void order(Body &body);
  void givenUp(Body &body) const;
  [[nodiscard]] bool borrows(const clang::CallExpr &call, unsigned index) const;
  using Held = SafeUnit::Unfollowed;
  Held heldDuring(const Body &body, const clang::CallExpr &call);
  void reachable();
};

//===----------------------------------------------------------------------===//
// Types
//===----------------------------------------------------------------------===//

/// The name of a type that counts for its bit: the same in each unit, and for
/// types that may alias one another.
static std::string bitName(clang::QualType type, const clang::ASTContext &ast) {
  type = type.getCanonicalType();
  if (const clang::ArrayType *array = ast.getAsArrayType(type))
    return bitName(array->getElementType(), ast);
  if (type->isFunctionType())
    return "()";
  if (type->isAnyPointerType())
    return bitName(type->getPointeeType(), ast) + "*";
  if (const clang::RecordDecl *record = type->getAsRecordDecl()) {
    const clang::TypedefNameDecl *alias = record->getTypedefNameForAnonDecl();
    // (One declared inside another has none.)
    return "struct " +
           (alias != nullptr ? alias->getName() : record->getName()).str();
  }
  if (type->isVoidType() || type->isIncompleteType())
    return "void";
  if (isCharacter(type.getTypePtr()))
    return "char";
  return (type->isRealFloatingType() ? "float" : "int") +
         std::to_string(ast.getTypeSize(type));
}

std::uint64_t typeBit(clang::QualType type, const clang::ASTContext &ast) {
  type = elementOf(type, ast).getCanonicalType();
  if (type->isFunctionType())
    return 0;
  if (type->isVoidType())
    return TypeSet::All;
  // (Numbers are in most blocks, and pointers in many. Were their bits those of
  // structs too, a borrow of one such struct would hold every block.)
  const std::uint64_t hash = llvm::xxh3_64bits(bitName(type, ast));
  if (type->isRecordType())
    return std::uint64_t{1} << (16 + (hash % 47));
  if (type->isAnyPointerType())
    return std::uint64_t{1} << (8 + (hash % 8));
  if (isCharacter(type.getTypePtr()))
    return 1;
  const std::uint64_t size = std::min<std::uint64_t>(ast.getTypeSize(type), 64);
  return std::uint64_t{1} << (llvm::Log2_64(std::max<std::uint64_t>(size, 8)) -
                              2 + (type->isRealFloatingType() ? 3 : 0));
}

TypeSet blockTypes(clang::QualType type, const clang::ASTContext &ast) {
  type = elementOf(type, ast);
  TypeSet types = {.bits = typeBit(type, ast)};
  const clang::RecordDecl *record = type->getAsRecordDecl();
  if (record == nullptr)
    return types;
  const clang::RecordDecl *definition = record->getDefinition();
  if (definition == nullptr) {
    // (What it holds is with what it owns, for the unit that defines it.)
    if (!isSystems(*record, ast))
      types.below = types.bits;
    return types;
  }
  for (const clang::FieldDecl *field : definition->fields())
    types.add(blockTypes(field->getType(), ast));
  const auto *object = llvm::dyn_cast<clang::CXXRecordDecl>(definition);
  if (object == nullptr)
    return types;
  for (const clang::CXXBaseSpecifier &base : object->bases())
    types.add(blockTypes(base.getType(), ast));
  // (The library's room for a `T`, in a list's node: bytes.)
  if (const auto *room =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(object);
      room != nullptr && isSystems(*room, ast) && !room->field_empty() &&
      llvm::all_of(room->fields(), [&](const clang::FieldDecl *field) {
        return isCharacter(
            elementOf(field->getType(), ast).getCanonicalType().getTypePtr());
      }))
    for (const clang::TemplateArgument &argument :
         room->getTemplateArgs().asArray())
      if (argument.getKind() == clang::TemplateArgument::Type)
        types.add(blockTypes(argument.getAsType(), ast));
  return types;
}

/// Adds the bits of `type`, and of what an object of it owns.
static void addOwned(clang::QualType type, const clang::ASTContext &ast,
                     llvm::SmallPtrSetImpl<const clang::RecordDecl *> &seen,
                     std::uint64_t &bits) {
  type = elementOf(type, ast).getCanonicalType();
  bits |= typeBit(type, ast);
  const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
  if (record == nullptr)
    return;
  // (An object of an aliased class always waits: RFC 0068 §1.)
  if (CxxKinds::aliased(record))
    return;
  const clang::CXXRecordDecl *definition = record->getDefinition();
  // (What a class derived from it owns is not known.)
  if (definition == nullptr ||
      (definition->isPolymorphic() && !definition->isEffectivelyFinal())) {
    bits = TypeSet::All;
    return;
  }
  if (bits == TypeSet::All || !seen.insert(definition).second)
    return;
  bits |= blockTypes(type, ast).bits;
  const bool library = isSystems(*definition, ast);
  for (const clang::CXXBaseSpecifier &base : definition->bases())
    addOwned(base.getType(), ast, seen, bits);
  for (const clang::FieldDecl *field : definition->fields()) {
    const clang::QualType held = elementOf(field->getType(), ast);
    // (A pointer of the library's owns what it leads to; one of the program's
    // is a reference: RFC 0058.)
    if (held->isAnyPointerType()) {
      if (library && !held->isFunctionPointerType())
        addOwned(held->getPointeeType(), ast, seen, bits);
    } else if (!held->isReferenceType()) {
      addOwned(held, ast, seen, bits);
    }
  }
  if (const auto *specialization =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(definition);
      specialization != nullptr && library)
    for (const clang::QualType argument :
         CxxKinds::typeArguments(*specialization))
      if (argument->isObjectType() && !argument->isPointerType())
        addOwned(argument, ast, seen, bits);
}

std::uint64_t ownedTypes(clang::QualType type, const clang::ASTContext &ast) {
  llvm::SmallPtrSet<const clang::RecordDecl *, 16> seen;
  std::uint64_t bits = 0;
  addOwned(type.getNonReferenceType(), ast, seen, bits);
  return bits & ~TypeSet::HoldsAliased;
}

/// Those of `blockTypes` that have a pointer in them.
static TypeSet leadingTypes(clang::QualType type,
                            const clang::ASTContext &ast) {
  type = elementOf(type, ast);
  if (type->isPointerType())
    return {.bits = typeBit(type, ast)};
  const clang::RecordDecl *record = type->getAsRecordDecl();
  if (record == nullptr || record->getDefinition() == nullptr)
    return record == nullptr ? TypeSet{} : blockTypes(type, ast);
  TypeSet types;
  for (const clang::FieldDecl *field : record->getDefinition()->fields())
    types.add(leadingTypes(field->getType(), ast));
  if (!types.empty())
    types.bits |= typeBit(type, ast);
  return types;
}

/// What the pointers in a `type` lead to, along `path`.
void UnfollowedChanges::Impl::reachFrom(clang::QualType type, Path path,
                                        Reach &out, Seen &seen) const {
  type = elementOf(type, ast);
  if (type->isPointerType()) {
    follow(type, path, out, seen);
    return;
  }
  const clang::RecordDecl *record = type->getAsRecordDecl();
  if (record == nullptr || isSystems(*record, ast))
    return;
  const clang::RecordDecl *definition = record->getDefinition();
  if (definition == nullptr) {
    // (What it owns and refers to, the unit that defines it says.)
    const std::uint64_t named = typeBit(type, ast);
    if (path == Path::Owned)
      out.owned.owned |= named;
    if (path != Path::Constant)
      (path == Path::Owned ? out.below : out.beyond).below |= named;
    if (path == Path::Owned)
      out.leading.below |= named;
    out.beyond.beyond |= named;
    return;
  }
  if (!seen.records.emplace(definition, path).second)
    return;
  for (const clang::FieldDecl *field : definition->fields())
    reachFrom(field->getType(), path, out, seen);
}

void UnfollowedChanges::Impl::follow(clang::QualType pointer, Path path,
                                     Reach &out, Seen &seen) const {
  const clang::QualType pointee = pointer->getPointeeType();
  if (pointee->isFunctionType())
    return;
  if (isOwner(pointer)) {
    if (path == Path::Owned) {
      out.owned.bits |= typeBit(pointee, ast);
      out.below.add(typesAt(pointee));
      eachWhole(pointee, [&](clang::QualType each) {
        out.leading.add(leadingTypes(each, ast));
      });
    } else if (path == Path::Reference) {
      out.beyond.add(typesAt(pointee));
    }
    eachWhole(pointee,
              [&](clang::QualType each) { reachFrom(each, path, out, seen); });
    return;
  }
  if (pointee->isVoidType()) {
    out.beyond.bits = TypeSet::All;
    return;
  }
  eachWhole(pointee, [&](clang::QualType each) {
    reachFrom(each,
              pointee.isConstQualified() ? Path::Constant : Path::Reference,
              out, seen);
  });
}

/// What a callee given a pointer to `pointee` may change.
const Reach &UnfollowedChanges::Impl::reachOf(clang::QualType pointee) {
  const auto [found, added] = reaches.try_emplace(pointee.getAsOpaquePtr());
  if (added) {
    Seen seen;
    Reach made;
    eachWhole(pointee, [&](clang::QualType each) {
      reachFrom(each, pointee.isConstQualified() ? Path::Constant : Path::Owned,
                made, seen);
    });
    found->second = made;
  }
  return found->second;
}

/// What the pointers in an object of `type`, by value, point to: those that
/// do not own it. (An owner's own block is its alone.)
std::uint64_t UnfollowedChanges::Impl::insideOf(clang::QualType type,
                                                unsigned depth) const {
  type = elementOf(type, ast);
  if (type->isPointerType())
    return isOwner(type) ? 0 : typeBit(type->getPointeeType(), ast);
  const clang::RecordDecl *record = type->getAsRecordDecl();
  if (record == nullptr || record->getDefinition() == nullptr || depth > 4 ||
      isSystems(*record, ast))
    return 0;
  std::uint64_t all = 0;
  for (const clang::FieldDecl *field : record->getDefinition()->fields())
    all |= insideOf(field->getType(), depth + 1);
  return all;
}

bool UnfollowedChanges::Impl::holdsPointer(clang::QualType type,
                                           unsigned depth) const {
  type = elementOf(type, ast);
  if (type->isPointerType())
    return !type->getPointeeType()->isFunctionType();
  const clang::RecordDecl *record = type->getAsRecordDecl();
  if (record == nullptr || record->getDefinition() == nullptr || depth > 4 ||
      isSystems(*record, ast))
    return false;
  return llvm::any_of(record->getDefinition()->fields(), [&](const auto *each) {
    return holdsPointer(each->getType(), depth + 1);
  });
}

//===----------------------------------------------------------------------===//
// Origins
//===----------------------------------------------------------------------===//

/// A pointer to anything.
static Origin unknown() {
  Origin origin;
  origin.reference = true;
  origin.block = true;
  return origin;
}

/// Where the memory that `place` names is reached from.
Origin UnfollowedChanges::Impl::placeOrigin(const Body &body,
                                            const clang::Expr *place,
                                            Visiting &visiting) {
  const clang::Expr *e = place->IgnoreParens();
  const auto behind = [&](const clang::Expr *pointer) {
    Origin origin = valueOrigin(body, pointer, visiting);
    origin.aliased = origin.aliased || refersToAliased(pointer->getType(), ast);
    return origin;
  };
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
    return member->isArrow() ? behind(member->getBase())
                             : placeOrigin(body, member->getBase(), visiting);
  if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
    return behind(element->getBase());
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
      unary != nullptr && unary->getOpcode() == clang::UO_Deref)
    return behind(unary->getSubExpr());
  if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
    Origin origin;
    const auto *variable = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (variable == nullptr)
      return origin;
    if (variable->hasLocalStorage())
      origin.locals.insert(variable);
    else
      origin.globals.insert(variable->getCanonicalDecl());
    return origin;
  }
  if (llvm::isa<clang::CompoundLiteralExpr, clang::StringLiteral>(e))
    return {};
  // (A struct a call returned.)
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e))
    return callOrigin(body, *call, visiting);
  return e->isPRValue() ? Origin{} : unknown();
}

const clang::VarDecl *
UnfollowedChanges::Impl::localOf(const clang::Expr *place) const {
  const clang::VarDecl *variable = holderOf(place);
  return variable != nullptr && variable->hasLocalStorage() &&
                 !variable->getType()->isPointerType()
             ? variable
             : nullptr;
}

const clang::VarDecl *
UnfollowedChanges::Impl::holderOf(const clang::Expr *place) const {
  while (true) {
    place = place->IgnoreParens();
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(place);
        member != nullptr && !member->isArrow()) {
      place = member->getBase();
      continue;
    }
    if (const auto *element =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(place)) {
      const clang::Expr *base = element->getBase()->IgnoreParenImpCasts();
      if (ast.getAsArrayType(base->getType()) == nullptr)
        return nullptr;
      place = base;
      continue;
    }
    return variableIn(place);
  }
}

/// Where the block a pointer variable points to is reached from (the pointers
/// in it, a struct or an array).
Origin UnfollowedChanges::Impl::variableOrigin(const Body &body,
                                               const clang::VarDecl &variable,
                                               Visiting &visiting) {
  Origin origin;
  if (!variable.hasLocalStorage()) {
    origin.globals.insert(variable.getCanonicalDecl());
    origin.reference = !isOwner(variable.getType());
    origin.block = true;
    return origin;
  }
  if (!visiting.insert(&variable).second)
    return origin;
  origin.locals.insert(&variable);
  if (const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(&variable)) {
    origin.parameters.insert(parameter->getFunctionScopeIndex());
    // (`main`'s are the process's.)
    origin.block = !body.function->isMain();
    if (parameter->getType()->isVoidPointerType())
      origin.was = TypeSet::All;
  }
  // (`take(&p)`: whatever the callee puts there.)
  if (body.addressed.contains(&variable)) {
    origin.block = true;
    origin.reference = !isOwner(variable.getType());
  }
  // (In a struct or an array: what else may have filled it.)
  if (body.filled.contains(&variable) ||
      (!variable.getType()->isPointerType() &&
       llvm::isa<clang::ParmVarDecl>(variable)))
    origin.reference = true;
  if (const auto values = body.values.find(&variable);
      values != body.values.end())
    for (const clang::Expr *value : values->second)
      origin.add(valueOrigin(body, value, visiting));
  return origin;
}

/// Where the block that `value` points to is reached from.
Origin UnfollowedChanges::Impl::valueOrigin(const Body &body,
                                            const clang::Expr *value,
                                            Visiting &visiting) {
  Origin origin;
  const clang::Expr *e = value->IgnoreParens();
  if (e->isNullPointerConstant(ast, clang::Expr::NPC_ValueDependentIsNotNull))
    return origin;
  if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e)) {
    const clang::Expr *inner = cast->getSubExpr();
    switch (cast->getCastKind()) {
    case clang::CK_ArrayToPointerDecay:
      return placeOrigin(body, inner, visiting);
    case clang::CK_FunctionToPointerDecay:
    case clang::CK_NullToPointer:
      return origin;
    case clang::CK_LValueToRValue: {
      if (const clang::VarDecl *variable = variableIn(inner))
        return variableOrigin(body, *variable, visiting);
      // What a struct or an array refers to was marked as it was stored
      // (RFC 0058): only what an owner owns is held. (In a local one: what
      // was put there.)
      const bool owner = isOwner(inner->getType());
      const clang::VarDecl *local = owner ? nullptr : localOf(inner);
      origin = local != nullptr ? variableOrigin(body, *local, visiting)
                                : placeOrigin(body, inner, visiting);
      origin.was = 0;
      origin.block = owner;
      origin.reference = origin.reference || (local == nullptr && !owner);
      return origin;
    }
    case clang::CK_IntegralToPointer:
      return unknown();
    default:
      origin = valueOrigin(body, inner, visiting);
      // RFC 0062 amendment 3: an object of the type is there, which the program
      // asks: the block holds the type, or, if that has no pointer, bytes.
      if (const auto conversion = checkedConversion(*cast, ast);
          conversion && conversion->form == Conversion::Form::Void &&
          conversion->target->isRecordType())
        origin.was = pointersInside(conversion->target) ||
                             conversion->target->isIncompleteType()
                         ? 0
                         : typeBit(ast.CharTy, ast);
      // (A `void *` is what was converted to it.)
      if (cast->getType()->isPointerType() &&
          inner->getType()->isPointerType() &&
          !inner->getType()->isVoidPointerType() &&
          !inner->getType()->isFunctionPointerType() &&
          typeBit(cast->getType()->getPointeeType(), ast) !=
              typeBit(inner->getType()->getPointeeType(), ast))
        origin.was |= typeBit(inner->getType()->getPointeeType(), ast);
      origin.widened = origin.widened || leavesMember(*cast) ||
                       (cast->getType()->isPointerType() &&
                        inner->getType()->isPointerType() &&
                        widens(inner->getType()->getPointeeType(),
                               cast->getType()->getPointeeType()));
      return origin;
    }
  }
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e)) {
    if (unary->getOpcode() == clang::UO_AddrOf)
      return placeOrigin(body, unary->getSubExpr(), visiting);
    if (unary->isIncrementDecrementOp()) {
      if (const clang::VarDecl *variable = variableIn(unary->getSubExpr()))
        return variableOrigin(body, *variable, visiting);
      return unknown();
    }
    return valueOrigin(body, unary->getSubExpr(), visiting);
  }
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e)) {
    if (binary->isAssignmentOp() && binary->getOpcode() != clang::BO_Assign) {
      const clang::VarDecl *variable = variableIn(binary->getLHS());
      if (variable != nullptr)
        return variableOrigin(body, *variable, visiting);
      return unknown();
    }
    if (binary->getOpcode() == clang::BO_Comma ||
        binary->getOpcode() == clang::BO_Assign)
      return valueOrigin(body, binary->getRHS(), visiting);
    return valueOrigin(body,
                       binary->getLHS()->getType()->isPointerType()
                           ? binary->getLHS()
                           : binary->getRHS(),
                       visiting);
  }
  if (const auto *choice =
          llvm::dyn_cast<clang::AbstractConditionalOperator>(e)) {
    origin = valueOrigin(body, choice->getTrueExpr(), visiting);
    origin.add(valueOrigin(body, choice->getFalseExpr(), visiting));
    return origin;
  }
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e))
    return callOrigin(body, *call, visiting);
  return llvm::isa<clang::StringLiteral, clang::CompoundLiteralExpr>(e)
             ? origin
             : unknown();
}

bool UnfollowedChanges::Impl::leadsToAliased(clang::QualType type) const {
  llvm::SmallPtrSet<const clang::RecordDecl *, 8> seen;
  llvm::SmallVector<clang::QualType, 8> left = {type};
  while (!left.empty()) {
    clang::QualType next = left.pop_back_val();
    if (next.isNull())
      continue;
    next = elementOf(next, ast);
    if (isOwner(next)) {
      left.push_back(next->getPointeeType());
      continue;
    }
    if (holdsAliased(next, ast))
      return true;
    const clang::RecordDecl *record = next->getAsRecordDecl();
    // (Amendment 10: the file that defines it may say so; no caller holds what
    // it owns then.)
    if (record != nullptr && record->getDefinition() == nullptr &&
        !isSystems(*record, ast))
      return true;
    if (record == nullptr || !seen.insert(record->getDefinition()).second)
      continue;
    for (const clang::FieldDecl *field : record->getDefinition()->fields())
      left.push_back(field->getType());
  }
  return false;
}

/// Where what a call returned leads from.
Origin UnfollowedChanges::Impl::callOrigin(const Body &body,
                                           const clang::CallExpr &call,
                                           Visiting &visiting) {
  Origin origin;
  origin.block = true;
  const clang::FunctionDecl *callee = call.getDirectCallee();
  const core::LibraryMatch row = rowOf(call);
  if (isOwner(call.getType()) || (row.entry != nullptr && row.entry->owned))
    return origin;
  const TypeSet result = {
      .bits = call.getType()->isPointerType()
                  ? typeBit(call.getType()->getPointeeType(), ast)
                  : insideOf(call.getType())};
  // From an argument: into what it owns, or, where the types say that there
  // is another way, maybe through a reference.
  const auto through = [&](unsigned index) {
    const clang::Expr *argument = call.getArg(index);
    if (!argument->getType()->isPointerType())
      return;
    Origin from = valueOrigin(body, argument, visiting);
    // (Null points to nothing.)
    if (const clang::QualType given = givenPointee(argument, ast);
        row.entry == nullptr && !given.isNull() && !given->isFunctionType() &&
        result.meets(reachOf(given.getUnqualifiedType()).beyond))
      from.reference = true;
    from.widened = from.widened || widens(givenPointee(argument, ast),
                                          call.getType()->isPointerType()
                                              ? call.getType()->getPointeeType()
                                              : clang::QualType());
    from.aliased = from.aliased || leadsToAliased(givenPointee(argument, ast));
    origin.add(from);
  };
  if (const clang::FunctionDecl *definition = definitionOf(callee)) {
    const Origin &made = facts[definition].result;
    origin.reference = made.reference;
    origin.block = made.block;
    origin.was = made.was;
    origin.widened = made.widened;
    origin.aliased = made.aliased;
    origin.globals = made.globals;
    for (const unsigned index : made.parameters)
      if (index < call.getNumArgs() &&
          call.getArg(index)->getType()->isPointerType())
        origin.add(valueOrigin(body, call.getArg(index), visiting));
    return origin;
  }
  bool said = false;
  for (unsigned i = 0; i < call.getNumArgs(); ++i)
    if (resultPointsInto(call, i)) {
      through(i);
      said = true;
    }
  if (said || row.entry != nullptr)
    return origin;
  for (const clang::Expr *argument : call.arguments()) {
    const clang::QualType given = givenPointee(argument, ast);
    if (given.isNull() || given->isFunctionType())
      continue;
    if (result.meets(treeOf(given)) ||
        result.meets(reachOf(given.getUnqualifiedType()).beyond))
      origin.add(valueOrigin(body, argument, visiting));
  }
  origin.reference = true;
  if (call.getType()->isVoidPointerType())
    origin.was = TypeSet::All;
  return origin;
}

/// Whether what changes is what no caller expects to: below a pointer to const,
/// since the type says it stays; or in the rest of an object that the function
/// was given a part of, or found by one (amendment 6). An owner that it was
/// given is its own.
bool UnfollowedChanges::Impl::unexpected(const Body &body,
                                         const Origin &from) const {
  if (from.widened && (from.reference || !from.globals.empty()))
    return true;
  return llvm::any_of(from.parameters, [&](unsigned index) {
    const clang::QualType type = body.function->getParamDecl(index)->getType();
    return type->isPointerType() &&
           (type->getPointeeType().isConstQualified() ||
            (from.widened && !isOwner(type)));
  });
}

//===----------------------------------------------------------------------===//
// Operations
//===----------------------------------------------------------------------===//

const clang::FunctionDecl *
UnfollowedChanges::Impl::definitionOf(const clang::FunctionDecl *callee) const {
  if (!whole || callee == nullptr)
    return nullptr;
  const clang::FunctionDecl *definition = callee->getDefinition();
  if (definition == nullptr || definition->isWeak() ||
      !bodies.contains(definition))
    return nullptr;
  return definition;
}

/// The declared type of parameter `index`, or the argument's own (no owner).
static clang::QualType parameterOf(const clang::CallExpr &call,
                                   unsigned index) {
  if (const clang::FunctionDecl *callee = call.getDirectCallee();
      callee != nullptr && index < callee->getNumParams())
    return callee->getParamDecl(index)->getType();
  clang::QualType type = call.getCallee()->getType();
  if (type->isPointerType())
    type = type->getPointeeType();
  if (const auto *prototype = type->getAs<clang::FunctionProtoType>();
      prototype != nullptr && index < prototype->getNumParams())
    return prototype->getParamType(index);
  return call.getArg(index)->getType().getCanonicalType();
}

/// Whether an argument for a parameter of `type` is given up, with what it
/// owns: an owner, or a struct that is not lent.
bool UnfollowedChanges::Impl::isGiven(clang::QualType type) const {
  return isOwner(type) ||
         (type->isRecordType() &&
          !hasAnnotation(annotationsOf(type, ast), BorrowedAnnotation));
}

Change UnfollowedChanges::Impl::callChange(const Body &body,
                                           const clang::CallExpr &call) {
  Change change;
  const clang::FunctionDecl *callee = call.getDirectCallee();
  const core::LibraryMatch row = rowOf(call);
  const bool library =
      row.entry != nullptr ||
      (callee != nullptr &&
       (callee->getBuiltinID() != 0 || callee->isImplicit() ||
        ast.getSourceManager().isInSystemHeader(callee->getLocation())));
  const clang::FunctionDecl *definition = definitionOf(callee);
  const auto beyond = [&](const TypeSet &types) {
    return definition == nullptr ? types
                                 : types.within(facts[definition].unfollowed);
  };
  // What the library calls back.
  bool callback = false;
  if (library)
    for (const clang::Expr *argument : call.arguments()) {
      const clang::QualType type = argument->getType();
      if (!type->isFunctionPointerType() ||
          argument->isNullPointerConstant(
              ast, clang::Expr::NPC_ValueDependentIsNotNull))
        continue;
      const auto *named =
          llvm::dyn_cast<clang::DeclRefExpr>(argument->IgnoreParenCasts());
      const clang::FunctionDecl *given =
          named == nullptr
              ? nullptr
              : llvm::dyn_cast<clang::FunctionDecl>(named->getDecl());
      if (const clang::FunctionDecl *known = definitionOf(given)) {
        const Facts &made = facts[known];
        change.back.add(made.unfollowed);
        change.globals = change.globals || made.globals;
        callback = callback || !made.parameters.empty();
      } else {
        change.globals = true;
        callback = true;
      }
    }
  for (unsigned i = 0; i < call.getNumArgs(); ++i) {
    const clang::Expr *argument = call.getArg(i);
    const clang::QualType type = parameterOf(call, i);
    clang::QualType pointee = givenPointee(argument, ast);
    if ((pointee.isNull() || pointee->isVoidType()) && type->isPointerType())
      pointee = type->getPointeeType();
    const int at = row.entry == nullptr ? -1 : row.rowArgument(i);
    const core::LibraryParam *param =
        at < 0 ? nullptr : row.entry->param(static_cast<unsigned>(at));
    // A block given up.
    if (isOwner(type) ||
        (param != nullptr &&
         param->effect != core::LibraryParam::Effect::Borrow)) {
      if (!pointee.isNull())
        change.at.push_back(
            {.from = originOf(body, argument),
             .types = library ? typesAt(pointee) : treeOf(pointee),
             .blocks = library ? TypeSet{.bits = typeBit(pointee, ast)}
                               : blocksOf(pointee),
             .beyond = {},
             .argument = static_cast<int>(i),
             .given = true});
      continue;
    }
    if (param != nullptr && param->owner) {
      if (!pointee.isNull())
        change.at.push_back({.from = originOf(body, argument),
                             .types = reachOf(pointee).below,
                             .blocks = reachOf(pointee).owned,
                             .beyond = {},
                             .argument = static_cast<int>(i)});
      continue;
    }
    if (library && !callback)
      continue;
    if (type->isRecordType()) {
      const Reach &reach = reachOf(type.getUnqualifiedType());
      Visiting visiting;
      const Origin from =
          placeOrigin(body, argument->IgnoreParenImpCasts(), visiting);
      change.at.push_back({.from = from,
                           .types = reach.below,
                           .blocks = reach.owned,
                           .beyond = beyond(reach.beyond),
                           .argument = static_cast<int>(i),
                           .given = isGiven(type)});
      continue;
    }
    if (pointee.isNull() || !type->isPointerType() ||
        argument->isNullPointerConstant(
            ast, clang::Expr::NPC_ValueDependentIsNotNull))
      continue;
    if (type->getPointeeType().isConstQualified())
      pointee = pointee.withConst();
    const Reach &reach = reachOf(pointee);
    const bool changes =
        definition == nullptr || facts[definition].parameters.contains(i);
    ChangedAt changed = {.from = {},
                         .types = changes ? reach.below : TypeSet{},
                         .blocks = changes ? reach.owned : TypeSet{},
                         .beyond = beyond(reach.beyond),
                         .argument = static_cast<int>(i)};
    if (changed.types.empty() && changed.beyond.empty())
      continue;
    changed.from = originOf(body, argument);
    change.at.push_back(std::move(changed));
  }
  if (!library)
    change.globals = definition == nullptr || facts[definition].globals;
  return change;
}

Change UnfollowedChanges::Impl::changeOf(const Body &body,
                                         const clang::Expr &operation) {
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(&operation))
    return callChange(body, *call);
  Change change;
  const clang::Expr *place = nullptr;
  if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(&operation))
    place = assign->getLHS();
  else if (const auto *load = llvm::dyn_cast<clang::CastExpr>(&operation))
    place = load->getSubExpr();
  if (place == nullptr)
    return change;
  Visiting visiting;
  const clang::QualType type = place->getType();
  change.at.push_back({.from = placeOrigin(body, place, visiting),
                       .types = type->isPointerType()
                                    ? treeOf(type->getPointeeType())
                                    : reachOf(type.getUnqualifiedType()).below,
                       .blocks = type->isPointerType()
                                     ? blocksOf(type->getPointeeType())
                                     : reachOf(type.getUnqualifiedType()).owned,
                       .beyond = {},
                       .argument = -1});
  return change;
}

/// What the callers of a function are to know of it.
Facts UnfollowedChanges::Impl::factsOf(const Body &body) {
  Facts out;
  const auto changed = [&](const ChangedAt &at) {
    if (at.from.reference)
      out.unfollowed.add(at.types);
    out.unfollowed.add(at.beyond);
    if (at.types.empty())
      return;
    out.globals = out.globals || !at.from.globals.empty();
    out.parameters.insert(at.from.parameters.begin(), at.from.parameters.end());
  };
  out.named = body.globals;
  out.reads = body.reads;
  for (const clang::Expr *operation : body.operations) {
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(operation)) {
      if (const clang::FunctionDecl *known =
              definitionOf(call->getDirectCallee())) {
        const Facts &made = facts[known];
        out.named.insert(made.named.begin(), made.named.end());
        out.unknown = out.unknown || made.unknown;
        out.reads |= made.reads;
      } else {
        out.unknown = out.unknown || rowOf(*call).entry == nullptr;
      }
    }
    const Change change = changeOf(body, *operation);
    for (const ChangedAt &at : change.at)
      changed(at);
    out.unfollowed.add(change.back);
    out.globals = out.globals || change.globals;
  }
  for (const clang::Expr *returned : body.returned)
    out.result.add(originOf(body, returned));
  // (The caller's are others.)
  out.result.locals.clear();
  const auto kept = [&](const clang::Expr *value) {
    for (const clang::VarDecl *local : sameAs(body, value))
      if (const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(local))
        out.kept.insert(parameter->getFunctionScopeIndex());
  };
  for (const clang::Expr *operation : body.operations) {
    if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(operation)) {
      if (isOwner(assign->getLHS()->getType()))
        kept(assign->getRHS());
    } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(operation)) {
      for (unsigned i = 0; i < call->getNumArgs(); ++i)
        if (keeps(*call, i))
          kept(call->getArg(i));
    }
  }
  return out;
}

/// What the references that are found in an object of `type` point to, of the
/// types with a pointer in them: what a function given the object may keep
/// there and change something through.
std::uint64_t UnfollowedChanges::Impl::keptIn(
    clang::QualType type,
    llvm::SmallPtrSetImpl<const clang::RecordDecl *> &seen) const {
  type = elementOf(type, ast);
  if (type->isPointerType()) {
    const clang::QualType pointee = type->getPointeeType();
    if (pointee->isFunctionType())
      return 0;
    const bool leads =
        pointee->isVoidType() || !leadingTypes(pointee, ast).empty();
    std::uint64_t all = isOwner(type) || !leads ? 0 : typeBit(pointee, ast);
    eachWhole(pointee,
              [&](clang::QualType each) { all |= keptIn(each, seen); });
    return all;
  }
  const clang::RecordDecl *record = type->getAsRecordDecl();
  if (record == nullptr || isSystems(*record, ast))
    return 0;
  const clang::RecordDecl *definition = record->getDefinition();
  if (definition == nullptr)
    return TypeSet::All;
  if (!seen.insert(definition).second)
    return 0;
  std::uint64_t all = 0;
  for (const clang::FieldDecl *field : definition->fields())
    all |= keptIn(field->getType(), seen);
  return all;
}

/// Whether `call` may leave its argument `index`, or what is below it, in
/// what another argument leads to, where it is a way to change what the
/// argument owns. (A reference to text is none: amendment 4.)
bool UnfollowedChanges::Impl::mayKeep(const clang::CallExpr &call,
                                      unsigned index) {
  const core::LibraryMatch row = rowOf(call);
  if (row.entry != nullptr) {
    const int at = row.rowArgument(index);
    const core::LibraryParam *param =
        at < 0 ? nullptr : row.entry->param(static_cast<unsigned>(at));
    return param != nullptr && param->kept;
  }
  if (const clang::FunctionDecl *callee = call.getDirectCallee();
      callee != nullptr && index < callee->getNumParams() &&
      hasAnnotation(annotationsOf(callee->getParamDecl(index)->getType(), ast),
                    EscapesAnnotation))
    return true;
  const clang::QualType pointee = givenPointee(call.getArg(index), ast);
  if (pointee.isNull())
    return false;
  // (The argument itself is kept only if its type says so: `escape`.)
  const TypeSet &leading = reachOf(pointee.getUnqualifiedType()).leading;
  return llvm::any_of(llvm::seq(call.getNumArgs()), [&](unsigned other) {
    const clang::QualType into = givenPointee(call.getArg(other), ast);
    if (other == index || into.isNull() || into.isConstQualified())
      return false;
    llvm::SmallPtrSet<const clang::RecordDecl *, 8> seen;
    std::uint64_t kept = 0;
    eachWhole(into, [&](clang::QualType each) { kept |= keptIn(each, seen); });
    return leading.meets({.bits = kept});
  });
}

/// The locals that something else may lead to.
void UnfollowedChanges::Impl::findEscaped(Body &body) {
  body.escaped.clear();
  const auto escapes = [&](const clang::Expr *value) {
    const Origin from = originOf(body, value);
    body.escaped.insert(from.locals.begin(), from.locals.end());
  };
  for (const clang::Expr *stored : body.stored)
    escapes(stored);
  for (const clang::Expr *operation : body.operations)
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(operation))
      for (unsigned i = 0; i < call->getNumArgs(); ++i)
        // (What reads a block after it was given up: `findShared`.)
        if (!givenPointee(call->getArg(i), ast).isNull() &&
            !isOwner(parameterOf(*call, i)) && mayKeep(*call, i))
          escapes(call->getArg(i));
}

/// The locals that `value` is read from, and those they are copies of.
UnfollowedChanges::Impl::Visiting
UnfollowedChanges::Impl::sameAs(const Body &body, const clang::Expr *value) {
  Visiting same;
  llvm::SmallVector<const clang::Expr *, 4> left = {value};
  while (!left.empty()) {
    const clang::Expr *place = placeRead(left.pop_back_val());
    const clang::VarDecl *local =
        place == nullptr ? nullptr : variableIn(place);
    if (local == nullptr || !local->hasLocalStorage() ||
        !same.insert(local).second)
      continue;
    if (const auto values = body.values.find(local);
        values != body.values.end())
      left.append(values->second.begin(), values->second.end());
  }
  return same;
}

/// Whether `call` takes its argument `index` to store it below something else:
/// then alone may its caller still use the block (`owner-moved`).
bool UnfollowedChanges::Impl::keeps(const clang::CallExpr &call,
                                    unsigned index) {
  const clang::FunctionDecl *callee = call.getDirectCallee();
  if (callee == nullptr || rowOf(call).entry != nullptr ||
      index >= callee->getNumParams() || !isOwner(parameterOf(call, index)))
    return false;
  if (const clang::FunctionDecl *definition = definitionOf(callee))
    return facts[definition].kept.contains(index);
  return callee->getDefinition() != nullptr ||
         llvm::any_of(callee->redecls(), [&](const auto *each) {
           return hasAnnotation(
               annotationsOf(each->getParamDecl(index)->getType(), ast),
               EscapesAnnotation);
         });
}

/// Amendment 2: `tail->next = n; … n->value`, `add(list, n); … n->value`.
void UnfollowedChanges::Impl::findShared(Body &body) {
  body.shared.clear();
  for (const clang::Expr *operation : body.operations) {
    const auto live = body.live.find(operation);
    if (live == body.live.end() || live->second.empty())
      continue;
    const auto given = [&](const clang::Expr *value) {
      const Visiting same = sameAs(body, value);
      // (What points into the block, however it was made.)
      for (const clang::VarDecl *each : live->second)
        if (each->getType()->isPointerType() &&
            llvm::any_of(originOf(body, *each).locals,
                         [&](const clang::VarDecl *local) {
                           return same.contains(local);
                         }))
          body.shared.insert(each);
    };
    if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(operation)) {
      Visiting visiting;
      if (assign->getOpcode() == clang::BO_Assign &&
          isOwner(assign->getLHS()->getType()) &&
          placeOrigin(body, assign->getLHS(), visiting).reference)
        given(assign->getRHS());
    } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(operation)) {
      for (unsigned i = 0; i < call->getNumArgs(); ++i)
        if (keeps(*call, i))
          given(call->getArg(i));
    }
  }
}

//===----------------------------------------------------------------------===//
// A function's text
//===----------------------------------------------------------------------===//

void UnfollowedChanges::Impl::collect(Body &body) {
  const auto given = [&](const clang::VarDecl &variable,
                         const clang::Expr *value) {
    if (variable.getType()->isPointerType() ||
        insideOf(variable.getType()) != 0)
      body.values[&variable].push_back(value);
  };
  const auto holdsOwners = [&](clang::QualType type) {
    return type->isPointerType()
               ? isOwner(type)
               : type->isRecordType() &&
                     !reachOf(type.getUnqualifiedType()).below.empty();
  };
  const auto store = [&](const clang::Expr *value) {
    if (value->getType()->isPointerType() &&
        !value->getType()->isFunctionPointerType())
      body.stored.push_back(value);
  };
  // What it reads of the pointers in `place`.
  const auto reads = [&](const clang::Expr &place) {
    const clang::QualType type = place.getType();
    if (type->isPointerType())
      body.reads |= typeBit(type->getPointeeType(), ast);
    else if (holdsPointer(type))
      body.reads = TypeSet::All;
  };
  visitAll(body.function->getBody(), [&](const clang::Stmt &each) {
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(&each);
        cast != nullptr && cast->getCastKind() == clang::CK_LValueToRValue &&
        variableIn(cast->getSubExpr()) == nullptr)
      reads(*cast->getSubExpr());
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(&each)) {
      if (const auto *global = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
          global != nullptr && global->hasGlobalStorage())
        body.globals.insert(global);
      return;
    }
    if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(&each)) {
      for (const clang::Decl *one : declared->decls()) {
        const auto *variable = llvm::dyn_cast<clang::VarDecl>(one);
        if (variable == nullptr || !variable->hasInit())
          continue;
        if (!llvm::isa<clang::InitListExpr>(variable->getInit())) {
          given(*variable, variable->getInit());
          continue;
        }
        visitAll(variable->getInit(), [&](const clang::Stmt &inside) {
          if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(&inside))
            for (const clang::Expr *value : list->inits())
              if (value != nullptr && !llvm::isa<clang::InitListExpr>(value) &&
                  !llvm::isa<clang::ImplicitValueInitExpr>(value) &&
                  holdsPointer(value->getType()))
                given(*variable, value);
        });
      }
      return;
    }
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(&each)) {
      for (const clang::Expr *value : list->inits())
        if (value != nullptr)
          store(value);
      return;
    }
    if (const auto *returned = llvm::dyn_cast<clang::ReturnStmt>(&each)) {
      if (returned->getRetValue() != nullptr &&
          returned->getRetValue()->getType()->isPointerType())
        body.returned.push_back(returned->getRetValue());
      return;
    }
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(&each)) {
      if (const clang::VarDecl *variable = variableIn(unary->getSubExpr());
          variable != nullptr && unary->getOpcode() == clang::UO_AddrOf)
        body.addressed.insert(variable);
      return;
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(&each)) {
      if (!binary->isAssignmentOp())
        return;
      const clang::VarDecl *variable = variableIn(binary->getLHS());
      const bool local = variable != nullptr && variable->hasLocalStorage();
      if (binary->getOpcode() == clang::BO_Assign) {
        if (local)
          given(*variable, binary->getRHS());
        else if (const clang::VarDecl *holder = localOf(binary->getLHS());
                 holder != nullptr && holdsPointer(binary->getType()))
          given(*holder, binary->getRHS());
        if (local)
          return;
        if (!isOwner(binary->getLHS()->getType()))
          store(binary->getRHS());
      }
      if (holdsOwners(binary->getLHS()->getType()))
        body.operations.push_back(binary);
      return;
    }
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(&each)) {
      // (A copy of a struct takes its owners; one of a local is no change
      // that another function sees.)
      if (cast->getCastKind() == clang::CK_LValueToRValue &&
          cast->getType()->isRecordType() && holdsOwners(cast->getType()) &&
          variableIn(cast->getSubExpr()) == nullptr)
        body.operations.push_back(cast);
      return;
    }
    const auto *call = llvm::dyn_cast<clang::CallExpr>(&each);
    if (call == nullptr)
      return;
    body.operations.push_back(call);
    // (The library copies what it is given: `memcpy(&kept, b, sizeof *b)`.)
    if (rowOf(*call).entry != nullptr)
      for (const clang::Expr *argument : call->arguments())
        if (const clang::QualType pointee = givenPointee(argument, ast);
            !pointee.isNull() && !pointee->isFunctionType() &&
            (pointee->isVoidType() || holdsPointer(pointee)))
          body.reads = TypeSet::All;
    // (A local struct it may fill, with what the others lead to.)
    for (const clang::Expr *argument : call->arguments()) {
      const clang::Expr *bare = argument->IgnoreParenCasts();
      if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(bare);
          unary != nullptr && unary->getOpcode() == clang::UO_AddrOf)
        bare = unary->getSubExpr();
      else if (ast.getAsArrayType(bare->getType()) == nullptr)
        continue;
      const clang::VarDecl *filled = localOf(bare);
      const clang::QualType taken = argument->getType();
      if (filled == nullptr || insideOf(filled->getType()) == 0 ||
          (taken->isPointerType() &&
           taken->getPointeeType().isConstQualified()))
        continue;
      body.filled.insert(filled);
    }
  });
}

/// The locals that are read after each operation, and the values of its
/// expression that were made before it.
void UnfollowedChanges::Impl::order(Body &body) {
  llvm::SmallPtrSet<const clang::Stmt *, 16> wanted;
  for (const clang::Expr *operation : body.operations)
    wanted.insert(operation);
  if (wanted.empty())
    return;
  const auto holds = [&](const clang::VarDecl *variable) {
    return variable != nullptr && variable->hasLocalStorage() &&
           holdsPointer(variable->getType());
  };
  clang::CFG::BuildOptions options;
  options.setAllAlwaysAdd();
  const std::unique_ptr<clang::CFG> graph = clang::CFG::buildCFG(
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
      body.function, const_cast<clang::Stmt *>(body.function->getBody()), &ast,
      options);
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
  const clang::ParentMap parents(
      const_cast<clang::Stmt *>(body.function->getBody()));
  using Variables = DeclSet<const clang::VarDecl *>;
  Variables always;
  for (const clang::VarDecl *variable : body.addressed)
    if (holds(variable))
      always.insert(variable);
  // Before `statement`, from what is read after it.
  const auto back = [&](const clang::Stmt &statement, Variables &live) {
    if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(&statement)) {
      for (const clang::Decl *one : declared->decls())
        if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(one))
          live.erase(variable);
    } else if (const auto *assign =
                   llvm::dyn_cast<clang::BinaryOperator>(&statement);
               assign != nullptr && assign->getOpcode() == clang::BO_Assign) {
      live.erase(variableIn(assign->getLHS()));
    } else if (const auto *named =
                   llvm::dyn_cast<clang::DeclRefExpr>(&statement)) {
      const auto *variable = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
      const auto *above = llvm::dyn_cast_or_null<clang::BinaryOperator>(
          parents.getParentIgnoreParens(named));
      const bool assigned = above != nullptr &&
                            above->getOpcode() == clang::BO_Assign &&
                            variableIn(above->getLHS()) == variable &&
                            above->getLHS()->IgnoreParens() == named;
      if (holds(variable) && !assigned)
        live.insert(variable);
    }
  };
  if (graph == nullptr) {
    // (No graph: every local may be read.)
    Variables every = always;
    visitAll(body.function->getBody(), [&](const clang::Stmt &each) {
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(&each))
        if (const auto *variable =
                llvm::dyn_cast<clang::VarDecl>(named->getDecl());
            holds(variable))
          every.insert(variable);
    });
    for (const clang::Expr *operation : body.operations)
      body.live[operation].assign(every.begin(), every.end());
  } else {
    std::vector<Variables> before(graph->getNumBlockIDs());
    const auto through = [&](const clang::CFGBlock &block, bool last) {
      Variables live = always;
      for (const clang::CFGBlock::AdjacentBlock &next : block.succs())
        if (next.getReachableBlock() != nullptr)
          live.insert(before[next->getBlockID()].begin(),
                      before[next->getBlockID()].end());
      for (const clang::CFGElement &element :
           llvm::make_range(block.rbegin(), block.rend())) {
        const std::optional<clang::CFGStmt> statement =
            element.getAs<clang::CFGStmt>();
        if (!statement)
          continue;
        const clang::Stmt *at = statement->getStmt();
        if (last && wanted.contains(at)) {
          std::vector<const clang::VarDecl *> &found =
              body.live[llvm::cast<clang::Expr>(at)];
          found.assign(live.begin(), live.end());
        }
        back(*at, live);
      }
      return live;
    };
    for (bool more = true; more;) {
      more = false;
      for (const clang::CFGBlock *block :
           llvm::make_range(graph->begin(), graph->end())) {
        Variables live = through(*block, false);
        Variables &known = before[block->getBlockID()];
        if (live != known) {
          known = std::move(live);
          more = true;
        }
      }
    }
    for (const clang::CFGBlock *block :
         llvm::make_range(graph->begin(), graph->end()))
      (void)through(*block, true);
  }
  // The other operands of what the operation is part of.
  const auto operand = [&](const clang::Expr *operation,
                           const clang::Expr *value) {
    if (value == nullptr || !value->getType()->isPointerType() ||
        value->getType()->isFunctionPointerType() ||
        value->isNullPointerConstant(ast,
                                     clang::Expr::NPC_ValueDependentIsNotNull))
      return;
    const clang::Expr *bare = value->IgnoreParenCasts();
    if (const clang::VarDecl *variable = variableIn(bare)) {
      std::vector<const clang::VarDecl *> &live = body.live[operation];
      if (holds(variable) && !llvm::is_contained(live, variable))
        live.push_back(variable);
      return;
    }
    if (!llvm::isa<clang::StringLiteral>(bare))
      body.pending[operation].push_back(value);
  };
  for (const clang::Expr *operation : body.operations) {
    const clang::Stmt *inside = operation;
    for (const clang::Stmt *above = parents.getParent(inside);
         above != nullptr && llvm::isa<clang::Expr>(above);
         inside = above, above = parents.getParent(above)) {
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(above);
          assign != nullptr && assign->isAssignmentOp()) {
        // (The place a struct is copied to is found before what is copied.)
        if (inside == assign->getLHS() || !assign->getType()->isRecordType())
          continue;
        const clang::Expr *place = assign->getLHS()->IgnoreParens();
        while (true) {
          if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(place)) {
            if (member->isArrow()) {
              operand(operation, member->getBase());
              break;
            }
            place = member->getBase()->IgnoreParens();
          } else if (const auto *element =
                         llvm::dyn_cast<clang::ArraySubscriptExpr>(place)) {
            operand(operation, element->getBase());
            break;
          } else if (const auto *unary =
                         llvm::dyn_cast<clang::UnaryOperator>(place)) {
            operand(operation, unary->getSubExpr());
            break;
          } else {
            break;
          }
        }
        continue;
      }
      // (`p ? f(p) : NULL`, `p && f(p)`: what was tested is done with.)
      const auto *joined = llvm::dyn_cast<clang::BinaryOperator>(above);
      if (llvm::isa<clang::AbstractConditionalOperator>(above) ||
          (joined != nullptr && (joined->isLogicalOp() || joined->isCommaOp())))
        continue;
      for (const clang::Stmt *child : above->children())
        if (child != inside)
          operand(operation, llvm::dyn_cast_or_null<clang::Expr>(child));
    }
  }
}

//===----------------------------------------------------------------------===//
// What each call is held for
//===----------------------------------------------------------------------===//

/// The terms that are kept apart: more make more code at the call.
static constexpr std::size_t HeldTerms = 4;

void SafeUnit::Unfollowed::hold(const TypeSet &borrowed,
                                const TypeSet &released) {
  if (!borrowed.meets(released))
    return;
  if (borrowed.known() && released.known()) {
    const TypeSet both = {.bits = borrowed.bits & released.bits};
    const auto known = llvm::find_if(held, [](const HeldTypes &each) {
      return each.borrowed == each.released && each.borrowed.known();
    });
    if (known == held.end()) {
      held.push_back({.borrowed = both, .released = both});
    } else {
      known->borrowed.add(both);
      known->released.add(both);
    }
    return;
  }
  const auto same = llvm::find_if(held, [&](const HeldTypes &each) {
    return each.borrowed == borrowed || each.released == released;
  });
  if (same == held.end() && held.size() < HeldTerms) {
    held.push_back({.borrowed = borrowed, .released = released});
    return;
  }
  HeldTypes &into = same == held.end() ? held.back() : *same;
  into.borrowed.add(borrowed);
  into.released.add(released);
}

/// Whether two pointers start at one parameter or local.
static bool shareRoot(const Origin &one, const Origin &other) {
  const auto common = [](const auto &a, const auto &b) {
    return llvm::any_of(a, [&](const auto &each) { return b.contains(each); });
  };
  return common(one.locals, other.locals) ||
         common(one.parameters, other.parameters);
}

/// (K1), (K2): the types of what is borrowed in `body` while `call` runs that
/// the call may release by a path that the rules do not follow.
SafeUnit::Unfollowed
UnfollowedChanges::Impl::heldDuring(const Body &body,
                                    const clang::CallExpr &call) {
  Held held;
  const Change change = callChange(body, call);
  if (change.at.empty() && change.back.empty() && !change.globals)
    return held;
  // A borrow of a block of one of the `types`; `argument`: it is that one's,
  // and what the callee does through it the callee sees to.
  const auto hold = [&](std::uint64_t pointed, TypeSet types,
                        const Origin &from, int argument,
                        bool aliased = false) {
    const TypeSet itself = {.bits = pointed | from.was};
    if (from.block)
      types.bits |= itself.bits;
    if (types.empty())
      return;
    // (Whatever changes what an object of an aliased struct owns may do so
    // through any pointer: RFC 0068 amendment 1.)
    const bool followed = follows(body, from) && !from.aliased && !aliased;
    const auto released = [&](const TypeSet &some) { held.hold(types, some); };
    for (const ChangedAt &at : change.at) {
      if (at.argument == argument && argument >= 0)
        continue;
      if (followed && !shareRoot(from, at.from))
        continue;
      released(at.beyond);
      // (Amendment 9: `input(host, packet);`: what the host owns has another
      // owner than the packet, unless the packet owns the host.)
      if (at.given && pointed != 0 && !itself.meets(at.types))
        continue;
      if (!followed || !follows(body, at.from))
        released(at.types);
    }
    if (followed)
      return;
    released(change.back);
    if (change.globals)
      held.globals.add(types);
  };
  // (An object of an aliased struct waits whoever borrows it.)
  const auto bitOf = [&](clang::QualType type) {
    return holdsAliased(type, ast) ? 0 : typeBit(type, ast);
  };
  const auto pointed = [&](clang::QualType type) {
    return type->isPointerType() ? bitOf(type->getPointeeType()) : 0;
  };
  if (const auto live = body.live.find(&call); live != body.live.end())
    for (const clang::VarDecl *variable : live->second) {
      if (!variable->getType()->isPointerType())
        continue;
      const Origin from = originOf(body, *variable);
      // (A block that only this local owns is released through it alone.)
      if (!from.reference && from.parameters.empty() && from.globals.empty() &&
          from.locals.size() == 1 && !body.shared.contains(variable))
        continue;
      hold(pointed(variable->getType()), {}, from, -1);
    }
  if (const auto pending = body.pending.find(&call);
      pending != body.pending.end())
    for (const clang::Expr *value : pending->second)
      hold(pointed(value->IgnoreParenCasts()->getType()->isPointerType()
                       ? value->IgnoreParenCasts()->getType()
                       : value->getType()),
           {}, originOf(body, value), -1);
  if (rowOf(call).entry == nullptr)
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      const clang::Expr *argument = call.getArg(i);
      const clang::QualType pointee = givenPointee(argument, ast);
      // (Amendment 9: what is given up has no other owner that could release
      // it, and the callee borrows it from itself.)
      if (isGiven(parameterOf(call, i)))
        continue;
      if (argument->getType()->isRecordType()) {
        hold(0, reachOf(argument->getType().getUnqualifiedType()).owned,
             originOf(body, argument), static_cast<int>(i));
        continue;
      }
      if (pointee.isNull() || pointee->isFunctionType() ||
          argument->isNullPointerConstant(
              ast, clang::Expr::NPC_ValueDependentIsNotNull))
        continue;
      // (Amendment 10: what the callee borrows through an object of an aliased
      // struct, it holds itself.)
      const bool aliased = holdsAliased(pointee, ast);
      hold(bitOf(pointee),
           aliased ? TypeSet{} : reachOf(pointee.getUnqualifiedType()).owned,
           originOf(body, argument), static_cast<int>(i), aliased);
    }
  // What no caller expects to change is kept from reuse whoever borrows it.
  for (const ChangedAt &at : change.at)
    if (unexpected(body, at.from))
      held.hold(at.blocks, at.types);
  return held;
}

void UnfollowedChanges::Impl::find(clang::FunctionDecl &function) {
  const auto [found, added] = bodies.try_emplace(&function);
  if (!added)
    return;
  Body &body = found->second;
  body.function = &function;
  collect(body);
  givenUp(body);
  order(body);
}

/// Whether `call` only borrows its argument `index`, by its declaration.
bool UnfollowedChanges::Impl::borrows(const clang::CallExpr &call,
                                      unsigned index) const {
  const core::LibraryMatch row = rowOf(call);
  if (row.entry != nullptr) {
    const int at = row.rowArgument(index);
    const core::LibraryParam *param =
        at < 0 ? nullptr : row.entry->param(static_cast<unsigned>(at));
    return param != nullptr && !param->owner &&
           param->effect == core::LibraryParam::Effect::Borrow;
  }
  const clang::FunctionDecl *callee = call.getDirectCallee();
  return callee != nullptr && index < callee->getNumParams() &&
         llvm::none_of(
             callee->redecls(),
             [&](const auto *each) {
               return isOwner(each->getParamDecl(index)->getType());
             });
}

/// §5: what may give up a place's block.
void UnfollowedChanges::Impl::givenUp(Body &body) const {
  const auto owns = [&](const clang::Expr &value) {
    const clang::Expr *place = placeRead(&value);
    if (place->getType()->getPointeeType().isConstQualified())
      return false;
    return variableIn(place) != nullptr || isOwner(place->getType());
  };
  eachGiven(*body.function->getBody(), ast, [&](const clang::Expr &value) {
    if (owns(value))
      body.given.push_back(&value);
  });
  visitAll(body.function->getBody(), [&](const clang::Stmt &each) {
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(&each))
      for (unsigned i = 0; i < call->getNumArgs(); ++i)
        if (borrows(*call, i))
          body.lent.insert(call->getArg(i));
    const auto statement = [&](const clang::Stmt *one) {
      const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(one);
      if (call == nullptr || !call->getType()->isVoidType())
        return;
      const clang::Expr *only = nullptr;
      for (const clang::Expr *argument : call->arguments()) {
        const clang::Expr *place = placeRead(argument);
        if (place == nullptr || variableIn(place) != nullptr ||
            !isOwner(place->getType()))
          continue;
        if (only != nullptr || place->HasSideEffects(ast))
          return;
        only = place;
      }
      if (only != nullptr)
        body.emptied.emplace(call, only);
    };
    if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(&each)) {
      for (const clang::Stmt *one : block->body())
        statement(one);
    } else if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(&each)) {
      statement(branch->getThen());
      statement(branch->getElse());
    } else if (const auto *counted = llvm::dyn_cast<clang::ForStmt>(&each)) {
      statement(counted->getBody());
    } else if (const auto *loop = llvm::dyn_cast<clang::WhileStmt>(&each)) {
      statement(loop->getBody());
    }
  });
}

/// Whether `call`, to the library, may release a block or call back: the
/// argument that a mark can be on.
static const clang::Expr *releasedBy(const clang::CallExpr &call,
                                     const core::LibraryMatch &row) {
  for (unsigned i = 0; i < call.getNumArgs(); ++i) {
    const int at = row.rowArgument(i);
    const core::LibraryParam *param =
        at < 0 ? nullptr : row.entry->param(static_cast<unsigned>(at));
    if (param != nullptr &&
        (param->effect != core::LibraryParam::Effect::Borrow || param->owner))
      return call.getArg(i);
  }
  return nullptr;
}

void UnfollowedChanges::Impl::mark(clang::FunctionDecl &function) {
  const auto found = bodies.find(&function);
  if (found == bodies.end() || !marked.insert(&function).second)
    return;
  const Body &body = found->second;
  // Where the function's code keeps each value now.
  std::map<const clang::Stmt *, clang::Stmt **> slots;
  visitAll(function.getBody(), [&](const clang::Stmt &each) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    for (clang::Stmt *&child : const_cast<clang::Stmt &>(each).children())
      if (child != nullptr)
        slots.try_emplace(child, &child);
  });
  const auto numbered = [&](const Purpose &purpose) {
    placed[purpose] = unit.unfollowed.size();
    unit.unfollowed.emplace_back();
    return placed[purpose];
  };
  // (Before a mark takes the place of what a call is given.)
  std::map<const clang::CallExpr *, clang::Stmt **> releases;
  for (const clang::Expr *operation : body.operations)
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(operation))
      if (const core::LibraryMatch row = rowOf(*call); row.entry != nullptr)
        if (const auto slot = slots.find(releasedBy(*call, row));
            slot != slots.end())
          releases.emplace(call, slot->second);
  for (const clang::Expr *value : body.given)
    if (const auto slot = slots.find(value); slot != slots.end())
      marks.kept(slot->second, numbered({.value = value, .left = true}));
  for (const clang::Expr *operation : body.operations) {
    const auto *call = llvm::dyn_cast<clang::CallExpr>(operation);
    if (call == nullptr)
      continue;
    const core::LibraryMatch row = rowOf(*call);
    if (row.entry == nullptr ||
        llvm::any_of(call->arguments(), [](const clang::Expr *argument) {
          return argument->getType()->isFunctionPointerType();
        })) {
      if (call->getBuiltinCallee() == 0) {
        const std::string type = marks.allocatedFor(*call);
        const auto index = numbered({.call = call});
        if (!type.empty())
          unit.allocates.try_emplace(index, type);
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        marks.around(const_cast<clang::CallExpr &>(*call), index);
      }
    } else if (const auto slot = releases.find(call); slot != releases.end()) {
      marks.kept(slot->second, numbered({.call = call}));
    }
  }
  for (const auto &[call, place] : body.emptied)
    if (const auto slot = slots.find(call); slot != slots.end())
      marks.emptied(slot->second, *place,
                    numbered({.call = call, .left = true}));
}

//===----------------------------------------------------------------------===//
// Places that gave their block up (§5)
//===----------------------------------------------------------------------===//

/// Whether an object of `type` holds an owner of a `pointee`, or leads to
/// one. `owned`: the object is below an owner that was given, so that its own
/// owners are that one's.
bool UnfollowedChanges::Impl::ownerIn(clang::QualType type,
                                      const clang::Type *pointee, bool owned,
                                      Walked &seen) const {
  type = elementOf(type, ast);
  if (type->isPointerType()) {
    const clang::QualType to = type->getPointeeType();
    if (to->isFunctionType() || isCharacter(keyOf(to)))
      return !owned && isOwner(type) && isCharacter(pointee);
    if (to->isVoidType())
      return true;
    const bool owner = isOwner(type);
    if (!owned && owner && keyOf(to) == pointee)
      return true;
    bool any = false;
    eachWhole(to, [&](clang::QualType each) {
      any = any || ownerIn(each, pointee, owned && owner, seen);
    });
    return any;
  }
  const clang::RecordDecl *record = type->getAsRecordDecl();
  if (record == nullptr || isSystems(*record, ast))
    return false;
  const clang::RecordDecl *definition = record->getDefinition();
  if (definition == nullptr)
    return true;
  return seen.emplace(definition, owned).second &&
         llvm::any_of(definition->fields(), [&](const auto *each) {
           return ownerIn(each->getType(), pointee, owned, seen);
         });
}

bool UnfollowedChanges::Impl::mayRead(const clang::CallExpr &call,
                                      const clang::Type *pointee) {
  const clang::FunctionDecl *callee = definitionOf(call.getDirectCallee());
  if (callee == nullptr || facts[callee].unknown)
    return true;
  if ((facts[callee].reads & typeBit(clang::QualType(pointee, 0), ast)) == 0)
    return false;
  Walked seen;
  if (llvm::any_of(facts[callee].named, [&](const clang::VarDecl *global) {
        return ownerIn(global->getType(), pointee, false, seen);
      }))
    return true;
  return llvm::any_of(llvm::seq(call.getNumArgs()), [&](unsigned i) {
    const clang::QualType given = parameterOf(call, i);
    if (!given->isPointerType())
      return given->isRecordType() && ownerIn(given, pointee, false, seen);
    bool any = false;
    eachWhole(given->getPointeeType(), [&](clang::QualType each) {
      any = any || ownerIn(each, pointee, isOwner(given), seen);
    });
    return any;
  });
}

void UnfollowedChanges::Impl::decideLeft() {
  for (const SafeUnit::LeftPlace &each : unit.left) {
    const clang::Type *pointee = keyOf(clang::QualType(each.pointee, 0));
    if (each.call != nullptr && !mayRead(*each.call, pointee))
      continue;
    const auto *call = llvm::dyn_cast<clang::CallExpr>(each.cause);
    if (const auto emptied = placed.find({.call = call, .left = true});
        each.whole && call != nullptr && emptied != placed.end()) {
      unit.unfollowed[emptied->second].kept = true;
      continue;
    }
    eachGiven(*each.cause, ast, [&](const clang::Expr &value) {
      if (const auto kept = placed.find({.value = &value, .left = true});
          kept != placed.end())
        unit.unfollowed[kept->second].kept = true;
    });
  }
  unit.left.clear();
}

void UnfollowedChanges::Impl::decide() {
  whole = true;
  wholes.emplace(ast);
  reaches.clear();
  for (const auto &[function, body] : bodies)
    facts[function] = {};
  for (bool more = true; more;) {
    more = false;
    for (const auto &[function, body] : bodies) {
      Facts made = factsOf(body);
      if (made == facts[function])
        continue;
      facts[function] = std::move(made);
      more = true;
    }
  }
  for (auto &[function, body] : bodies) {
    findEscaped(body);
    findShared(body);
    for (const clang::Expr *operation : body.operations)
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(operation))
        if (const auto index = placed.find({.call = call});
            index != placed.end())
          unit.unfollowed[index->second] = heldDuring(body, *call);
    // (An owner moved out from below a pointer to const.)
    for (const clang::Expr *value : body.given)
      if (const auto index = placed.find({.value = value, .left = true});
          index != placed.end() && !body.lent.contains(value) &&
          isOwner(placeRead(value)->getType()) &&
          !placeRead(value)->getType().isConstQualified() &&
          unexpected(body, originOf(body, value)))
        unit.unfollowed[index->second].kept = true;
  }
  decideLeft();
  reachable();
}

/// §4: what a global of the unit may lead to, and what the references of its
/// structs do, for the units that cannot see them.
void UnfollowedChanges::Impl::reachable() {
  DeclSet<const clang::VarDecl *> globals;
  for (const auto &[function, body] : bodies)
    globals.insert(body.globals.begin(), body.globals.end());
  std::map<std::uint64_t, SafeUnit::Leads> leads;
  for (const clang::Decl *each : ast.getTranslationUnitDecl()->decls()) {
    if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(each))
      globals.insert(variable);
    const auto *record = llvm::dyn_cast<clang::RecordDecl>(each);
    if (record == nullptr || !record->isCompleteDefinition() ||
        isSystems(*record, ast) ||
        (record->getName().empty() &&
         record->getTypedefNameForAnonDecl() == nullptr))
      continue;
    const clang::QualType type = ast.getCanonicalTagType(record);
    const std::uint64_t bit = typeBit(type, ast);
    const Reach &reach = reachOf(type);
    SafeUnit::Leads &of = leads[bit];
    of.type = bit;
    of.owned.add(reach.owned);
    of.below.add(blockTypes(type, ast));
    of.below.add(reach.below);
    of.beyond.add(reach.beyond);
  }
  for (const auto &[bit, of] : leads)
    unit.leads.push_back(of);
  for (const clang::VarDecl *global : globals)
    if (!ast.getSourceManager().isInSystemHeader(global->getLocation())) {
      const Reach &reach = reachOf(global->getType());
      unit.globals.add(reach.below);
      unit.globals.add(reach.beyond);
    }
}

void addCxxLeads(clang::ASTContext &ast, SafeUnit &unit) {
  const TypeSet any = {.bits = TypeSet::All};
  std::set<std::uint64_t> structs;
  bool shares = false;
  const auto visit = [&](const clang::Decl &each) {
    if (ast.getSourceManager().isInSystemHeader(each.getLocation()))
      return;
    if (const auto *function = llvm::dyn_cast<clang::FunctionDecl>(&each))
      shares = shares || (function->isExternC() && !function->isMain());
    else if (const auto *record = llvm::dyn_cast<clang::RecordDecl>(&each);
             record != nullptr && record->isCompleteDefinition() &&
             !record->isDependentType())
      structs.insert(typeBit(ast.getCanonicalTagType(record), ast));
  };
  for (const clang::Decl *each : ast.getTranslationUnitDecl()->decls()) {
    visit(*each);
    if (const auto *linkage = llvm::dyn_cast<clang::LinkageSpecDecl>(each))
      for (const clang::Decl *inside : linkage->decls())
        visit(*inside);
  }
  if (!shares)
    return;
  unit.globals = any;
  for (const std::uint64_t type : structs)
    unit.leads.push_back(
        {.type = type, .owned = any, .below = any, .beyond = any});
}

UnfollowedChanges::UnfollowedChanges(clang::ASTContext &ast, SafeUnit &unit,
                                     TypeMarks &marks)
    : impl(std::make_unique<Impl>(ast, unit, marks)) {}
UnfollowedChanges::~UnfollowedChanges() = default;
void UnfollowedChanges::find(clang::FunctionDecl &function) {
  impl->find(function);
}
void UnfollowedChanges::mark(clang::FunctionDecl &function) {
  impl->mark(function);
}
void UnfollowedChanges::decide() {
  impl->decide();
}

} // namespace weavec::frontend

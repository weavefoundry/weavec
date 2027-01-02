//===- SafeTypes.h - One of several types in safe code ----------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0054's checker part (SafeTypes.cpp): tagged unions, the checked
// conversions, the layouts of the unit's types, and the marks that carry
// them to the guard passes. Not installed.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_LIB_FRONTEND_SAFETYPES_H
#define WEAVEC_LIB_FRONTEND_SAFETYPES_H

#include "SafeCheckImpl.h"
#include "SafeDrains.h"
#include "SafePositions.h"
#include "weavec/Frontend/SafeCheck.h"

#include "clang/AST/Type.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/StringMap.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace clang {
class ASTContext;
class BinaryOperator;
class CastExpr;
class CXXNewExpr;
class CXXRecordDecl;
class CallExpr;
class ClassTemplateDecl;
class Expr;
class FieldDecl;
class FunctionDecl;
class MangleContext;
class MemberExpr;
class RecordDecl;
class SourceLocation;
class Stmt;
class TranslationUnitDecl;
class VarDecl;
} // namespace clang

namespace weavec::frontend {

/// §3.1: a union field of a struct with WEAVEC_TAGGED_BY. `problem` is the
/// `bad-annotation` the declaration gets, when it has one.
struct TaggedUnion {
  const clang::FieldDecl *field = nullptr;
  const clang::RecordDecl *record = nullptr;
  const clang::FieldDecl *tag = nullptr;
  std::string tagName;
  std::uint64_t mask = ~std::uint64_t{0};
  std::uint64_t tagOffset = 0;
  unsigned tagWidth = 0;
  std::uint64_t unionOffset = 0;
  std::uint64_t unionSize = 0;
  /// Each member with WEAVEC_WHEN, and its values (masked).
  llvm::DenseMap<const clang::FieldDecl *, std::vector<std::uint64_t>> when;
  std::string problem;
};

/// The tagged union `field` is, if it is one.
[[nodiscard]] std::optional<TaggedUnion>
taggedUnion(const clang::FieldDecl &field);
/// What `WEAVEC_WHEN` of a union's member is written on: the member, or the
/// struct itself where that has no name (`struct { … } WEAVEC_WHEN(CALL);`).
[[nodiscard]] const clang::Decl &whenHolder(const clang::FieldDecl &member);
/// A member in a message: by its name, or by the first in it that has one.
[[nodiscard]] std::string memberName(const clang::FieldDecl &member);
/// The tagged unions whose tag `field` is.
[[nodiscard]] llvm::SmallVector<TaggedUnion, 1>
taggedBy(const clang::FieldDecl &field);
/// The first union field whose tag `field` is, if it is one.
[[nodiscard]] const clang::FieldDecl *tagOf(const clang::FieldDecl &field);
/// Whether `member` uses a member of a tagged union (its base selects one).
[[nodiscard]] bool taggedMember(const clang::MemberExpr &member);

/// RFC 0054, amendment 38: `record` is a union with no tag, of C's kind (no
/// member with a destructor, not one of the C++ library's classes): a safe
/// function never reads a pointer from it, so that it may use its other
/// members.
[[nodiscard]] bool untaggedUnion(const clang::RecordDecl &record);
/// Amendment 38: and it is of a system header (`epoll_data_t`), so that no
/// struct of the program has a tag for it: bytes may be written into it.
[[nodiscard]] bool systemUnion(const clang::RecordDecl &record);

/// Amendment 38: what to do about a member that `record`, such a union, does
/// not let a safe function read: a tag, or for a system header's, which has
/// none, an index in a member without pointers.
[[nodiscard]] std::string untaggedNote(const clang::RecordDecl &record,
                                       const clang::ASTContext &ast,
                                       llvm::StringRef tag);

/// RFC 0068 §1: whether an object of `type` is of an aliased class or struct,
/// or holds one by value.
[[nodiscard]] bool holdsAliased(clang::QualType type,
                                const clang::ASTContext &ast,
                                unsigned depth = 0);
/// RFC 0068 amendment 1: whether `type` is a pointer of C to such an object: a
/// reference, wherever it is held.
[[nodiscard]] bool refersToAliased(clang::QualType type,
                                   const clang::ASTContext &ast);

/// §2.1: a conversion a safe function makes as a check.
struct Conversion {
  enum class Form : std::uint8_t {
    /// (a) `void *` to a pointer to a struct, union or class.
    Void,
    /// (b) a base to a derived class (C++), a struct to a struct that
    /// begins with it (C).
    Base,
    /// (c) C's container_of.
    Container,
    /// (d) `void *` to a pointer to a plain scalar.
    Scalar,
  };
  Form form = Form::Void;
  clang::QualType target;
  clang::QualType source;
  /// The base's offset in the target (Base, C++).
  std::uint64_t delta = 0;
  bool polymorphic = false;
  bool reference = false;
  /// (c): the subtraction of the field's offset.
  const clang::BinaryOperator *arithmetic = nullptr;
};

/// RFC 0062 amendment 5: the structs of a C unit that an object seen as another
/// struct may be a part of, by the conversions that the unit makes between them
/// (`(struct derived *)base`, and back), directly or through `void *`; and what
/// a function of another file returns from below such an object.
class WholeObjects final {
public:
  explicit WholeObjects(clang::ASTContext &ast);
  /// Those that what a pointer to a `part` points to may be in. None if the
  /// unit converts none.
  [[nodiscard]] llvm::ArrayRef<clang::QualType> of(clang::QualType part) const;

private:
  llvm::DenseMap<const clang::RecordDecl *,
                 llvm::SmallVector<clang::QualType, 2>>
      wholes;
};

/// Whether `cast`, in C, makes a pointer to a member a pointer to the struct
/// that the member is in (`container_of`).
[[nodiscard]] bool leavesMember(const clang::CastExpr &cast);

/// Whether argument `index` of `call` is the address of a part of a tagged
/// union that the call is only lent, which the program watches while it runs
/// (RFC 0054, amendments 35 and 37).
[[nodiscard]] bool lendsPart(const clang::CallExpr &call, unsigned index,
                             const clang::ASTContext &ast);

/// Whether the program defines `function`: a C library function with a body
/// (glibc's fortified inlines) is the library's all the same.
[[nodiscard]] bool programDefines(const clang::FunctionDecl &function,
                                  const clang::ASTContext &ast);
/// Whether `size` counts whole objects of `type`: a multiple of its size, or
/// `n * sizeof(T)` for a T of that size.
[[nodiscard]] bool wholeObjects(const clang::Expr &size, clang::QualType type,
                                const clang::ASTContext &ast);
/// Whether a call only reorders elements (the table's `permutes`) that are
/// whole objects of `type`: two halves of an object changed places would
/// forge a pointer.
[[nodiscard]] bool permutesWhole(const clang::CallExpr &call,
                                 const core::LibraryMatch &match,
                                 clang::QualType type,
                                 const clang::ASTContext &ast);
/// Whether `expression` calls an allocator (`alloc_size`).
[[nodiscard]] bool allocationCall(const clang::Expr &expression);

/// RFC 0054 amendment 32 (SafeDivided.cpp): the bytes that a function gives
/// out as memory for objects.
class DividedMemory final {
public:
  explicit DividedMemory(clang::ASTContext &ast) : ast(ast) {}

  /// Whether `value`, which a function with `body` returns as a `void *`,
  /// points into bytes (`char`, or another integer): a part of a block that
  /// the function divides among objects, or a block of bytes. Followed
  /// through the function's locals.
  [[nodiscard]] static bool divides(const clang::Expr &value,
                                    const clang::Stmt &body);

  /// The bytes `value` points into in `function`, when nothing but bytes is
  /// there: an array of them, or a block that is allocated as them.
  [[nodiscard]] const clang::ValueDecl *
  bytesOf(const clang::Expr &value, const clang::FunctionDecl &function);

private:
  clang::ASTContext &ast;
  /// The members of the unit that only ever hold a block allocated as bytes.
  llvm::SmallPtrSet<const clang::ValueDecl *, 8> blocks;
  bool looked = false;
};

/// RFC 0056 amendment 46: how a call of a C library function accesses the
/// bytes behind `argument`, a `void *` written in the call.
enum class VoidAccess : std::uint8_t {
  /// It does not, or the row does not say which.
  None,
  /// It reads them, or sets them all to zero: no pointer among them is
  /// forged.
  Read,
  /// It writes them.
  Write
};
[[nodiscard]] VoidAccess voidAccess(const clang::CallExpr &call,
                                    unsigned argument,
                                    const clang::ASTContext &ast);
[[nodiscard]] std::optional<Conversion>
checkedConversion(const clang::CastExpr &cast, const clang::ASTContext &ast);
/// Whether an object of `type` has a pointer, a reference or a `bool` in its
/// own bytes: nothing but a record of one is taken for it (§2.1).
[[nodiscard]] bool pointersInside(clang::QualType type);
/// §2.1: `D *` to the type of `D`'s first member (C), which needs no check.
[[nodiscard]] bool upcastToFirstMember(clang::QualType from,
                                       clang::QualType to);

/// §4: a function body that only makes a checked conversion and calls (a
/// `void *` adapter, kept guarded before this RFC).
[[nodiscard]] bool convertsAndCalls(const clang::FunctionDecl &function);

/// §1.1: the layouts the unit gives the runtime, in SafeUnit::layouts.
class TypeLayouts {
public:
  TypeLayouts(clang::ASTContext &ast, SafeUnit &unit);
  /// The layout of `type` (an array's: its element's), made once; its key,
  /// or empty when the type has none (void, incomplete, a function).
  std::string layoutOf(clang::QualType type);
  /// RFC 0056 amendment 46: bytes of no type, which a library call reads or
  /// writes through a `void *`.
  std::string layoutOfBytes(bool written);
  /// Amendment 39: the key of a layout that has only the name of `type`, a
  /// struct that the unit does not define.
  std::string layoutOfName(clang::QualType type);
  [[nodiscard]] static std::uint64_t nameIdentity(llvm::StringRef name);
  /// The layouts of the unit's allocated types and its globals.
  void collect(clang::TranslationUnitDecl &unitDecl);
  /// RFC 0055 amendment 17: the types that the program's own functions allocate
  /// for, with a layout at the end, under the name that the checks give it.
  std::vector<clang::QualType> allocated;
  /// One site of `collect`'s walk, for a walk that is made anyway.
  void site(const clang::CXXNewExpr &expression);
  void site(const clang::CastExpr &cast);
  void site(const clang::CallExpr &call);
  void site(const clang::VarDecl &variable);
  /// The symbol of a global, as the code generator names it.
  std::string symbolOf(const clang::VarDecl &variable);
  /// The mangled name of a class's type information (`_ZTI…`).
  std::string typeInformation(clang::QualType type);

  clang::ASTContext &ast;
  SafeUnit &unit;

private:
  [[nodiscard]] std::string keyOf(clang::QualType type) const;
  std::string shape(clang::QualType type, unsigned depth);
  std::uint64_t identityOf(clang::QualType type);
  /// A pointer's, by what it points to; 0 for what is no plain pointer.
  std::uint64_t pointerIdentity(clang::QualType type);
  void flatten(clang::QualType type, std::uint64_t offset, std::uint32_t stride,
               std::uint32_t elements, std::uint32_t flags, unsigned depth,
               SafeUnit::TypeLayout &out);
  llvm::DenseMap<const clang::Type *, std::string> shapes;
  llvm::DenseMap<const clang::Type *, std::uint64_t> identities;
  mutable llvm::DenseMap<const clang::Type *, std::string> keys;
  std::unique_ptr<clang::MangleContext> mangler;
};

/// §2.3: the marks of the unit's safe functions, which can be taken out
/// while the rules read the code and put back after.
class TypeMarks {
public:
  TypeMarks(clang::ASTContext &ast, SafeUnit &unit);
  ~TypeMarks();
  TypeMarks(const TypeMarks &) = delete;
  TypeMarks &operator=(const TypeMarks &) = delete;

  /// Marks one safe function's checked forms (once).
  void mark(clang::FunctionDecl &function);
  /// RFC 0037 amendment 17: marks the array fields the string and formatting
  /// calls of any function write, and (RFC 0058 amendment 20) its locals
  /// that hold pointers in a library's class (once).
  void limitCalls(clang::FunctionDecl &function, bool safe);
  void undo();
  void redo();
  /// The layouts of the unit's allocated types and globals.
  void collect();
  /// RFC 0056 amendment 74: says of each pointer read where no declaration
  /// says what it is whether the end of an array of its type may be inside an
  /// object: once every type of the unit is known.
  void findInside();
  /// The functions a walk the checker makes anyway found, marked after the
  /// rules (in place of a walk of `finish`'s own).
  std::vector<clang::FunctionDecl *> found;
  bool walked = false;

  [[nodiscard]] bool seen(const clang::Expr *node) const;
  /// Whether `node` reads an element marked by `takes`.
  [[nodiscard]] bool readsTaken(const clang::Expr *node) const {
    return takenReads.contains(node);
  }
  /// The classes some class the unit has parsed derives from (canonical).
  const llvm::DenseSet<const clang::CXXRecordDecl *> &bases();
  void add(clang::Expr *node, clang::Expr *original, clang::Expr *replacement);
  clang::Expr *wrap(llvm::StringRef name, clang::Expr *expression,
                    std::uint64_t index);
  /// RFC 0056 §2: marks `*slot`, a pointer its parent reads, as an arrival
  /// at an object of `type` (once; nothing for a type with no layout).
  void arrive(clang::Stmt **slot, clang::QualType type,
              VoidAccess bytes = VoidAccess::None);
  /// RFC 0056 amendment 45: `*slot` is `s->p++`, `*p -= n` or the like, a
  /// step of a pointer in memory: the value it reads is marked as an arrival
  /// and the step made from that.
  void step(clang::Stmt **slot);
  /// Amendment 49: marks `*slot`, a pointer, as one that may be a position
  /// where it goes.
  void position(clang::Stmt **slot, std::uint64_t member = 0);
  /// RFC 0056 amendment 75: whether `place`, in a C++ unit, is a member that
  /// may be where an array ends: 0, or `index + 1` in
  /// `SafeUnit::storedMembers`, for the end of the unit to say.
  [[nodiscard]] std::optional<std::uint64_t>
  positionMember(const clang::Expr &place);
  std::optional<std::uint64_t> positionField(const clang::FieldDecl *field);
  /// RFC 0048 amendment 31: marks the address that `place`, `a[i]`, `*p` or
  /// `p->m`, takes its object from, which a reference is made to.
  void refer(clang::Expr &place);
  /// RFC 0056 amendment 74: marks the pointer to a struct in `*slot`, or in
  /// the place that `*slot` names, which is kept where it is believed.
  void holds(clang::Stmt **slot);
  /// RFC 0045 amendment 31: `*slot` is `a[i]`, of a class of the library that
  /// holds an array and compares the index with nothing: it is made
  /// `a.get()[i]`, an index into an array whose bound is found. The element,
  /// or null.
  clang::ArraySubscriptExpr *element(clang::Stmt **slot);
  /// Amendment 29: marks `*slot`, an array converted to a pointer, as one
  /// object of `bytes`.
  void extent(clang::Stmt **slot, std::uint64_t bytes);
  /// RFC 0043 amendment 29: marks the destination of `copy`, a `memmove` of
  /// owners; `closes`, that its first element was released before it.
  void moved(const clang::CallExpr &copy, clang::Stmt **slot);
  void closes(const clang::CallExpr &copy);
  /// RFC 0054 amendment 32: marks `*slot`, a part of a block that is given out.
  void divides(clang::Stmt **slot);
  /// RFC 0056 §2: marks the pointers that arrive in `function`.
  void arrivalsOf(clang::FunctionDecl &function);
  /// RFC 0054 amendment 32: marks `expression`, where `cast` converts it, or
  /// `*slot`.
  void memory(clang::CastExpr &cast, SafeUnit::Memory::Kind kind,
              clang::QualType type);
  void memory(clang::Stmt **slot, SafeUnit::Memory::Kind kind,
              clang::QualType type);
  /// RFC 0043 amendment 49: marks the pointer in `n->next`, a link the
  /// statement assigns; `compare`, that it must be null then.
  void starts(clang::MemberExpr &member);
  /// Amendment 148: `*q->tail = job`, with the address of a link in memory.
  void startsSlot(clang::UnaryOperator &slot);
  /// Amendment 153: the same for `l->head = n`, the first of a list, whose
  /// place is given as it is.
  void startsList(clang::BinaryOperator &assign);
  void compare(const clang::Expr &member);
  /// Amendment 372: the same for a loop that empties an object, where its
  /// condition, which `slot` has, ends it.
  void drains(const Drain &drain, clang::Stmt *&slot, std::string member);
  /// Amendment 117: the same for `free(n)`, of each link of what `n` points
  /// to.
  void drops(clang::CallExpr &call);
  void compare(const clang::CallExpr &call, const clang::FieldDecl &link);
  void compare(const SafeUnit::EitherLink &either);
  /// The same for `l->head = n->next`, which takes `n` out of `l->head`.
  /// (`instead`: what the place had is there, where no `n` was taken out:
  /// amendment 321.)
  void unlinks(clang::BinaryOperator &assign, clang::MemberExpr &link,
               const clang::MemberExpr *instead);
  /// RFC 0043 amendment 281: `y->up == z`: whether `z->right` owns `y` then.
  void child(clang::BinaryOperator &equality, const Replacements::Child &child);
  /// `P = v`, as `P = (compared, v)`.
  void before(clang::BinaryOperator &assign, clang::Expr &compared);
  /// `expression`, without the marks that stand around it by now.
  [[nodiscard]] clang::Expr *withoutMarks(clang::Expr &expression) const;
  /// Amendment 321: what `link`, `r->next`, holds, read once more; null where
  /// its node is no variable.
  clang::Expr *linkAgain(const clang::MemberExpr &link);
  clang::Expr *loaded(clang::Expr &place);
  /// `node ? node : link == place ? place : node`.
  clang::Expr *orThere(clang::Expr &node, clang::Expr &link,
                       clang::Expr &place);
  /// RFC 0043 amendment 136: marks each element of an array of owners that
  /// `value` reads to give it on; `taken`, that it is cleared.
  void takes(clang::Expr *value);
  void taken(const SafeUnit::Takes &each);
  /// RFC 0043 amendment 169: marks each address of a pointer (`&p`) that
  /// `call` is given.
  void fills(clang::CallExpr &call);
  /// (Amendment 345: `old = *m;`, before `grow(m)`.)
  void copied(const clang::CastExpr &load);
  /// RFC 0069 §4: marks what a call through a pointer may keep.
  void keeps(clang::CallExpr &call);
  /// RFC 0058 amendment 23: `assign`'s value is marked; `given`, once the
  /// rules find that its place is an owner.
  void gives(clang::BinaryOperator &assign);
  void given(const clang::BinaryOperator &assign);
  void compare(const clang::BinaryOperator &assign);
  /// RFC 0062: `*slot` is a pointer: `mark(pointer)`.
  void kept(clang::Stmt **slot, std::uint64_t index);
  /// `*slot` is a call that gives up the block of `place`:
  /// `(call, mark(&place))`.
  void emptied(clang::Stmt **slot, const clang::Expr &place,
               std::uint64_t index);
  /// RFC 0067 §7: marks each global that a safe function of C names; `asks`,
  /// that no thread may run where it does.
  void globals(clang::Stmt &statement);
  void asks(const clang::DeclRefExpr &name, const std::string &text);
  /// RFC 0067 §5: the marks on the structs that `statement`, of a function that
  /// starts a thread, gives a thread or a function, and one whose parts of
  /// arrays the program compares.
  void parts(clang::Stmt &statement);
  void apart(const SafeUnit::Lent &lent);
  /// RFC 0054 amendment 35: marks `*slot`, `&v->as.list`, which a call is lent
  /// until it returns, and `*slot`, where `size` bytes are written that may be
  /// a tagged union and its tag.
  void lends(clang::Stmt **slot);
  void whole(clang::Stmt **slot, std::uint64_t size);
  /// Amendment 50: the uses of the locals of `function` that name members of
  /// tagged unions, which compare the tag again.
  void memberNames(clang::FunctionDecl &function,
                   const llvm::DenseSet<const clang::VarDecl *> &locals);
  /// The mark on the function that `call` calls.
  void around(clang::CallExpr &call, std::uint64_t index);
  /// RFC 0055 amendment 17: the name of the type that a call of an allocating
  /// function of the program allocates for, as Clang infers it; empty if it
  /// says none. Call conversions, by their calls.
  std::string allocatedFor(const clang::CallExpr &call);
  llvm::DenseMap<const clang::CallExpr *, const clang::CastExpr *> converted;

  clang::ASTContext &ast;
  SafeUnit &unit;
  TypeLayouts layouts;
  PointerPlaces places;
  /// RFC 0045 amendment 31: has a member function of a class template of the
  /// library made, which the program did not call.
  std::function<void(clang::CXXMethodDecl &, clang::SourceLocation)>
      instantiate;
  /// §2.2: asks for a class's vtable, and so its type information, in the
  /// unit (Sema's `MarkVTableUsed`), while the unit is parsed.
  std::function<void(const clang::CXXRecordDecl &, clang::SourceLocation)>
      markVTable;

private:
  struct Rewrite {
    clang::Expr *node = nullptr;
    clang::Expr *original = nullptr;
    clang::Expr *replacement = nullptr;
    /// RFC 0056: a child of any statement, by where its parent keeps it.
    clang::Stmt **slot = nullptr;
    void apply() const;
    void undo() const;
  };
  /// RFC 0056 §2: the index of an arrival's record (SafeUnit::arrivals),
  /// one for each layout and text.
  llvm::StringMap<std::uint64_t> arrivalIndex;
  /// RFC 0056 amendment 75: where each member is in `SafeUnit::storedMembers`.
  llvm::DenseMap<const clang::FieldDecl *, std::uint64_t> storedIndex;
  /// Amendment 74: the types of those that are read from such a place.
  std::vector<std::pair<std::uint64_t, clang::QualType>> unsaid;
  /// The pointers already marked as arrivals.
  llvm::DenseSet<const clang::Expr *> arrived;
  /// The indexes of the links marked (SafeUnit::startedLinks).
  llvm::DenseMap<const clang::Expr *, std::size_t> links;
  std::map<std::pair<const clang::CallExpr *, const clang::FieldDecl *>,
           std::size_t>
      droppedLinks;
  /// The same of `SafeUnit::unlinked`.
  llvm::DenseMap<const clang::BinaryOperator *, std::size_t> unlinked;
  /// The index in SafeUnit::given of an assignment's mark.
  llvm::DenseMap<const clang::BinaryOperator *, std::size_t> giving;
  /// The same of `SafeUnit::takenElements`.
  llvm::DenseMap<const clang::Expr *, std::size_t> taking;
  /// The pointers whose structs the function copied so far (`copiedWhole`).
  llvm::DenseSet<const clang::VarDecl *> copiedFrom;
  /// The reads of those elements.
  llvm::DenseSet<const clang::Expr *> takenReads;
  /// The same of `SafeUnit::aloneUses`.
  llvm::DenseMap<const clang::DeclRefExpr *, std::size_t> globalNames;
  /// The same of `SafeUnit::lentParts`: a call, and which argument.
  llvm::DenseMap<std::pair<const clang::CallExpr *, unsigned>, std::size_t>
      lentCalls;
  /// The same of `SafeUnit::movedElements`.
  llvm::DenseMap<const clang::CallExpr *, std::size_t> copies;
  clang::FunctionDecl *marker(llvm::StringRef name);
  /// RFC 0056 §2: an arrival's mark where the compiler may evaluate the
  /// code that holds it, and the builtin that tells the two apart.
  clang::Expr *unlessConstant(clang::Expr *plain, clang::Expr *arrival);
  clang::FunctionDecl *constantEvaluated = nullptr;
  /// The number of the arrival of a pointer to `type` that `origin` holds;
  /// none for a pointee with no layout.
  std::optional<std::uint64_t> arrivalOf(clang::QualType type,
                                         const clang::Expr &origin,
                                         VoidAccess bytes = VoidAccess::None);
  /// The arrival's mark on `value`, a pointer `origin` holds; null for a
  /// pointee with no layout.
  clang::Expr *arrivalMark(clang::Expr *value, clang::QualType type,
                           const clang::Expr &origin,
                           VoidAccess bytes = VoidAccess::None);
  clang::Expr *call(llvm::StringRef name, clang::Expr *pointer,
                    std::uint64_t index, clang::SourceLocation at,
                    clang::Expr *place = nullptr);
  llvm::StringMap<clang::FunctionDecl *> markers;
  std::vector<Rewrite> rewrites;

public:
  /// Amendment 32: the conversions of a `void *` that say nothing of what the
  /// memory holds: to a local that is only compared, cleared, released and
  /// returned as a `void *`.
  llvm::DenseSet<const clang::CastExpr *> passing;
  /// Amendment 40: those of a new block whose object they only begin.
  llvm::DenseSet<const clang::CastExpr *> beginning;

private:
  llvm::DenseSet<const clang::Expr *> rewritten;
  llvm::DenseSet<const clang::FunctionDecl *> marked;
  llvm::DenseSet<const clang::FunctionDecl *> limited;
  llvm::DenseSet<const clang::CXXRecordDecl *> knownBases;
  /// The last of the unit's top-level declarations `bases` has read.
  const clang::Decl *basesRead = nullptr;
  /// The class templates read, whose instances `bases` reads as they are
  /// made, and the instances read.
  std::vector<const clang::ClassTemplateDecl *> classTemplates;
  llvm::DenseSet<const clang::CXXRecordDecl *> instancesRead;
};

/// RFC 0043 amendment 345: `p`, where `load` copies the struct `*p`, whose
/// members own blocks; null for anything else.
[[nodiscard]] const clang::VarDecl *copiedWhole(const clang::CastExpr &load,
                                                const clang::ASTContext &ast);

/// §3.2: what `union-pointer` and `bad-annotation` report.
using TypeRuleReport =
    std::function<void(clang::SourceLocation, llvm::StringRef rule,
                       const std::string &message, const std::string &note)>;
/// The rules of tagged unions over one safe function: no member's address,
/// no union apart from its tag, no member stored before its tag.
void checkTaggedUnions(clang::ASTContext &ast,
                       const clang::FunctionDecl &function,
                       const TypeRuleReport &report, FixPlanner *fixes);
/// §4, E9: the fix of a `union-pointer` error on the member `member` of a
/// union that has no tag: `WEAVEC_TAGGED_BY` and `WEAVEC_WHEN`, from the
/// tests of one of the struct's fields that every read of the union's
/// members in the unit is under (likely); the field's name in `tag`.
[[nodiscard]] std::optional<Want> tagWant(const clang::MemberExpr &member,
                                          clang::ASTContext &ast,
                                          std::string *tag);
/// The same rules over a global's initializer.
void checkTaggedExpression(clang::ASTContext &ast, const clang::Stmt &statement,
                           const TypeRuleReport &report);
/// `bad-annotation` for a struct's tagged unions.
void checkTaggedRecord(const clang::RecordDecl &record,
                       const TypeRuleReport &report);

} // namespace weavec::frontend

#endif // WEAVEC_LIB_FRONTEND_SAFETYPES_H

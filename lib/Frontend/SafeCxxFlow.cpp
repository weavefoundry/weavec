//===- SafeCxxFlow.cpp - Safe C++'s moves, borrows and views --------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0044 §5 to §9. One forward dataflow over Clang's CFG of a safe C++
// function (every expression an element, with the ends of locals' lifetimes
// and of temporaries), to a fixed point. The state is, for each local that
// is a view (a pointer, a reference, an iterator, a class that holds one),
// the owners it points at or into and what ended it, if anything did; and
// the objects that were moved. A final pass over the converged states
// reports `owner-moved`, `stale-borrow`, `call-alias`, `owner-path` and
// `escape`.
//
// A borrow's loan names a root (a local, a parameter, `this`, a temporary;
// with the member it went through, when it went through one) and says
// whether the borrow points at the root itself or into what it holds. A
// root that is destroyed or moved ends every loan of it; a root that is
// changed ends the loans into it.
//
// RFC 0046 adds threads. The state also holds the guards held on the
// locks of locked classes (a borrow of a locked member points into its
// guard too, and ends with it), and the locals each live thread object has
// been lent, to read or to write; a use of a lent local against its loan is
// `thread-lent`, a locked member used with no guard `lock-held`. At each
// thread start what crosses is checked (`thread-send`, `thread-share`).
//
//===----------------------------------------------------------------------===//

#include "SafeChanges.h"
#include "SafeCheckImpl.h"
#include "SafeCxxKinds.h"

#include "clang/AST/ASTLambda.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/ParentMap.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/Analysis/CFG.h"
#include "clang/Basic/Builtins.h"
#include "clang/Lex/Lexer.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/FormatVariadic.h"
#include "llvm/Support/SaveAndRestore.h"

#include <array>
#include <functional>
#include <map>
#include <set>
#include <tuple>

namespace weavec::frontend {

namespace {

namespace rule {
constexpr llvm::StringLiteral OwnerMoved = "owner-moved";
constexpr llvm::StringLiteral StaleBorrow = "stale-borrow";
constexpr llvm::StringLiteral CallAlias = "call-alias";
constexpr llvm::StringLiteral OwnerPath = "owner-path";
constexpr llvm::StringLiteral Escape = "escape";
constexpr llvm::StringLiteral CallArgs = "call-args";
constexpr llvm::StringLiteral ThreadSend = "thread-send";
constexpr llvm::StringLiteral ThreadShare = "thread-share";
constexpr llvm::StringLiteral ThreadLent = "thread-lent";
constexpr llvm::StringLiteral LockHeld = "lock-held";
constexpr llvm::StringLiteral NotModeled = "not-modeled";
} // namespace rule

/// RFC 0046 §6: `Guard` is a guard local a borrow of a locked member points
/// into as well.
enum class RootKind : std::uint8_t { Var, This, Temp, Guard, Global };

/// What a borrow points at or into.
struct Root {
  RootKind kind = RootKind::Var;
  /// The variable, or the temporary's expression; null for `this`.
  const void *base = nullptr;
  /// The member the borrow went through, when it names one (a guard's: the
  /// locked member, which another member's change leaves alone).
  const clang::FieldDecl *field = nullptr;
  /// Not the object but what a view kept in it points at, which the
  /// function was handed and nothing it does ends (a `std::string_view`
  /// parameter's string, where a view member of `*this` points).
  bool beyond = false;
  /// What a function returned that may be an object of the thread's own
  /// (RFC 0046 amendment 26); a null global's.
  bool perThread = false;
  /// RFC 0053 amendment 83: all of an object but these members of it: what a
  /// callable that one of them keeps may reach, and change.
  const CxxKinds::OwnFields *except = nullptr;
  /// Amendment 133: the member, of an object `level` levels into what the root
  /// holds, that the borrow went through (`node->names`, of a
  /// `std::unique_ptr`: at level 1).
  const clang::FieldDecl *part = nullptr;
  unsigned level = 0;
  /// Amendment 137: the member of `field`, an object in the root's own bytes,
  /// that the borrow went through (`state_.jobs`).
  const clang::FieldDecl *inner = nullptr;

  bool operator==(const Root &) const = default;
  /// The same place of the root, as far as is known.
  [[nodiscard]] bool same(const Root &other) const {
    return whole() == other.whole() && !elsewhere(other);
  }
  /// Without what is known below the root.
  [[nodiscard]] Root whole() const {
    Root root = *this;
    root.part = nullptr;
    root.level = 0;
    root.inner = nullptr;
    return root;
  }
  /// Two members of objects of one class at one level are apart, of one object
  /// or of two: neither of these is in the other.
  [[nodiscard]] bool elsewhere(const Root &other) const {
    return (level == other.level && twoMembers(part, other.part)) ||
           (field == other.field && twoMembers(inner, other.inner));
  }
  [[nodiscard]] static bool twoMembers(const clang::FieldDecl *a,
                                       const clang::FieldDecl *b) {
    return a != nullptr && b != nullptr && a != b &&
           a->getParent()->getCanonicalDecl() ==
               b->getParent()->getCanonicalDecl();
  }
  [[nodiscard]] bool overlaps(const Root &other) const {
    // RFC 0053 §7 (D6): "the globals" (a null base) overlaps every global.
    if (kind == RootKind::Global && other.kind == RootKind::Global &&
        (base == nullptr || other.base == nullptr))
      return true;
    return kind == other.kind && base == other.base && beyond == other.beyond &&
           (field == nullptr || other.field == nullptr ||
            field == other.field) &&
           !leaves(other) && !other.leaves(*this) && !elsewhere(other);
  }
  /// `other` is a member this root is not.
  [[nodiscard]] bool leaves(const Root &other) const {
    return except != nullptr && other.field != nullptr &&
           except->contains(other.field);
  }
  [[nodiscard]] const clang::VarDecl *variable() const {
    return kind == RootKind::Var ? static_cast<const clang::VarDecl *>(base)
                                 : nullptr;
  }
  [[nodiscard]] const clang::VarDecl *guard() const {
    return kind == RootKind::Guard ? static_cast<const clang::VarDecl *>(base)
                                   : nullptr;
  }
};

struct Loan {
  Root root;
  /// 0: at the root itself (ended only when it is destroyed or moved).
  /// 1: into what the root holds (ended when the root changes). 2 and
  /// more: into what an object at the level above holds (ended when that
  /// object changes too): an element's own buffer, below a container's.
  unsigned depth = 0;
  /// Bit N: from the object at depth N - 1 to what is at depth N the borrow
  /// went through a pointer whose object lies apart (`std::unique_ptr`),
  /// and stays where it is when the pointer is moved (amendment 17).
  std::uint8_t apart = 0;
  /// Amendment 98: a call whose body the unit does not have gave it: it may be
  /// at `depth`, or deeper in the root.
  bool deeper = false;
  /// Amendment 110: it was taken from a view that writes nothing (a
  /// `std::string_view`): nor does what keeps it.
  bool reads = false;
  /// Amendment 107: a local through which it is reached: what the local, an
  /// object the borrow's holder refers to, borrows itself.
  const clang::VarDecl *via = nullptr;
  static constexpr unsigned Deepest = 6;
  /// From an object to its member `field`.
  void select(const clang::FieldDecl &field) {
    if (root.except != nullptr)
      return;
    if (depth == 0 && root.field == nullptr) {
      root.field = &field;
    } else if (depth == 0) {
      if (root.inner == nullptr && !root.beyond && !deeper &&
          root.field->getType()->isRecordType() &&
          !field.getParent()->isUnion())
        root.inner = &field;
    } else if (depth < Deepest && !deeper && root.part == nullptr &&
               !field.getParent()->isUnion()) {
      root.part = &field;
      root.level = depth;
    }
  }
  /// Some object `below` or more levels under `level` on the borrow's way is
  /// reached so.
  [[nodiscard]] bool apartBelow(unsigned level, unsigned below) const {
    for (unsigned at = level + below; at <= depth; ++at)
      if ((static_cast<unsigned>(apart) >> at & 1U) != 0)
        return true;
    return false;
  }
  bool operator==(const Loan &) const = default;
};
using Loans = llvm::SmallVector<Loan, 2>;

/// What ended a borrow.
struct End {
  enum class Why : std::uint8_t {
    None,
    Changed,
    Called,
    Destroyed,
    Moved,
    Unlocked,
    /// RFC 0047 §5.2 (S): the characters of a string the function does not
    /// own, at a call that may reach the string.
    Characters,
    /// RFC 0052 §4.1: a call that reaches the root through a view it is
    /// given (`with`), or through its object.
    Reached,
    /// RFC 0053 amendment 106: a call that reaches the root through a
    /// polymorphic object that a view of `const` it is given leads to.
    Object,
    /// RFC 0052 §5.1: a call of a lambda the function sees (`with`), or
    /// one it is passed to.
    Runs,
    /// RFC 0053 amendment 109: a change through another parameter (`root`),
    /// which may refer to the object that `kept` does.
    Shared,
    /// RFC 0068 §3: a change through another pointer to an object of an
    /// aliased class.
    Aliased
  };
  Why why = Why::None;
  clang::SourceLocation at;
  Root root;
  /// The function that changed the root.
  const clang::NamedDecl *by = nullptr;
  /// The view or the callable it changed the root through.
  const clang::Expr *with = nullptr;
  Root kept = {};
  bool operator==(const End &) const = default;
};

/// Whether a value was loaded from a pointer member or element: a reference
/// (§8). RFC 0068 §3: and the aliased classes of the objects that such a
/// pointer, or a shared one, led to, with the member and how deep into what
/// they own the value points.
struct Reference {
  struct Object {
    const clang::CXXRecordDecl *record = nullptr;
    unsigned depth = 0;
    const clang::FieldDecl *field = nullptr;
    /// A shared pointer led there: its block stays while that does.
    bool shared = false;
    /// Another led on from there.
    bool passed = false;
    bool operator==(const Object &) const = default;
  };
  bool is = false;
  llvm::SmallVector<Object, 1> into;

  Reference() = default;
  // NOLINTNEXTLINE(google-explicit-constructor,hicpp-explicit-conversions,cppcoreguidelines-explicit-constructor,misc-explicit-constructor)
  Reference(bool given) : is(given) {}
  // NOLINTNEXTLINE(google-explicit-constructor,hicpp-explicit-conversions,cppcoreguidelines-explicit-constructor,misc-explicit-constructor)
  operator bool() const { return is; }
  Reference &operator|=(const Reference &other) {
    is = is || other.is;
    for (const auto &each : other.into)
      if (!llvm::is_contained(into, each))
        into.push_back(each);
    return *this;
  }
  /// (One level is told from none: `into` stays small.)
  void deepen() {
    each([](Object &object) { object.depth = 1; });
  }
  /// The value is in `field` of what it was.
  void select(const clang::FieldDecl &field) {
    each([&](Object &object) {
      if (object.depth == 0 && object.field == nullptr)
        object.field = &field;
    });
  }
  [[nodiscard]] static Reference at(const clang::CXXRecordDecl *record,
                                    unsigned depth) {
    Reference made = true;
    made.into.push_back({.record = record, .depth = depth});
    return made;
  }
  /// A shared pointer in it leads to an object of an aliased class.
  void follow(const clang::CXXRecordDecl *record) {
    each([](Object &object) { object.passed = true; });
    if (const Object led = {.record = record, .shared = true};
        !llvm::is_contained(into, led))
      into.push_back(led);
  }
  bool operator==(const Reference &) const = default;

private:
  void each(llvm::function_ref<void(Object &)> change) {
    const auto all = std::exchange(into, {});
    for (Object object : all) {
      change(object);
      if (!llvm::is_contained(into, object))
        into.push_back(object);
    }
  }
};

struct Borrow {
  Loans loans;
  Reference reference = false;
  /// Taken through a shared pointer, whose object has other owners.
  bool shared = false;
  End end;
  /// RFC 0068, amendment 5: into what an aliased object owns, which a call may
  /// have changed since by a path that no rule follows.
  bool crossed = false;
};

/// A value: where a view points, or which object a glvalue names.
struct Value {
  Loans loans;
  Reference reference = false;
  /// RFC 0047 §5.2 (W): reached through a shared pointer, however the
  /// pointer itself was reached (a member, an element, `std::get_if`).
  bool shared = false;
  /// The borrow locals it was read through.
  llvm::SmallVector<const clang::VarDecl *, 2> through;

  void add(const Loan &loan) {
    if (!llvm::is_contained(loans, loan))
      loans.push_back(loan);
  }
  void add(const Value &other) {
    for (const Loan &loan : other.loans)
      add(loan);
    reference |= other.reference;
    shared |= other.shared;
    for (const clang::VarDecl *variable : other.through)
      if (!llvm::is_contained(through, variable))
        through.push_back(variable);
  }
  /// Into what these objects hold; `apart`, what these pointers own.
  [[nodiscard]] Value inside(bool apart = false) const {
    Value value = *this;
    value.reference.deepen();
    for (Loan &loan : value.loans) {
      // (What a callable captured is the object, wherever the callable is.)
      if (loan.root.except != nullptr)
        continue;
      if (apart && loan.depth < Loan::Deepest)
        loan.apart |= static_cast<std::uint8_t>(1U << (loan.depth + 1));
      loan.depth = std::min(loan.depth + 1, Loan::Deepest);
    }
    Value unique;
    unique.add(value);
    return unique;
  }
};

/// What a change of an object ends: the borrows into it; those of the
/// object as well; or, when it only moves its elements to other storage,
/// or moves the object itself, all of either but the borrows of what a
/// pointer in them owns (amendment 17); or only the iterators of a container
/// whose elements stay where they are; or nothing, though the object
/// changes.
enum class Ends : std::uint8_t {
  Into,
  All,
  Elements,
  Itself,
  Iterators,
  Nothing
};

/// RFC 0053, amendment 51: what a call of a member function of the program
/// whose body the unit has does to its object, read from the body: every
/// change of what `*this` owns (`object`, whose root is `*this`), and what in
/// it the result points into.
struct MemberFacts {
  struct Change {
    Loan object;
    Ends ends = Ends::Into;
    /// The members of `*this` that hold no view there (amendment 84).
    llvm::SmallVector<const clang::FieldDecl *, 2> empty;
    /// Made by another member function of the class, on `*this`.
    bool byOwn = false;
    /// The type of the object, if it is known (amendment 98).
    clang::QualType type;
    bool operator==(const Change &) const = default;
  };
  bool known = false;
  llvm::SmallVector<Change, 2> changes;
  /// Only parts of `*this` (or null); nothing when it is not known.
  std::optional<Value> returns;
  /// The parts of `*this` it may return, beside what its arguments name
  /// (`name.empty() ? name_ : name`); nothing when they are not known.
  std::optional<Value> returnsPart;
  /// The parts of `*this`, and what the references and views in it lead to
  /// (`return catalog_.table(name);`); nothing when it is not known.
  std::optional<Value> returnsReached;
  /// Amendment 93: its result, a reference, a pointer or a view, points only
  /// into `*this`, or where the views in it do (or is null).
  bool returnsOwn = false;
  /// It may call, or destroy, a polymorphic object it holds or is given,
  /// which reaches what that was made from (amendment 57).
  bool runs = false;
  /// It may change what a parameter of its own names or points to.
  bool changesGiven = false;
  /// It may change what a view in `*this` points to, or something else that is
  /// neither a parameter's nor a part of `*this`.
  bool changesHeld = false;
  /// The parameters, by their index, whose borrows it may store outside its
  /// own locals (amendment 64).
  llvm::SmallVector<unsigned, 2> stored;
  /// Those of them it may store outside `*this` too (amendment 91).
  llvm::SmallVector<unsigned, 2> storedBeyond;
  /// The places in `*this` it may store a borrow of there, and whether of
  /// what the views in `*this` point to.
  llvm::SmallVector<Loan, 2> storedOwn;
  bool storedViews = false;
  /// Amendment 84: the borrows of parts of `*this`, and of what the views in
  /// it point to, that it stores outside `*this`, and that it returns.
  llvm::SmallVector<Loan, 2> leaves;
  llvm::SmallVector<Loan, 2> given;
  /// It returns, or stores so, something that hides what it holds.
  bool hides = false;
  /// Every borrow that it returns (amendment 126).
  Value result;
};

using Place = std::pair<const clang::VarDecl *, const clang::FieldDecl *>;

/// RFC 0046 §5: a local a thread object has been lent, to write or to read,
/// at a thread start.
struct Lend {
  const clang::VarDecl *local = nullptr;
  bool write = true;
  clang::SourceLocation at;
  /// Amendment: only the element at this loop counter's value, which each
  /// iteration of its loop lends anew from the same capture.
  const clang::VarDecl *slot = nullptr;
  bool operator==(const Lend &) const = default;
};
using Lends = llvm::SmallVector<std::pair<const clang::VarDecl *, Lend>, 2>;

struct Flow {
  bool reached = false;
  llvm::DenseMap<const clang::VarDecl *, Borrow> borrows;
  /// Moved objects: a local or parameter (null: `this`) and a member of it
  /// (null: all of it), and where.
  std::map<Place, clang::SourceLocation> moved;
  /// RFC 0046 §5: each live thread object's loans (a local, a container of
  /// thread objects, the result of a `spawns` function), held on some path.
  Lends lends;
  /// §6: the guards held on every path.
  llvm::SmallVector<HeldGuard, 2> guards;
  /// §8: the locals and parameters whose type hides what they hold
  /// (`CxxKinds::hides`) and that hold, on every path, only what may be
  /// handed to another thread.
  llvm::SmallVector<const clang::VarDecl *, 2> sent;
  /// A thread may have started on some path (a constructor that started
  /// one is no longer alone with its object).
  bool started = false;
  /// RFC 0053, amendment 84: the members of `*this` that hold no view, on
  /// every path: cleared, or not stored in yet by a constructor.
  llvm::SmallVector<const clang::FieldDecl *, 2> empty;
  /// Amendment 88: the borrows of what a parameter owns that members of
  /// `*this` keep, on some path.
  llvm::SmallVector<std::pair<const clang::FieldDecl *, Borrow>, 1> kept;
};

} // namespace

/// The unit's `MemberFacts`, each found once, where first asked for.
struct CalleeFacts {
  /// Amendment 85: what the callables in the locals of a function hold, for
  /// the lambdas written in it.
  std::map<const clang::VarDecl *, Loans> held;
  /// Amendment 101: the lambdas whose bodies change nothing they captured.
  std::map<const clang::CXXRecordDecl *, bool> reads;
  /// Amendment 126: what the lambdas that make polymorphic objects return.
  std::map<const clang::LambdaExpr *, std::optional<Value>> returned;
  std::map<const clang::FunctionDecl *, MemberFacts> of;
  /// The bodies being read, one for the sake of another. A function that
  /// reaches itself is read with what is known of it so far (nothing, at
  /// first), again until nothing grows.
  struct Reading {
    const clang::FunctionDecl *function;
    MemberFacts sofar;
    /// The first of `reading` whose facts so far this one used.
    std::size_t used;
    /// When its current round began, by `reads`.
    unsigned since;
  };
  std::vector<Reading> reading;
  /// What is known of functions that reach one that is still being read, each
  /// read once in a round of that one (amendment 103).
  struct Partly {
    MemberFacts facts;
    std::size_t used = 0;
    unsigned at = 0;
  };
  std::map<const clang::FunctionDecl *, Partly> partly;
  /// How many bodies were read, and how many of those said more than before.
  unsigned bodies = 0;
  unsigned grown = 0;
  /// Whether a function may call a callable in an object it is given
  /// (RFC 0053, amendment 83).
  std::map<const clang::FunctionDecl *, bool> calls;
  /// Whether a member may keep a view into another (amendment 84), at a depth
  /// and with what is apart on the way; and why not.
  std::map<std::tuple<const clang::FieldDecl *, const clang::FieldDecl *,
                      unsigned, unsigned>,
           std::pair<bool, std::string>>
      kept;
  /// Whether a function is as good when a call of a callable it is given moves
  /// what it reaches by another parameter, or its object (amendment 94).
  std::map<std::tuple<const clang::ParmVarDecl *, const clang::ParmVarDecl *>,
           bool>
      outlasts;
};

static bool join(Flow &into, const Flow &from) {
  if (!from.reached)
    return false;
  if (!into.reached) {
    into = from;
    return true;
  }
  bool changed = false;
  for (const auto &[variable, borrow] : from.borrows) {
    const auto [found, inserted] = into.borrows.try_emplace(variable, borrow);
    if (inserted) {
      changed = true;
      continue;
    }
    Borrow &mine = found->second;
    for (const Loan &loan : borrow.loans)
      if (!llvm::is_contained(mine.loans, loan)) {
        mine.loans.push_back(loan);
        changed = true;
      }
    Reference both = mine.reference;
    both |= borrow.reference;
    if (!(both == mine.reference)) {
      mine.reference = std::move(both);
      changed = true;
    }
    if (borrow.shared && !mine.shared) {
      mine.shared = true;
      changed = true;
    }
    if (borrow.crossed && !mine.crossed) {
      mine.crossed = true;
      changed = true;
    }
    if (borrow.end.why != End::Why::None && mine.end.why == End::Why::None) {
      mine.end = borrow.end;
      changed = true;
    }
  }
  for (const auto &entry : from.moved)
    changed |= into.moved.insert(entry).second;
  for (const auto &entry : from.lends)
    if (!llvm::is_contained(into.lends, entry)) {
      into.lends.push_back(entry);
      changed = true;
    }
  if (from.started && !into.started) {
    into.started = true;
    changed = true;
  }
  for (const auto &[field, borrow] : from.kept) {
    auto *const mine = llvm::find_if(
        into.kept, [&](const auto &each) { return each.first == field; });
    if (mine == into.kept.end()) {
      into.kept.emplace_back(field, borrow);
      changed = true;
      continue;
    }
    for (const Loan &loan : borrow.loans)
      if (!llvm::is_contained(mine->second.loans, loan)) {
        mine->second.loans.push_back(loan);
        changed = true;
      }
    if (borrow.end.why != End::Why::None &&
        mine->second.end.why == End::Why::None) {
      mine->second.end = borrow.end;
      changed = true;
    }
  }
  const std::size_t guards = into.guards.size();
  llvm::erase_if(into.guards, [&](const HeldGuard &guard) {
    return !llvm::is_contained(from.guards, guard);
  });
  const std::size_t sent = into.sent.size();
  llvm::erase_if(into.sent, [&](const clang::VarDecl *variable) {
    return !llvm::is_contained(from.sent, variable);
  });
  const std::size_t empty = into.empty.size();
  llvm::erase_if(into.empty, [&](const clang::FieldDecl *field) {
    return !llvm::is_contained(from.empty, field);
  });
  return changed || into.guards.size() != guards || into.sent.size() != sent ||
         into.empty.size() != empty;
}

static const clang::Expr *strip(const clang::Expr *expression) {
  while (expression != nullptr) {
    const clang::Expr *inner = expression->IgnoreParens();
    if (const auto *cleanups = llvm::dyn_cast<clang::ExprWithCleanups>(inner))
      inner = cleanups->getSubExpr();
    else if (const auto *bind =
                 llvm::dyn_cast<clang::CXXBindTemporaryExpr>(inner))
      inner = bind->getSubExpr();
    else if (const auto *opaque = llvm::dyn_cast<clang::OpaqueValueExpr>(inner);
             opaque != nullptr && opaque->getSourceExpr() != nullptr)
      inner = opaque->getSourceExpr();
    if (inner == expression)
      break;
    expression = inner;
  }
  return expression;
}

/// `std::move`, `std::forward`, `std::addressof` and their kin: the result
/// is the argument.
static bool passesThrough(const clang::CallExpr &call) {
  switch (call.getBuiltinCallee()) {
  case clang::Builtin::BImove:
  case clang::Builtin::BImove_if_noexcept:
  case clang::Builtin::BIforward:
  case clang::Builtin::BIforward_like:
  case clang::Builtin::BIas_const:
  case clang::Builtin::BIaddressof:
  case clang::Builtin::BI__addressof:
  case clang::Builtin::BI__builtin_addressof:
    return call.getNumArgs() == 1;
  default:
    return false;
  }
}

namespace {

/// A call, a member call, an operator call or a construction, with each
/// argument beside its parameter.
struct Call {
  const clang::FunctionDecl *callee = nullptr;
  const clang::CXXMethodDecl *method = nullptr;
  /// The object of a member call (a pointer for `p->f()`).
  const clang::Expr *object = nullptr;
  struct Argument {
    const clang::Expr *expression;
    const clang::ParmVarDecl *parameter;
  };
  llvm::SmallVector<Argument, 4> arguments;
  clang::SourceLocation at;
  /// The library's function object called (`std::ranges::find`), whose
  /// `operator()` stands for a function.
  const clang::Expr *functionObject = nullptr;
  /// What is called where no declaration is: through a pointer to a function
  /// or to a member function (then of `object`, with no `method`).
  const clang::FunctionProtoType *type = nullptr;
};

class CxxFlow {
public:
  CxxFlow(clang::ASTContext &ast, CxxKinds &kinds,
          const clang::FunctionDecl &function, const clang::Stmt &body,
          const clang::LambdaExpr *lambda, const RuleReport &report)
      : ast(ast), kinds(kinds), function(function), body(body),
        writtenAs(lambda), report(report),
        // ParentMap and the CFG take a mutable body; neither changes it.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        parents(const_cast<clang::Stmt *>(&body)) {
    mapInstances(&body);
    if (const auto *constructor =
            llvm::dyn_cast<clang::CXXConstructorDecl>(&function))
      for (const clang::CXXCtorInitializer *each : constructor->inits())
        if (each->getInit() != nullptr)
          parents.addStmt(each->getInit());
  }

  /// Whether the dataflow settled.
  bool run() {
    collectAssigned(&body);
    clang::CFG::BuildOptions options;
    options.setAllAlwaysAdd();
    options.AddLifetime = true;
    options.AddImplicitDtors = true;
    options.AddTemporaryDtors = true;
    options.AddInitializers = true;
    // §10: a handler is reached from each call of its try block that may
    // throw, with what was moved and ended by then.
    options.AddEHEdges = true;
    const std::unique_ptr<clang::CFG> cfg = clang::CFG::buildCFG(
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        &function, const_cast<clang::Stmt *>(&body), &ast, options);
    graph = cfg.get();
    return graph != nullptr && solve();
  }

  /// Checks the lambda whose body this is, which initializes `kept`, a member
  /// of the object it captures.
  void checkOwn(const clang::LambdaExpr &lambda, const clang::FieldDecl &kept) {
    emit = true;
    changesOwn(lambda, kept);
  }

  /// Checks the default initializer `body` of `field` (amendment 84).
  void checkDefault(const clang::FieldDecl &field, const clang::Expr &init) {
    emit = true;
    Flow flow;
    flow.reached = true;
    Value target;
    target.loans.push_back(
        {.root = {.kind = RootKind::This, .field = &field}, .depth = 0});
    (void)pointsIntoItself(target, held(flow, field.getType(), &init),
                           field.getType(), field.getLocation(),
                           "'" + field.getNameAsString() + "'");
  }

  /// Amendment 94: no error in the body, were each call of its parameter
  /// `callable` to change the maps in `place`, a parameter or (null) `*this`,
  /// which ends the iterators into it.
  [[nodiscard]] bool standsMoves(const clang::ParmVarDecl &callable,
                                 const clang::ParmVarDecl *place) {
    if (!onlyCalls(&body, callable, /*within=*/false))
      return false;
    movedBy = &callable;
    movingPlace = place;
    return run() && !disturbed;
  }

  /// The facts of the member function, for its callers; nothing is reported.
  [[nodiscard]] MemberFacts facts() {
    MemberFacts found;
    const clang::QualType type = function.getReturnType();
    if (CxxKinds::pointerLike(type) || kinds.pureView(type))
      found.returns.emplace();
    found.returnsPart = found.returns;
    if (kinds.tracked(type) || CxxKinds::pointerLike(type))
      found.returnsReached.emplace();
    found.returnsOwn = found.returns.has_value();
    observed = &found;
    found.known = run();
    observed = nullptr;
    if (!found.known)
      return {};
    return found;
  }

private:
  clang::ASTContext &ast;
  CxxKinds &kinds;
  const clang::FunctionDecl &function;
  const clang::Stmt &body;
  /// The lambda whose body this is, if it is one.
  const clang::LambdaExpr *writtenAs;
  const RuleReport &report;
  clang::ParentMap parents;
  const clang::CFG *graph = nullptr;
  /// Where `facts` keeps what it finds.
  MemberFacts *observed = nullptr;
  /// `standsMoves`: what it asks about, and whether a call of the callable ends
  /// what is in use.
  const clang::ParmVarDecl *movedBy = nullptr;
  const clang::ParmVarDecl *movingPlace = nullptr;
  bool disturbed = false;
  bool emit = false;
  bool ofObject = false;
  /// RFC 0046, amendment 47: while `constUse` answers for a local that is lent
  /// to a thread, a use of a shareable object that the local owns changes
  /// nothing of the local.
  bool sharesObjects = false;
  /// The function is a `const` member function or an accessor (§6): it
  /// changes nothing `*this` owns.
  bool readOnlyThis = false;
  /// `changedBy` asks only for what a callable changes through references,
  /// pointers, iterators and owners: through a pointer that an object keeps it
  /// changes no owner (`owner-path`).
  bool byName = false;
  /// `leavesPart` asks for a body that borrows nothing in the part either:
  /// `const auto &kids = node.kids;` changes nothing, and is one.
  bool alsoReads = false;
  bool addsToMaps = false;
  /// Names that are assigned as a whole where they stand: not uses.
  llvm::DenseSet<const clang::Expr *> assigned;
  /// The variables so assigned anywhere in the function.
  llvm::DenseSet<const clang::VarDecl *> assignedLocals;
  llvm::DenseSet<const clang::VarDecl *> reseated;
  /// One report for each borrow and what ended it.
  std::set<std::pair<const clang::VarDecl *, unsigned>> reported;

  //===--------------------------------------------------------------------===//
  // Names and reports
  //===--------------------------------------------------------------------===//

  void error(clang::SourceLocation at, llvm::StringRef id,
             const std::string &message, clang::SourceLocation noteAt,
             const std::string &note) {
    // (Two rules may meet in one statement.)
    if (emit && said.insert({ast.getSourceManager().getExpansionLineNumber(at),
                             message})
                    .second)
      report(at, id, message, noteAt, note);
  }
  std::set<std::pair<unsigned, std::string>> said;

  [[nodiscard]] std::string nameOf(const Root &root) const {
    std::string name;
    if (root.kind == RootKind::Temp) {
      const auto *temporary = static_cast<const clang::Expr *>(root.base);
      if (CxxKinds::anyLambda(temporary->getType()))
        return "a temporary lambda";
      return "a temporary '" + shownType(temporary->getType(), ast) + "'";
    }
    if (const clang::VarDecl *guard = root.guard())
      return "'" + guard->getNameAsString() + "'";
    if (root.kind == RootKind::Global && root.except != nullptr)
      return "an object reached through a pointer";
    if (root.kind == RootKind::Global)
      return root.base == nullptr
                 ? std::string("a global")
                 : "the global '" +
                       static_cast<const clang::VarDecl *>(root.base)
                           ->getNameAsString() +
                       "'";
    if (const clang::VarDecl *variable = root.variable())
      name = loopRange(*variable).value_or(variable->getNameAsString());
    if (root.field != nullptr)
      name += (name.empty() ? "" : ".") + root.field->getNameAsString();
    if (name.empty())
      name = "this object";
    return "'" + name + "'";
  }

  /// A variable's name; of a structured binding, the names it binds.
  [[nodiscard]] static std::string nameOf(const clang::VarDecl &variable) {
    const auto *bound = llvm::dyn_cast<clang::DecompositionDecl>(&variable);
    if (bound == nullptr)
      return "'" + variable.getNameAsString() + "'";
    std::string names;
    for (const clang::BindingDecl *each : bound->bindings())
      names += (names.empty() ? "" : ", ") + each->getNameAsString();
    return "'[" + names + "]'";
  }

  /// RFC 0046 §5: whether the range-for whose hidden variable this is only
  /// reads its range.
  [[nodiscard]] std::optional<bool> rangeReads(const clang::VarDecl &variable) {
    if (!variable.isImplicit())
      return std::nullopt;
    for (const clang::Stmt *up = variable.getInit(); up != nullptr;
         up = parents.getParent(up))
      if (const auto *loop = llvm::dyn_cast<clang::CXXForRangeStmt>(up)) {
        // (`for (auto &each : stores) each->put(1);`: amendment 47.)
        const llvm::SaveAndRestore<bool> shares(sharesObjects, true);
        return loopReads(*loop, 0, false);
      }
    return std::nullopt;
  }

  /// The local a range-for's hidden variable iterates, if it is one.
  [[nodiscard]] static const clang::VarDecl *
  rangeLocal(const clang::VarDecl &variable) {
    const auto *named = variable.getInit() == nullptr
                            ? nullptr
                            : llvm::dyn_cast<clang::DeclRefExpr>(
                                  variable.getInit()->IgnoreParenImpCasts());
    return named == nullptr ? nullptr
                            : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
  }

  /// The range a range-for's hidden variable iterates, as written.
  [[nodiscard]] std::optional<std::string>
  loopRange(const clang::VarDecl &variable) const {
    if (!variable.isImplicit())
      return std::nullopt;
    for (const clang::Stmt *up = variable.getInit(); up != nullptr;
         up = parents.getParent(up))
      if (const auto *loop = llvm::dyn_cast<clang::CXXForRangeStmt>(up)) {
        if (const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(
                loop->getRangeInit()->IgnoreParenImpCasts()))
          return named->getDecl()->getNameAsString();
        // (Without the quotes.)
        const std::string range = spell(loop->getRangeInit(), ast);
        return range.substr(1, range.size() - 2);
      }
    return std::nullopt;
  }

  [[nodiscard]] static std::string called(const clang::NamedDecl *by) {
    return by == nullptr ? "a call" : "'" + by->getNameAsString() + "'";
  }

  [[nodiscard]] static std::string callTo(const clang::NamedDecl *by) {
    return by == nullptr ? "a call" : "the call to " + called(by);
  }

  void reportStale(const clang::VarDecl &variable, clang::SourceLocation at,
                   const End &end) {
    if (!emit || !reported.emplace(&variable, end.at.getRawEncoding()).second)
      return;
    const std::string owner = nameOf(end.root);
    const std::optional<std::string> loop = loopRange(variable);
    // (The loop over a local whose borrow ended the same way, reported.)
    if (const clang::VarDecl *range = loop ? rangeLocal(variable) : nullptr;
        range != nullptr && reported.contains({range, end.at.getRawEncoding()}))
      return;
    const std::string name = loop ? "'" + *loop + "'" : nameOf(variable);
    std::string message;
    std::string note;
    switch (end.why) {
    case End::Why::Changed:
      message = loop ? "the loop over '" + *loop + "' continues after " +
                           called(end.by) + " may have changed " + owner
                     : name + " points into " + owner + ", which " +
                           called(end.by) + " may have changed";
      note = loop ? "changed here; loop by index, or collect what to add or "
                    "remove and apply it after the loop"
                  : "changed here; take " + name +
                        " again after this, or keep an index instead of a "
                        "reference";
      break;
    case End::Why::Called:
      // RFC 0053 §7 (D6): a call of the program may change a global.
      if (end.root.kind == RootKind::Global && !loop) {
        message = name + " points into " + owner + ", which " + callTo(end.by) +
                  " may change";
        note = "called here; take " + name +
               " again after the call, or copy what is needed before it";
        break;
      }
      if (end.root.kind == RootKind::Guard) {
        message =
            (loop ? "the loop over '" + *loop + "' continues after"
                  : name + " points into what " + owner + " guards, and") +
            " " + callTo(end.by) +
            (loop ? ", which may lock again what " + owner +
                        " locks and change it"
                  : " may lock it again and change it");
        note = "called here; copy what is needed before the call, or guard it "
               "with a 'std::mutex', which the thread that holds it cannot "
               "lock again";
        break;
      }
      message = loop ? "the loop over '" + *loop + "' continues after " +
                           callTo(end.by) +
                           ", which may change "
                           "what " +
                           owner + " owns"
                     : name + " was taken from " + owner + " before " +
                           callTo(end.by) + ", which may change what " + owner +
                           " owns";
      note = "take the borrow again after the call, or declare the "
             "parameter 'const' if " +
             (end.by == nullptr ? "it" : called(end.by)) + " changes nothing";
      break;
    case End::Why::Destroyed:
      message = name + " points into " + owner +
                (end.root.kind == RootKind::Temp
                     ? ", which was destroyed at the end of its statement"
                     : ", whose lifetime has ended");
      note = end.root.kind == RootKind::Temp
                 ? "the temporary is destroyed here; keep it in a local "
                   "that lives as long as " +
                       name
                 : owner +
                       " is destroyed here; declare it in the scope "
                       "that uses " +
                       name;
      break;
    case End::Why::Moved:
      if (end.with != nullptr) {
        message = name + " points into " + owner + ", and " +
                  spell(end.with, ast) + " was moved";
        note = "moved here; take " + name +
               " from the object it was moved to, or copy it before";
        break;
      }
      message = name + " points into " + owner + ", which was moved";
      note = "moved here; take " + name + " from the object it was moved to";
      break;
    case End::Why::Unlocked:
      // RFC 0046 §6.
      message = name + " was taken under the lock " + owner +
                ", which was released here";
      note = "released here; take " + name +
             " again under the lock, or copy what is needed while it is "
             "held";
      break;
    case End::Why::Reached: {
      // RFC 0053 §1, §6: a call through a pointer to a member function; a
      // virtual call that is not final.
      const auto *method = llvm::dyn_cast_or_null<clang::CXXMethodDecl>(end.by);
      std::string the = callTo(end.by);
      if (end.by == nullptr)
        the = "the call through a pointer to a member function";
      else if (method != nullptr && method->isVirtual() &&
               !method->hasAttr<clang::FinalAttr>() &&
               !method->getParent()->hasAttr<clang::FinalAttr>())
        the = "the virtual call to " + called(end.by);
      message =
          loop ? "the loop over '" + *loop + "' continues after " + the +
                     ", which may reach " + owner
               : name + " points into " + owner + ", which " + the +
                     " may reach" +
                     (end.with != nullptr ? " through " + spell(end.with, ast)
                                          : std::string(" through its object"));
      note = "called here; take " + name +
             " again after the call, or give the call a view of what is "
             "'const' ('std::span<const T>', 'const T *')" +
             (the.starts_with("the virtual")
                  ? std::string("; or call through a 'final' class, whose "
                                "override the rules see")
                  : std::string());
      break;
    }
    case End::Why::Object: {
      std::string which = "the call's object";
      if (end.with != nullptr)
        which = end.with->isPRValue() ? "what the call is given"
                                      : spell(end.with, ast);
      message = (loop ? "the loop over '" + *loop + "' continues after "
                      : name + " points into " + owner + ", and ") +
                callTo(end.by) + (loop ? ", which" : "") +
                " may call an object that " + which + " refers to, made from " +
                owner;
      note = "called here; take " + name +
             " again after the call, or make the object from what is 'const'";
      break;
    }
    case End::Why::Runs: {
      // (A step of another loop, which nobody wrote as a call.)
      const auto *named = end.with == nullptr
                              ? nullptr
                              : llvm::dyn_cast<clang::DeclRefExpr>(
                                    end.with->IgnoreParenImpCasts());
      const auto *hidden =
          named == nullptr ? nullptr
                           : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
      const std::optional<std::string> steps =
          hidden != nullptr ? loopRange(*hidden) : std::nullopt;
      if (steps) {
        const std::string step = "a step of the loop over '" + *steps +
                                 "', whose callable may change " + owner;
        message = loop ? "the loop over '" + *loop + "' continues after " + step
                       : name + " was taken from " + owner + " before " + step;
        note = "the step is here; let what '" + *steps +
               "' calls take what it reads by reference to 'const', or finish "
               "that loop before this one goes on";
        break;
      }
      const std::string callable =
          end.with != nullptr ? callableName(end.with) : "a lambda";
      const bool direct =
          end.by != nullptr && llvm::isa<clang::CXXMethodDecl>(end.by) &&
          llvm::cast<clang::CXXMethodDecl>(end.by)->getOverloadedOperator() ==
              clang::OO_Call;
      const std::string runs =
          direct ? "the call of " + callable
                 : callTo(end.by) + ", which may call " + callable;
      // RFC 0053 §1: a callable whose body the function did not write may
      // change what its loans reach.
      const std::string changes =
          end.with == nullptr || lambdaOf(end.with) != nullptr
              ? ", which changes " + owner
              : ", which may change what " + callable + " holds, " + owner;
      message = loop ? "the loop over '" + *loop + "' continues after " + runs +
                           changes
                     : name + " was taken from " + owner + " before " + runs +
                           changes;
      note = "called here; take " + name +
             " again after the call, or let the lambda return what to change "
             "and change " +
             owner + " after the call";
      break;
    }
    case End::Why::Aliased:
      message = (loop ? "the loop over '" + *loop + "' continues after "
                      : name + " points into what an object of a "
                               "WEAVEC_ALIASED class owns, which ") +
                called(end.by) +
                (loop ? ", which may change it through another pointer"
                      : " may have changed through another pointer to it");
      note = "changed here; copy what is needed before it, or take " + name +
             " again after it";
      break;
    case End::Why::Shared: {
      const std::string which = nameOf(end.kept);
      message = (loop ? "the loop over '" + *loop + "' continues after "
                      : name + " points into " + which + ", which ") +
                callTo(end.by) +
                (loop ? ", which may change " + which : " may change") +
                " through " + owner;
      note = "called here; " + which + " and " + owner +
             " may refer to one object, or to two that share a part; take " +
             name + " again after the call, or copy what is needed before it";
      break;
    }
    case End::Why::Characters:
      message = name + " points at the characters of " + owner + ", which " +
                callTo(end.by) + " may have moved";
      note = "called here; take " + name +
             " again after the call, or keep an index into the string";
      break;
    case End::Why::None:
      return;
    }
    report(at, rule::StaleBorrow, message, end.at,
           note +
               heldBy(variable.getType(), end.why == End::Why::Destroyed &&
                                              end.root.kind == RootKind::Temp));
  }

  /// Which member of a class of the program makes an object of it hold a
  /// borrow, for a note.
  /// `lent`: whether to say how a function lends a view.
  [[nodiscard]] std::string heldBy(clang::QualType type, bool lent = false) {
    type = type.getNonReferenceType();
    const clang::FieldDecl *member = kinds.borrowingMember(type);
    if (member == nullptr || member->getParent()->isLambda())
      return "";
    // (Amendment 108: which it may have been given for a call only.)
    return "; what " + typeName(type) + " borrows is in the member '" +
           member->getNameAsString() + "' of '" +
           member->getParent()->getNameAsString() + "', a " +
           typeName(member->getType()) +
           (lent && !type->isAggregateType()
                ? "; a function that keeps nothing of a view it is given says "
                  "so ('WEAVEC_BORROWED')"
                : "");
  }

  //===--------------------------------------------------------------------===//
  // Values: which object a glvalue names, where a view points
  //===--------------------------------------------------------------------===//

  [[nodiscard]] bool ownLocal(const clang::VarDecl &variable) const {
    const clang::DeclContext *context = variable.getDeclContext();
    while (context != nullptr && !llvm::isa<clang::FunctionDecl>(context))
      context = context->getParent();
    return context == &function && variable.hasLocalStorage();
  }

  /// A local the function owns: one whose end ends what points at it. A
  /// parameter taken by value is one; a pointer, a reference or a view
  /// passed in points at the caller's objects.
  [[nodiscard]] bool localRoot(const Root &root) {
    if (root.beyond || root.kind == RootKind::Guard)
      return false;
    if (root.kind == RootKind::Temp)
      return true;
    const clang::VarDecl *variable = root.variable();
    if (variable == nullptr || !ownLocal(*variable))
      return false;
    // §8: what a shared pointer points to has other owners the function
    // does not see.
    if (CxxKinds::shared(variable->getType()->getAsCXXRecordDecl()))
      return false;
    // A parameter taken by value is a local too: its own storage, and what
    // a view parameter owns itself. Only a pointer or reference parameter
    // stands for the caller's object.
    return !llvm::isa<clang::ParmVarDecl>(variable) ||
           !CxxKinds::pointerLike(variable->getType());
  }

  [[nodiscard]] static Value at(const clang::VarDecl &variable) {
    Value value;
    value.loans.push_back(
        {.root = {.kind = RootKind::Var, .base = variable.getCanonicalDecl()},
         .depth = 0});
    return value;
  }

  /// The type of what a local holds: its own; or that of the temporary a
  /// reference is bound to, which lives as long as it does (`const auto &r =
  /// std::span(v)`, the range of `for (auto &x : std::span(v))`): such a
  /// local is an object, as if it were declared by value.
  [[nodiscard]] static clang::QualType typeOf(const clang::VarDecl &variable) {
    const clang::QualType type = variable.getType();
    const clang::Expr *init = variable.getInit();
    if (!type->isReferenceType() || init == nullptr ||
        !variable.hasLocalStorage())
      return type;
    while (true) {
      init = init->IgnoreParens();
      if (const auto *full = llvm::dyn_cast<clang::ExprWithCleanups>(init))
        init = full->getSubExpr();
      else if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(init);
               cast != nullptr && cast->isGLValue() &&
               cast->getSubExpr()->isGLValue())
        init = cast->getSubExpr();
      else
        break;
    }
    const auto *temporary =
        llvm::dyn_cast<clang::MaterializeTemporaryExpr>(init);
    return temporary != nullptr && temporary->getExtendingDecl() == &variable &&
                   temporary->getType()->isRecordType()
               ? temporary->getType()
               : type;
  }

  /// What a borrow local holds. One the flow does not know (a parameter,
  /// a capture of an enclosing function) stands for what it was given.
  [[nodiscard]] static Value borrowOf(const Flow &flow,
                                      const clang::VarDecl &variable) {
    Value value;
    const clang::VarDecl *canonical = variable.getCanonicalDecl();
    const auto found = flow.borrows.find(canonical);
    if (found != flow.borrows.end()) {
      value.loans = found->second.loans;
      value.reference = found->second.reference;
      value.shared = found->second.shared;
    } else {
      value.loans.push_back(
          {.root = {.kind = RootKind::Var, .base = canonical}, .depth = 0});
      value.loans.push_back(
          {.root = {.kind = RootKind::Var, .base = canonical, .beyond = true},
           .depth = 1});
    }
    value.through.push_back(canonical);
    return value;
  }

  [[nodiscard]] static const clang::VarDecl *
  variableOf(const clang::DeclRefExpr &named) {
    if (const auto *binding =
            llvm::dyn_cast<clang::BindingDecl>(named.getDecl()))
      return llvm::dyn_cast_or_null<clang::VarDecl>(
          binding->getDecomposedDecl());
    return llvm::dyn_cast<clang::VarDecl>(named.getDecl());
  }

  /// The object(s) a glvalue names.
  [[nodiscard]] Value object(const Flow &flow, const clang::Expr *expression) {
    expression = strip(expression);
    if (expression == nullptr)
      return {};
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(expression)) {
      const clang::VarDecl *variable = variableOf(*named);
      if (variable == nullptr)
        return {};
      // A binding to a reference that a struct or a `std::tuple` holds
      // (`auto [s, n] = std::tie(v[0], count)`) names what it refers to.
      if (const auto *binding =
              llvm::dyn_cast<clang::BindingDecl>(named->getDecl());
          binding != nullptr && variable->hasLocalStorage()) {
        const auto *member = llvm::dyn_cast_or_null<clang::MemberExpr>(
            binding->getBinding() == nullptr
                ? nullptr
                : binding->getBinding()->IgnoreParenImpCasts());
        if (member != nullptr
                ? member->getMemberDecl()->getType()->isReferenceType()
                : binding->getType()->isReferenceType())
          return viewOf(flow, typeOf(*variable)->isReferenceType()
                                  ? borrowOf(flow, *variable)
                                  : at(*variable));
      }
      if (typeOf(*variable)->isReferenceType())
        return borrowOf(flow, *variable);
      if (!variable->hasLocalStorage()) {
        // §10: a global that is not const is read in place as a reference.
        // The library's own (`std::cout`) are the library's to keep.
        Value value;
        // RFC 0053 §7 (D7): a `const` one with a `mutable` owner may change.
        value.reference = (!variable->getType().isConstQualified() ||
                           kinds.mutableOwners(variable->getType())) &&
                          !isLibrary(*variable);
        if (value.reference || threadLocal(*variable))
          value.loans.push_back({.root = {.kind = RootKind::Global,
                                          .base = variable->getCanonicalDecl()},
                                 .depth = 0});
        return value;
      }
      return at(*variable);
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(expression)) {
      const auto *field =
          llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
      if (field == nullptr)
        return {};
      Value base = member->isArrow() ? pointee(flow, member->getBase())
                                     : object(flow, member->getBase());
      if (field->getType()->isReferenceType()) {
        // A reference member names another object: what the view was
        // given, not a part of the object that holds it.
        Value named;
        named.reference = base.reference;
        named.shared = base.shared;
        named.through = base.through;
        for (Loan loan : viewOf(flow, base).loans) {
          if (loan.root.beyond) {
            loan.root = loan.root.whole();
            loan.root.field = field;
            loan.depth = 0;
            loan.apart = 0;
            loan.deeper = false;
          }
          named.add(loan);
        }
        return named;
      }
      for (Loan &loan : base.loans)
        loan.select(*field);
      base.reference.select(*field);
      // (`command.print`, beside `Text &text`: a member that holds no view is
      // no part of what the others refer to.)
      if (!mayBorrowFrom(field->getType()) &&
          llvm::any_of(base.loans, [&](const Loan &loan) {
            return !loan.root.beyond && loan.root.field == field;
          }))
        llvm::erase_if(base.loans, [&](const Loan &loan) {
          return loan.root.beyond && loan.root.variable() != nullptr &&
                 !typeOf(*loan.root.variable())->isPointerType() &&
                 (loan.root.field == nullptr || loan.root.field == field);
        });
      // (Of an object reached through a pointer kept in memory, no more is
      // known than that a callable in it may use it: amendment 83.)
      if (base.loans.empty() && base.reference && kinds.ownCallable(*field))
        base.add({.root = {.kind = RootKind::Global,
                           .except = &kinds.ownCallables(
                               *llvm::cast<clang::CXXRecordDecl>(
                                   field->getParent()))},
                  .depth = 0});
      // RFC 0046 §6: a locked member points into the guards on its lock.
      if (const LockedClass *info = lockedMember(*field);
          info != nullptr && info->lock != nullptr)
        if (const std::optional<const clang::VarDecl *> owner =
                lockedObject(member->getBase()))
          for (const HeldGuard &guard : heldOn(flow, *owner, info->lock))
            base.add({.root = {.kind = RootKind::Guard,
                               .base = guard.guard,
                               .field = field},
                      .depth = 0});
      return base;
    }
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(expression)) {
      if (unary->getOpcode() == clang::UO_Deref)
        return pointee(flow, unary->getSubExpr());
      if (unary->isIncrementDecrementOp())
        return object(flow, unary->getSubExpr());
      return {};
    }
    if (const auto *subscript =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(expression))
      return pointee(flow, subscript->getBase());
    // (The CFG does not say when a default argument's temporary ends.)
    if (const auto *given =
            llvm::dyn_cast<clang::CXXDefaultArgExpr>(expression)) {
      Value value = object(flow, given->getExpr());
      for (const Loan &loan : value.loans)
        if (loan.root.kind == RootKind::Temp)
          defaults.insert(loan.root.base);
      return value;
    }
    if (const auto *temporary =
            llvm::dyn_cast<clang::MaterializeTemporaryExpr>(expression)) {
      if (const auto *extended = llvm::dyn_cast_or_null<clang::VarDecl>(
              temporary->getExtendingDecl()))
        return at(*extended);
      Value value;
      value.loans.push_back(
          {.root = {.kind = RootKind::Temp, .base = temporary}, .depth = 0});
      return value;
    }
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(expression))
      return object(flow, cast->getSubExpr());
    if (const auto *conditional =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(expression)) {
      Value value = object(flow, conditional->getTrueExpr());
      value.add(object(flow, conditional->getFalseExpr()));
      return value;
    }
    if (const auto *binary =
            llvm::dyn_cast<clang::BinaryOperator>(expression)) {
      if (binary->isAssignmentOp())
        return object(flow, binary->getLHS());
      if (binary->getOpcode() == clang::BO_Comma)
        return object(flow, binary->getRHS());
      // Amendment 68: a member named by a pointer to it is any of them.
      if (binary->isPtrMemOp())
        return binary->getOpcode() == clang::BO_PtrMemI
                   ? pointee(flow, binary->getLHS())
                   : object(flow, binary->getLHS());
      return {};
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(expression))
      if (const clang::FieldDecl *half = halfOf(*call)) {
        Value value = object(flow, call->getArg(0));
        for (Loan &loan : value.loans)
          loan.select(*half);
        value.reference.select(*half);
        return value;
      }
    if (llvm::isa<clang::CallExpr, clang::CXXConstructExpr>(expression)) {
      Value value = result(flow, expression);
      // (What an element of a table of callables captured is not the element:
      // `keepersOf` finds it from the table.)
      if (CxxKinds::anyCallable(expression->getType()) ||
          carriesCallables(expression->getType()))
        llvm::erase_if(value.loans, [&](const Loan &loan) {
          return loan.root.except != nullptr &&
                 loan.root.kind != RootKind::Global &&
                 llvm::any_of(value.loans, [&](const Loan &other) {
                   return other.root.except == nullptr &&
                          other.root.kind == loan.root.kind &&
                          other.root.base == loan.root.base &&
                          loan.root.leaves(other.root);
                 });
        });
      return value;
    }
    return {};
  }

  /// What the pointer in the place `inner` names points at.
  [[nodiscard]] Value loaded(const Flow &flow, const clang::Expr *inner) {
    // A pointer read from a place: a local's is what the flow follows;
    // a borrowed member's or a capture's is its object's; any other was
    // loaded from memory, and is a reference.
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(inner)) {
      const clang::VarDecl *variable = variableOf(*named);
      if (variable != nullptr && variable->hasLocalStorage() &&
          !typeOf(*variable)->isReferenceType())
        return borrowOf(flow, *variable);
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(inner))
      if (const auto *field =
              llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
          field != nullptr &&
          (field->getParent()->isLambda() ||
           hasAnnotation(annotationsOf(field->getType(), ast),
                         BorrowedAnnotation)))
        return viewOf(flow, member->isArrow()
                                ? pointee(flow, member->getBase())
                                : object(flow, member->getBase()));
    // RFC 0053 §5: a pointer kept in a local the flow follows (a member
    // of a `std::pair`, an element of a `std::vector<T *>`, what a
    // `std::optional<T *>` holds) points where the local's loans do.
    if (const Value within = heldIn(flow, inner); !within.loans.empty())
      return within;
    Value value;
    value.reference = true;
    return value;
  }

  /// The glvalue `expression` names a place that holds a pointer: a variable, a
  /// member, or what a call or `*` gives (`edges.front()`, `*at`).
  [[nodiscard]] static bool namesPointer(const clang::Expr &expression) {
    const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(&expression);
    return llvm::isa<clang::DeclRefExpr, clang::MemberExpr, clang::CallExpr,
                     clang::ArraySubscriptExpr>(expression) ||
           (unary != nullptr && unary->getOpcode() == clang::UO_Deref);
  }

  /// What a pointer points at.
  [[nodiscard]] Value pointee(const Flow &flow, const clang::Expr *expression) {
    Value value = pointsTo(flow, expression);
    // RFC 0068 §3: a whole object of an aliased class.
    if (value.reference && expression->getType()->isPointerType())
      if (const clang::CXXRecordDecl *record =
              expression->getType()->getPointeeType()->getAsCXXRecordDecl();
          CxxKinds::aliased(record))
        value.reference = Reference::at(record->getCanonicalDecl(), 0);
    return value;
  }
  [[nodiscard]] Value pointsTo(const Flow &flow,
                               const clang::Expr *expression) {
    expression = strip(expression);
    if (expression == nullptr)
      return {};
    if (!expression->getType()->isPointerType() &&
        !expression->getType()->isArrayType())
      // `p->f` on a class is a call of its `operator->`.
      return expression->isGLValue() ? object(flow, expression)
                                     : points(flow, expression);
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(expression)) {
      const clang::Expr *inner = strip(cast->getSubExpr());
      switch (cast->getCastKind()) {
      case clang::CK_LValueToRValue:
        break;
      case clang::CK_ArrayToPointerDecay:
        return object(flow, inner);
      case clang::CK_NullToPointer:
        return {};
      default:
        return pointee(flow, inner);
      }
      if (const std::optional<Value> element = elementOfBraces(flow, inner))
        return *element;
      return loaded(flow, inner);
    }
    // (A pointer taken by reference: a capture, `push_back(p)`.)
    if (expression->getType()->isPointerType() && expression->isGLValue() &&
        namesPointer(*expression))
      return loaded(flow, expression);
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(expression)) {
      if (unary->getOpcode() == clang::UO_AddrOf)
        return object(flow, unary->getSubExpr());
      return pointee(flow, unary->getSubExpr());
    }
    // RFC 0053 §5: a pointer bound to a reference parameter
    // (`std::pair(&x, 1)`, `push_back(&x)`) is a temporary that holds it.
    if (const auto *temporary =
            llvm::dyn_cast<clang::MaterializeTemporaryExpr>(expression))
      return pointee(flow, temporary->getSubExpr());
    if (llvm::isa<clang::CXXThisExpr>(expression)) {
      Value value;
      value.loans.push_back({.root = {.kind = RootKind::This}, .depth = 0});
      return value;
    }
    if (const auto *conditional =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(expression)) {
      Value value = pointee(flow, conditional->getTrueExpr());
      value.add(pointee(flow, conditional->getFalseExpr()));
      return value;
    }
    if (const auto *binary =
            llvm::dyn_cast<clang::BinaryOperator>(expression)) {
      if (binary->getOpcode() == clang::BO_Comma)
        return pointee(flow, binary->getRHS());
      return pointee(flow, binary->getLHS()->getType()->isPointerType()
                               ? binary->getLHS()
                               : binary->getRHS());
    }
    if (llvm::isa<clang::CallExpr>(expression))
      return result(flow, expression);
    return {};
  }

  /// RFC 0053 §5: where the pointers kept in the place `expression` names
  /// point, when the place may be in a local of a library class the flow
  /// follows (a `std::pair`, a `std::optional`, a container of pointers;
  /// not a reference or a pointer): the local's loans, and a reference for
  /// any other place it may be. Empty when it is in no such local. (A
  /// pointer member of a class of the program is a reference, RFC 0044
  /// §8.) Or in a local array of pointers; what else may have stored into it is
  /// not known if the function names it otherwise than to index it.
  [[nodiscard]] Value heldIn(const Flow &flow, const clang::Expr *expression) {
    const Value objects = object(flow, expression);
    Value value;
    bool other = objects.reference;
    for (const Loan &loan : objects.loans) {
      const clang::VarDecl *variable = loan.root.variable();
      const auto found = variable == nullptr || loan.root.beyond
                             ? flow.borrows.end()
                             : flow.borrows.find(variable);
      const clang::CXXRecordDecl *record =
          variable == nullptr || found == flow.borrows.end()
              ? nullptr
              : typeOf(*variable)->getAsCXXRecordDecl();
      const bool array =
          found != flow.borrows.end() && arrayOfPointers(*variable);
      if (!array && (record == nullptr || !isLibrary(*record) ||
                     !kinds.tracked(typeOf(*variable)))) {
        other = true;
        continue;
      }
      other |= array && !onlyIndexed(*variable);
      for (const Loan &inner : found->second.loans)
        value.add(inner);
      value.reference |= found->second.reference;
      value.shared |= found->second.shared;
    }
    if (!value.loans.empty())
      value.reference |= other;
    return value;
  }

  /// What a place of type `type` takes from `expression`: the object a
  /// reference names, what a pointer points at, where a view points.
  [[nodiscard]] Value held(const Flow &flow, clang::QualType type,
                           const clang::Expr *expression) {
    if (type->isReferenceType())
      return object(flow, expression);
    if (type->isPointerType())
      return pointee(flow, expression);
    return points(flow, expression);
  }

  /// Where the views kept in the named objects point: a view local's own
  /// borrows; for anything else, into the object (`byDefault`), but nowhere for
  /// a polymorphic object of which the flow knows nothing (RFC 0053 §6: none by
  /// default).
  [[nodiscard]] Value viewOf(const Flow &flow, const Value &objects,
                             bool byDefault = true) {
    Value value;
    value.reference = objects.reference;
    value.shared = objects.shared;
    value.through = objects.through;
    for (const Loan &loan : objects.loans) {
      if (loan.root.except != nullptr) {
        value.add(loan);
        continue;
      }
      const clang::VarDecl *variable = loan.root.variable();
      // (What a view points to is not the view: an element of the
      // `std::span<const NodePtr>` a caller gave holds what the caller knows.)
      const bool unknown = loan.root.beyond && !byDefault;
      const auto found = variable == nullptr || unknown
                             ? flow.borrows.end()
                             : flow.borrows.find(variable);
      if (variable != nullptr && found != flow.borrows.end() &&
          !typeOf(*variable)->isReferenceType() &&
          !typeOf(*variable)->isPointerType()) {
        for (const Loan &inner : found->second.loans)
          value.add(inner);
        value.reference |= found->second.reference;
        value.shared |= found->second.shared;
      } else if (const Value within = heldByTemporary(flow, loan.root);
                 !within.loans.empty()) {
        value.add(within);
      } else if (byDefault) {
        Root held = loan.root.whole();
        held.beyond = true;
        value.add({.root = held, .depth = 1});
      }
    }
    return value;
  }

  /// Where the views a temporary holds, or owns, point: as what it was made
  /// from does (`*std::make_unique<std::string_view>(text)`).
  [[nodiscard]] Value heldByTemporary(const Flow &flow, const Root &root) {
    if (root.kind != RootKind::Temp || root.beyond)
      return {};
    const auto *made = llvm::dyn_cast<clang::MaterializeTemporaryExpr>(
        static_cast<const clang::Expr *>(root.base));
    if (made == nullptr || !kinds.tracked(made->getType()))
      return {};
    return points(flow, made->getSubExpr());
  }

  /// Whether `variable` is a `std::initializer_list` made from braces, or the
  /// range of a loop over some.
  [[nodiscard]] static bool madeOfBraces(const clang::VarDecl &variable) {
    return variable.hasInit() && llvm::isa<clang::CXXStdInitializerListExpr>(
                                     variable.getInit()->IgnoreImplicit());
  }

  /// Amendment 67: an element of the braces a range-based `for` iterates
  /// (`for (std::string_view op : {"-", "!"})`), when it is a view or a
  /// pointer: a copy of it points where the braces' elements do, not into the
  /// array the compiler made for them.
  /// (Or of a local array of pointers.)
  [[nodiscard]] std::optional<Value>
  elementOfBraces(const Flow &flow, const clang::Expr *expression) {
    expression = expression->IgnoreParenImpCasts();
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(expression))
      if (const clang::VarDecl *variable = variableOf(*named);
          variable != nullptr && typeOf(*variable)->isReferenceType() &&
          variable->hasInit())
        expression = variable->getInit()->IgnoreParenImpCasts();
    const auto *deref = llvm::dyn_cast<clang::UnaryOperator>(expression);
    if (deref == nullptr || deref->getOpcode() != clang::UO_Deref ||
        !(deref->getType()->isPointerType() ||
          kinds.pureView(deref->getType())))
      return std::nullopt;
    const auto *at = llvm::dyn_cast<clang::DeclRefExpr>(
        deref->getSubExpr()->IgnoreParenImpCasts());
    const clang::VarDecl *begin = at == nullptr ? nullptr : variableOf(*at);
    if (begin == nullptr || !begin->isImplicit())
      return std::nullopt;
    for (const clang::Stmt *up = begin->getInit(); up != nullptr;
         up = parents.getParent(up)) {
      const auto *loop = llvm::dyn_cast<clang::CXXForRangeStmt>(up);
      if (loop == nullptr)
        continue;
      const auto *range =
          llvm::cast<clang::VarDecl>(loop->getRangeStmt()->getSingleDecl());
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
              loop->getRangeInit()->IgnoreImplicit());
          named != nullptr && variableOf(*named) != nullptr &&
          variableOf(*named)->hasLocalStorage() &&
          (madeOfBraces(*variableOf(*named)) ||
           (arrayOfPointers(*variableOf(*named)) &&
            onlyIndexed(*variableOf(*named)))))
        range = variableOf(*named);
      else if (!madeOfBraces(*range))
        return std::nullopt;
      const auto held = flow.borrows.find(range->getCanonicalDecl());
      if (held == flow.borrows.end())
        return std::nullopt;
      Value value;
      for (const Loan &loan : held->second.loans)
        if (loan.root.variable() != range)
          value.add(loan);
      return value;
    }
    return std::nullopt;
  }

  /// Where a view (a pointer, or an object of a view or erased class)
  /// points.
  [[nodiscard]] Value points(const Flow &flow, const clang::Expr *expression) {
    expression = strip(expression);
    if (expression == nullptr)
      return {};
    const clang::QualType type = expression->getType();
    // RFC 0053 §5: an array made from braces (the elements of a
    // `std::array`) points where its elements do.
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(expression);
        list != nullptr && type->isArrayType())
      return listed(flow, list->inits(), type);
    if (const auto *temporary =
            llvm::dyn_cast<clang::MaterializeTemporaryExpr>(expression))
      return points(flow, temporary->getSubExpr());
    if (type->isPointerType() || type->isArrayType())
      return pointee(flow, expression);
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(expression))
      return points(flow, cast->getSubExpr());
    if (const auto *lambda = llvm::dyn_cast<clang::LambdaExpr>(expression))
      return captured(flow, *lambda);
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(expression))
      return listed(flow, list->inits(), type);
    if (const auto *list =
            llvm::dyn_cast<clang::CXXParenListInitExpr>(expression))
      return listed(flow, list->getInitExprs(), type);
    if (const auto *list =
            llvm::dyn_cast<clang::CXXStdInitializerListExpr>(expression)) {
      // RFC 0052 §6: a list is a view of the array the compiler made for
      // it, which lives as long as the full expression or the variable
      // the list initializes.
      Value value = points(flow, list->getSubExpr());
      value.add(object(flow, list->getSubExpr()));
      return value;
    }
    if (const auto *conditional =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(expression)) {
      Value value = points(flow, conditional->getTrueExpr());
      value.add(points(flow, conditional->getFalseExpr()));
      return value;
    }
    if (llvm::isa<clang::CXXConstructExpr>(expression) ||
        (llvm::isa<clang::CallExpr>(expression) && expression->isPRValue()))
      return result(flow, expression);
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(expression))
      if (const clang::VarDecl *variable = variableOf(*named);
          variable != nullptr && !typeOf(*variable)->isReferenceType() &&
          variable->hasLocalStorage())
        return borrowOf(flow, *variable);
    if (expression->isGLValue()) {
      if (const std::optional<Value> element =
              elementOfBraces(flow, expression))
        return *element;
      // RFC 0058 amendment 27: the pointers of a struct that is copied out of
      // memory are references, as one loaded from there is.
      const bool plain = kinds.tracked(type) && loadsPointers(type);
      Value value = viewOf(flow, object(flow, expression),
                           /*byDefault=*/!plain && !onlyPolymorphic(type));
      if (plain && value.loans.empty())
        value.reference = true;
      // A callable kept in a member or a global owns what it uses (RFC 0052
      // §5.3, checked where it is stored), and so does a copy of it.
      if (kinds.erased(type) && !kinds.view(type)) {
        llvm::erase_if(value.loans, [](const Loan &loan) {
          return loan.root.beyond && (loan.root.kind == RootKind::This ||
                                      loan.root.kind == RootKind::Guard ||
                                      loan.root.kind == RootKind::Global);
        });
        // One in an object a call returned holds what that one does.
        const clang::Expr *base = expression;
        while (const auto *member =
                   llvm::dyn_cast_or_null<clang::MemberExpr>(base))
          base = member->isArrow() ? nullptr : strip(member->getBase());
        if (const auto *made =
                llvm::dyn_cast_or_null<clang::MaterializeTemporaryExpr>(base))
          value.add(keptBy(flow, made->getSubExpr()));
        value.add(keepersOf(object(flow, expression)));
      }
      return value;
    }
    return {};
  }

  [[nodiscard]] Value listed(const Flow &flow,
                             llvm::ArrayRef<clang::Expr *> inits,
                             clang::QualType type) {
    Value value;
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    const bool fields = record != nullptr && type->isAggregateType() &&
                        record->getNumBases() == 0;
    auto field =
        fields ? record->field_begin() : clang::RecordDecl::field_iterator();
    for (const clang::Expr *init : inits) {
      const bool bindsReference = fields && field != record->field_end() &&
                                  field->getType()->isReferenceType();
      if (fields && field != record->field_end())
        ++field;
      if (bindsReference)
        value.add(object(flow, init));
      else if (kinds.tracked(init->getType()) || init->getType()->isArrayType())
        value.add(points(flow, init));
    }
    return value;
  }

  /// What an object holds that a constructor of the program, whose body the
  /// unit has, makes only by giving each member that can hold a borrow one of
  /// its parameters (`Scanner(std::string_view text, Names &names)
  /// : text_(text), names_(names) {}`): what a list of the arguments would.
  [[nodiscard]] std::optional<Value>
  memberwise(const Flow &flow, const clang::CXXConstructExpr &construct) {
    const clang::FunctionDecl *definition = nullptr;
    const auto *runs = llvm::dyn_cast_or_null<clang::CompoundStmt>(
        construct.getConstructor()->getBody(definition));
    const auto *constructor =
        llvm::dyn_cast_or_null<clang::CXXConstructorDecl>(definition);
    if (constructor == nullptr || runs == nullptr ||
        !constructor->isUserProvided() || isLibrary(*constructor) ||
        constructor->isDelegatingConstructor() ||
        constructor->isCopyOrMoveConstructor() || !kinds.checked ||
        !kinds.checked(*constructor))
      return std::nullopt;
    const clang::CXXRecordDecl *record = constructor->getParent();
    if (record->getNumBases() != 0 || record->isPolymorphic() ||
        kinds.holdsErased(ast.getCanonicalTagType(record)))
      return std::nullopt;
    Value value;
    // Each member, and what it is given.
    llvm::SmallVector<std::pair<const clang::FieldDecl *, const clang::Expr *>,
                      8>
        members;
    for (const clang::CXXCtorInitializer *each : constructor->inits()) {
      if (each->getMember() == nullptr)
        return std::nullopt;
      const clang::Expr *init = each->getInit();
      if (const auto *written =
              llvm::dyn_cast_or_null<clang::CXXDefaultInitExpr>(init))
        init = written->getExpr();
      members.emplace_back(each->getMember(), init);
    }
    // (Amendment 116: or assigned in the body, `node = n;`.)
    for (const clang::Stmt *statement : runs->body()) {
      const auto *gives = llvm::dyn_cast<clang::BinaryOperator>(statement);
      const auto *into =
          gives != nullptr && gives->getOpcode() == clang::BO_Assign
              ? llvm::dyn_cast<clang::MemberExpr>(
                    gives->getLHS()->IgnoreParens())
              : nullptr;
      const auto *field =
          into != nullptr && llvm::isa<clang::CXXThisExpr>(
                                 into->getBase()->IgnoreParenImpCasts())
              ? llvm::dyn_cast<clang::FieldDecl>(into->getMemberDecl())
              : nullptr;
      if (field == nullptr || (!mayBorrowFrom(field->getType()) &&
                               gives->getRHS()->HasSideEffects(ast)))
        return std::nullopt;
      members.emplace_back(field, gives->getRHS());
    }
    for (const auto &[field, init] : members) {
      const clang::QualType type = field->getType();
      if (!mayBorrowFrom(type))
        continue;
      const std::optional<const clang::ParmVarDecl *> given =
          givenBy(init, type);
      if (!given.has_value())
        return std::nullopt;
      if (*given == nullptr)
        continue;
      const unsigned index = (*given)->getFunctionScopeIndex();
      if (index >= construct.getNumArgs())
        return std::nullopt;
      const clang::Expr *argument = construct.getArg(index);
      value.add(held(flow, type, argument));
      // (Through a reference, what the object itself points to as well.)
      if (type->isReferenceType() && argument->isGLValue() &&
          kinds.tracked(argument->getType()))
        value.add(via(points(flow, argument), argument));
    }
    return value;
  }

  /// The parameter whose value a member of type `type` is given as it is by
  /// `init`; null when it is given none (`nullptr`, nothing), and nothing when
  /// it is made from something else.
  [[nodiscard]] static std::optional<const clang::ParmVarDecl *>
  givenBy(const clang::Expr *init, clang::QualType type) {
    for (unsigned step = 0; step < 16; ++step) {
      init = strip(init);
      if (init == nullptr || llvm::isa<clang::CXXNullPtrLiteralExpr>(init) ||
          llvm::isa<clang::ImplicitValueInitExpr>(init))
        return nullptr;
      init = init->IgnoreParenImpCasts();
      if (const auto *made = llvm::dyn_cast<clang::CXXConstructExpr>(init)) {
        if (made->getNumArgs() == 0)
          return nullptr;
        if (!made->getConstructor()->isCopyOrMoveConstructor())
          return std::nullopt;
        init = made->getArg(0);
      } else if (const auto *temporary =
                     llvm::dyn_cast<clang::MaterializeTemporaryExpr>(init)) {
        init = temporary->getSubExpr();
      } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(init);
                 call != nullptr && call->getNumArgs() == 1 &&
                 call->isCallToStdMove()) {
        init = call->getArg(0);
      } else {
        break;
      }
    }
    if (llvm::isa_and_nonnull<clang::CXXNullPtrLiteralExpr>(init))
      return nullptr;
    const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(init);
    const auto *parameter =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::ParmVarDecl>(named->getDecl());
    if (parameter == nullptr ||
        !clang::ASTContext::hasSameUnqualifiedType(
            parameter->getType().getNonReferenceType(),
            type.getNonReferenceType()) ||
        (type->isReferenceType() && !parameter->getType()->isReferenceType()))
      return std::nullopt;
    return parameter;
  }

  [[nodiscard]] Value captured(const Flow &flow,
                               const clang::LambdaExpr &lambda) {
    Value value;
    const auto *init = lambda.capture_init_begin();
    for (const clang::LambdaCapture &capture : lambda.captures()) {
      const clang::Expr *expression = *init++;
      if (capture.capturesThis()) {
        if (capture.getCaptureKind() == clang::LCK_This)
          value.add({.root = {.kind = RootKind::This}, .depth = 0});
        continue;
      }
      if (!capture.capturesVariable() || expression == nullptr)
        continue;
      if (capture.getCaptureKind() == clang::LCK_ByRef)
        value.add(object(flow, expression));
      else if (kinds.tracked(capture.getCapturedVar()->getType()))
        value.add(points(flow, expression));
      else if (kinds.holdsErased(capture.getCapturedVar()->getType()))
        // (A struct with a callable: what that one captured.)
        for (const Loan &loan : lentCallables(flow, expression).loans)
          if (loan.root.except != nullptr || localRoot(loan.root))
            value.add(loan);
    }
    // RFC 0046 §6: a lambda that uses what a lock guards, written under the
    // guard, is of no use after it: what keeps the lambda holds a borrow
    // taken under the lock. (One a local names runs under the guards held
    // where it is called.)
    if (kinds.threadRules && !flow.guards.empty() && !namesALocal(lambda) &&
        llvm::any_of(bodiesOf(lambda), [&](const clang::Stmt *instance) {
          return usesLocked(instance);
        }))
      for (const HeldGuard &held : flow.guards)
        value.add({.root = {.kind = RootKind::Guard, .base = held.guard},
                   .depth = 0});
    return value;
  }

  /// `statement` names a member a lock guards.
  [[nodiscard]] bool usesLocked(const clang::Stmt *statement) {
    if (statement == nullptr)
      return false;
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(statement))
      if (const auto *field =
              llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
          field != nullptr && lockedMember(*field) != nullptr)
        return true;
    return llvm::any_of(statement->children(), [&](const clang::Stmt *child) {
      return usesLocked(child);
    });
  }

  /// A local is initialized with `lambda` itself.
  [[nodiscard]] bool namesALocal(const clang::LambdaExpr &lambda) const {
    const clang::Stmt *up = parents.getParentIgnoreParens(&lambda);
    while (llvm::isa_and_nonnull<
           clang::MaterializeTemporaryExpr, clang::ExprWithCleanups,
           clang::CXXBindTemporaryExpr, clang::ImplicitCastExpr>(up))
      up = parents.getParentIgnoreParens(up);
    return llvm::isa_and_nonnull<clang::DeclStmt>(up);
  }

  /// Where a view of a range, or an iterator of one, finds its elements: in
  /// the range the view refers to, or, for a view of the elements of its
  /// elements (`std::views::join`), in those. A view made from iterators
  /// (`std::ranges::subrange`) is already in the range. What a view caches
  /// after its `begin()` says nothing more. What a callable the view holds
  /// captured stays what a call of it changes.
  [[nodiscard]] Value inRange(const Flow &flow, const clang::Expr *expression) {
    // (Not the base that declares `front()`.)
    const clang::QualType type = expression->IgnoreParenImpCasts()->getType();
    Value value = points(flow, expression);
    if (!isRange(type))
      return value;
    if (kinds.cachesPosition(type))
      value.loans = uncached(value.loans);
    const Loans refers = std::exchange(value.loans, {});
    for (const Loan &loan : refers) {
      Value one;
      one.loans.push_back(loan);
      if (loan.depth != 0 || calledReaches(type, loan.root))
        value.add(one);
      value.add(one.inside());
    }
    const auto through = value.through;
    for (unsigned level = CxxKinds::flattens(type); level != 0; --level)
      value = value.inside();
    value.through = through;
    return value;
  }

  /// Whether a loan at `root` can be of what a callable in a view of a range
  /// captured by reference, or through a view or a pointer.
  [[nodiscard]] bool calledReaches(clang::QualType type, const Root &root,
                                   unsigned depth = 0) {
    type = type.getNonReferenceType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || depth > 16)
      return false;
    if (record->isLambda())
      return llvm::any_of(
          record->captures(), [&](const clang::LambdaCapture &capture) {
            if (capture.capturesThis())
              return root.kind == RootKind::This;
            if (!capture.capturesVariable())
              return false;
            const auto *variable =
                llvm::dyn_cast<clang::VarDecl>(capture.getCapturedVar());
            return variable == nullptr ||
                   variable->getType()->isReferenceType() ||
                   kinds.tracked(variable->getType()) ||
                   variable->getCanonicalDecl() == root.variable();
          });
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
    if (specialization != nullptr && isStandard(*record) &&
        !CxxKinds::anyCallable(type))
      return llvm::any_of(CxxKinds::typeArguments(*specialization),
                          [&](clang::QualType argument) {
                            return calledReaches(argument, root, depth + 1);
                          });
    return CxxKinds::anyCallable(type) && kinds.tracked(type);
  }

  /// An iterator of a view of a range: a class inside the view's.
  [[nodiscard]] static bool rangeIterator(clang::QualType type) {
    const clang::CXXRecordDecl *record =
        type.getNonReferenceType()->getAsCXXRecordDecl();
    return record != nullptr && rangeView(llvm::dyn_cast<clang::CXXRecordDecl>(
                                    record->getDeclContext()));
  }

  [[nodiscard]] static bool rangeOrIterator(clang::QualType type) {
    return rangeView(type) || rangeIterator(type);
  }

  /// `std::get<0>(pair)`, or of the type of a half: the member it names.
  [[nodiscard]] static const clang::FieldDecl *
  halfOf(const clang::CallExpr &call) {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    const clang::TemplateArgumentList *given =
        callee == nullptr ? nullptr : callee->getTemplateSpecializationArgs();
    if (given == nullptr || given->size() == 0 || call.getNumArgs() != 1 ||
        !call.isGLValue() || callee->getNumParams() != 1 ||
        !CxxKinds::accessorParameter(*callee->getParamDecl(0)))
      return nullptr;
    const auto *record =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            call.getArg(0)->getType()->getAsCXXRecordDecl());
    if (record == nullptr || !isLibrary(*record) || !record->hasDefinition() ||
        std::distance(record->field_begin(), record->field_end()) != 2 ||
        CxxKinds::typeArguments(*record).size() != 2)
      return nullptr;
    const clang::TemplateArgument &which = given->get(0);
    unsigned index = 0;
    for (const clang::FieldDecl *field : record->fields()) {
      if (field->getAccess() != clang::AS_public ||
          field->getType()->isReferenceType())
        return nullptr;
      if (which.getKind() == clang::TemplateArgument::Integral
              ? which.getAsIntegral() == index
              : which.getKind() == clang::TemplateArgument::Type &&
                    clang::ASTContext::hasSameUnqualifiedType(which.getAsType(),
                                                              field->getType()))
        return field;
      ++index;
    }
    return nullptr;
  }

  /// Without the loans into what another of them points at.
  [[nodiscard]] static Loans uncached(const Loans &loans) {
    Loans shallow;
    llvm::copy_if(loans, std::back_inserter(shallow), [&](const Loan &loan) {
      return llvm::none_of(loans, [&](const Loan &other) {
        return other.root.same(loan.root) && other.depth < loan.depth;
      });
    });
    return shallow;
  }

  /// A range, as a range-based `for` takes one, and not an iterator.
  [[nodiscard]] bool isRange(clang::QualType type) const {
    const clang::CXXRecordDecl *record =
        type.getNonReferenceType()->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition())
      return false;
    const clang::DeclarationName begin = &ast.Idents.get("begin");
    const auto has = [&](const clang::CXXRecordDecl *each) {
      return !each->lookup(begin).empty();
    };
    return has(record) ||
           !record->forallBases(
               [&](const clang::CXXRecordDecl *each) { return !has(each); });
  }

  /// A borrow taken through `expression`, the object of a member call.
  /// Through a view that points elsewhere (an iterator, a
  /// `std::string_view`) it points where the view points. Through a view
  /// that owns nothing but holds views (an optional of one, a struct of
  /// them) it does too, unless the result names one of the views it holds
  /// (`*optional`), which is in the object. Through anything else it
  /// points into the object: `apart`, at what the pointer it is owns.
  [[nodiscard]] Value through(const Flow &flow, const clang::Expr *expression,
                              bool namesView, bool apart = false) {
    const clang::QualType type = expression->getType();
    if (type->isPointerType()) {
      const Value pointed = pointee(flow, expression);
      // RFC 0053 §5: through a pointer to a class that borrows and owns
      // nothing (`o->get()` of an optional of a reference wrapper), where
      // the class points as well.
      // A view that points elsewhere is no part of what its member gives
      // (`line->substr(1)` of an optional `std::string_view`), as below.
      const clang::QualType target = type->getPointeeType();
      if (kinds.pureView(target) &&
          (CxxKinds::pointerClass(target) || !namesView))
        return viewOf(flow, pointed);
      if (kinds.tracked(target) && !kinds.holdsOwners(target) &&
          !kinds.erased(target)) {
        Value value = viewOf(flow, pointed);
        value.add(pointed.inside(apart));
        return value;
      }
      return pointed.inside(apart);
    }
    // An iterator of a view of a range (`std::views::filter`'s `begin()`) is
    // into the range the view refers to.
    if (rangeView(type) && kinds.tracked(type) && !kinds.holdsOwners(type))
      return inRange(flow, expression);
    // (And what the iterator gives is there, not in the iterator.)
    if (rangeIterator(type) && kinds.tracked(type))
      return points(flow, expression);
    if (kinds.pureView(type) && (CxxKinds::pointerClass(type) || !namesView))
      return points(flow, expression);
    // RFC 0053 §5: what erases its contents (a `std::any` holding a pointer
    // or a reference wrapper) gives a copy of them, which points where they
    // do, as well as a place in itself.
    if (kinds.erased(type) && !kinds.view(type.getNonReferenceType())) {
      Value value = points(flow, expression);
      value.add(object(flow, expression).inside());
      return value;
    }
    // (`array.begin()` of a `std::array` of pointers names one of them, which
    // is in the array, as that of a vector of them does; `*optional` too.)
    if (namesView && kinds.tracked(type) &&
        (type->isAggregateType() ||
         (!kinds.holdsOwners(type) && !CxxKinds::pointerClass(type))) &&
        isLibrary(*type->getAsCXXRecordDecl()))
      return object(flow, expression).inside(apart);
    // RFC 0053 §5, §8: through a class that borrows and owns nothing (a
    // reference wrapper, a struct of a pointer), where it points, and into
    // itself.
    if (kinds.tracked(type) && !kinds.holdsOwners(type) &&
        !kinds.erased(type) && !kinds.view(type.getNonReferenceType())) {
      Value value = points(flow, expression);
      value.add(object(flow, expression).inside(apart));
      // (`for (T *each : {&a, &b})`: what iterates the braces names their
      // pointers, which are in the array that the compiler made, not in `a`.)
      const auto braces = [](const Loan &loan) {
        if (loan.root.kind == RootKind::Temp && !loan.root.beyond)
          return static_cast<const clang::Expr *>(loan.root.base)
              ->getType()
              ->isArrayType();
        const clang::VarDecl *variable = loan.root.variable();
        return variable != nullptr && !loan.root.beyond &&
               madeOfBraces(*variable);
      };
      if (namesView && llvm::any_of(value.loans, braces))
        llvm::erase_if(value.loans, std::not_fn(braces));
      return value;
    }
    return object(flow, expression).inside(apart);
  }

  /// Amendment 99: the function type a call with no function to name calls:
  /// through a pointer or a reference to one, or `(object.*member)(...)`.
  [[nodiscard]] static const clang::FunctionProtoType *
  calledType(const clang::CallExpr &call) {
    if (call.getDirectCallee() != nullptr)
      return nullptr;
    const clang::Expr *callee = call.getCallee()->IgnoreParens();
    if (const auto *member = llvm::dyn_cast<clang::BinaryOperator>(callee);
        member != nullptr && member->isPtrMemOp()) {
      const auto *to =
          member->getRHS()->getType()->getAs<clang::MemberPointerType>();
      return to == nullptr
                 ? nullptr
                 : to->getPointeeType()->getAs<clang::FunctionProtoType>();
    }
    const clang::QualType type = callee->getType();
    return type->isPointerType()
               ? type->getPointeeType()->getAs<clang::FunctionProtoType>()
               : type->getAs<clang::FunctionProtoType>();
  }

  [[nodiscard]] Call describe(const clang::Expr &expression) const {
    Call call;
    call.at = expression.getExprLoc();
    llvm::ArrayRef<const clang::Expr *> arguments;
    if (const auto *construct =
            llvm::dyn_cast<clang::CXXConstructExpr>(&expression)) {
      call.callee = construct->getConstructor();
      arguments = {construct->getArgs(), construct->getNumArgs()};
    } else {
      const auto &plain = llvm::cast<clang::CallExpr>(expression);
      call.callee = plain.getDirectCallee();
      arguments = {plain.getArgs(), plain.getNumArgs()};
      const auto *method =
          llvm::dyn_cast_or_null<clang::CXXMethodDecl>(call.callee);
      if (const auto *member =
              llvm::dyn_cast<clang::CXXMemberCallExpr>(&plain)) {
        call.method = member->getMethodDecl();
        call.object = member->getImplicitObjectArgument();
        // (`(object.*&Items::clear)(...)`.)
        if (call.method == nullptr)
          call.method = method;
      } else if (llvm::isa<clang::CXXOperatorCallExpr>(plain) &&
                 method != nullptr &&
                 method->isImplicitObjectMemberFunction() &&
                 !arguments.empty()) {
        call.method = method;
        call.object = arguments.front();
        arguments = arguments.drop_front();
      }
    }
    for (unsigned i = 0; i < arguments.size(); ++i)
      call.arguments.push_back(
          {.expression = arguments[i],
           .parameter =
               call.callee != nullptr && i < call.callee->getNumParams()
                   ? call.callee->getParamDecl(i)
                   : nullptr});
    if (const auto *plain = llvm::dyn_cast<clang::CallExpr>(&expression);
        plain != nullptr && call.callee == nullptr)
      if (const clang::FunctionProtoType *type = calledType(*plain)) {
        call.type = type;
        for (std::size_t i = 0; i < call.arguments.size(); ++i)
          call.arguments[i].parameter = kinds.parameterOf(ast, *type, i);
      }
    if (functionObject(call))
      call.functionObject = call.object;
    return call;
  }

  /// Whether a value of `type` may hold an object of a class with virtual
  /// functions, which a function can give back (as may a lambda that has one
  /// in its captures).
  [[nodiscard]] bool mayCarry(clang::QualType type) {
    type = type.getNonReferenceType();
    if (type->isPointerType())
      type = type->getPointeeType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr && record->isLambda())
      return llvm::any_of(record->fields(), [&](const clang::FieldDecl *each) {
        return mayCarry(each->getType());
      });
    return type->isFunctionType()
               ? false
               : kinds.holdsErased(type) || kinds.polymorphicHolder(type) ||
                     leadsToHolders(type);
  }

  /// §9: where the result of a call points, when it is a view.
  [[nodiscard]] Value result(const Flow &flow, const clang::Expr *expression) {
    if (const auto *plain = llvm::dyn_cast<clang::CallExpr>(expression);
        plain != nullptr && passesThrough(*plain)) {
      const clang::Expr *argument = plain->getArg(0);
      return plain->getType()->isPointerType() || argument->isGLValue()
                 ? object(flow, argument)
                 : points(flow, argument);
    }
    Call call = describe(*expression);
    const std::optional<Value> ofBody = resultOf(call);
    // RFC 0052 §6: a call of one of the library's function objects
    // (`std::views::all(v)`) is a function's, not a member's.
    if (call.functionObject != nullptr) {
      call.object = nullptr;
      call.method = nullptr;
    }
    // (A lambda that captures nothing holds nothing to point into.)
    if (call.method != nullptr && call.method->getParent()->isLambda() &&
        call.method->getParent()->capture_size() == 0) {
      call.object = nullptr;
      call.method = nullptr;
    }
    // Amendment 138: an owner of the object holds what the object does.
    if (call.method != nullptr && call.object != nullptr &&
        CxxKinds::givesOwner(*call.method))
      return viewOf(flow, call.object->getType()->isPointerType()
                              ? pointee(flow, call.object)
                              : object(flow, call.object));
    const bool constructs = llvm::isa<clang::CXXConstructExpr>(expression);
    const clang::QualType type =
        constructs || call.callee == nullptr
            ? expression->getType()
            : call.callee->getReturnType().getNonReferenceType();
    const bool names = !constructs && expression->isGLValue();
    if (!names && !kinds.tracked(expression->getType()))
      return {};
    // (Amendment 132: a function that is given a lambda returns what that
    // makes: `return edit(node);`. What its body is seen to return holds
    // nothing, whatever an object of a class with virtual functions may.)
    if (!names && !constructs && call.callee != nullptr &&
        !isLibrary(*call.callee) && onlyPolymorphic(expression->getType()) &&
        (call.object == nullptr || !mayCarry(objectType(call))) &&
        llvm::none_of(call.arguments, [&](const Call::Argument &argument) {
          return mayCarry(argument.expression->getType());
        }))
      if (const std::optional<MemberFacts> facts = factsOf(*call.callee);
          facts.has_value() && !facts->hides && !facts->result.reference &&
          !facts->result.shared && facts->result.loans.empty())
        return {};
    if (const auto *construct =
            llvm::dyn_cast<clang::CXXConstructExpr>(expression))
      if (std::optional<Value> made = memberwise(flow, *construct))
        return *std::move(made);
    Value value;
    // RFC 0052 §3: `lifetimebound` on a parameter, or on the implicit
    // object, narrows the result to those.
    const bool boundThis = call.method != nullptr && call.object != nullptr &&
                           lifetimeBoundThis(*call.method);
    const bool marked =
        boundThis ||
        llvm::any_of(call.arguments, [](const Call::Argument &argument) {
          return argument.parameter != nullptr &&
                 argument.parameter->hasAttr<clang::LifetimeBoundAttr>();
        });
    // §7: a callable returned in a type that hides its captures owns
    // them (the callee is checked for it): only a view passed by value
    // comes back out.
    // The result is a reference or a pointer to a view.
    // (`array[0]` of an array of pointers names a pointer.)
    const clang::QualType named =
        type->isPointerType() && !names ? type->getPointeeType() : type;
    const bool namesView = (names || type->isPointerType()) &&
                           (named->isPointerType() ||
                            kinds.viewClass(named->getAsCXXRecordDecl()));
    const bool owning = !constructs && !expression->isGLValue() &&
                        kinds.erased(expression->getType()) &&
                        !kinds.view(expression->getType()) &&
                        call.callee != nullptr && !isLibrary(*call.callee);
    // RFC 0046, amendment: an erased object a library member function
    // returns by value (`get_future()`) shares the state the object holds,
    // not a place in it.
    // Amendment 51: what the body of a member function says of its result.
    const std::optional<Value> part =
        !marked && !constructs && !owning &&
                (names || type->isPointerType() || kinds.pureView(type))
            ? returnedPart(flow, call)
            : std::nullopt;
    // Amendment 93: and of the arguments it does not point into.
    const std::optional<MemberFacts> own =
        !marked && !constructs && !owning && !part.has_value() &&
                (names || type->isPointerType() || kinds.pureView(type))
            ? factsOf(call)
            : std::nullopt;
    const bool refers = type->isPointerType() ||
                        (names && call.callee != nullptr &&
                         call.callee->getReturnType()->isLValueReferenceType());
    const auto apart = [&](const Call::Argument &argument) {
      if (argument.parameter == nullptr || constructs || marked)
        return false;
      // (What a parameter hides, or its views point to, the body cannot name.)
      if (ofBody.has_value() &&
          argument.parameter->getType()->isReferenceType() &&
          !kinds.tracked(argument.expression->getType()) &&
          !kinds.holdsErased(argument.expression->getType()) &&
          !leadsToHolders(argument.expression->getType()) &&
          !comesFrom(*ofBody, call, argument))
        return true;
      if (own.has_value() && own->returnsOwn &&
          !llvm::is_contained(own->stored,
                              argument.parameter->getFunctionScopeIndex()))
        return true;
      return refers && call.callee != nullptr && !isLibrary(*call.callee) &&
             givenUp(*argument.parameter);
    };
    const bool sharesState =
        call.object != nullptr && !constructs && !expression->isGLValue() &&
        call.method != nullptr && isLibrary(*call.method) &&
        kinds.erased(expression->getType()) &&
        !kinds.view(expression->getType());
    if (part.has_value()) {
      value.add(*part);
    } else if (sharesState) {
      // (`task->get_future()`: what the task a smart pointer owns holds.)
      if (kinds.tracked(objectType(call)))
        value.add(sharedBy(flow, call));
    } else if (call.object != nullptr && (!marked || boundThis) && !owning &&
               (names || type->isPointerType() || boundThis ||
                !onlyPolymorphic(expression->getType()) ||
                kinds.mayBorrow(expression->getType()->getAsCXXRecordDecl(),
                                objectType(call)))) {
      // RFC 0053 §6 (D5): a smart pointer to a base a member function
      // returns by value borrows its object only if its type could. (A
      // reference or a pointer to a base points into the object, as one to
      // any class does: `*p`, `p.get()`, `shapes[0]`.)
      Value given;
      if (own.has_value() && own->returnsPart.has_value()) {
        // (`or_default(name)`: a member of the object, or the argument.)
        const Value objects = objectOf(flow, call);
        given.reference = objects.reference;
        given.shared = objects.shared;
        for (const Loan &each : own->returnsPart->loans)
          given.add(placed(objects, each));
      } else {
        given =
            through(flow, call.object, namesView,
                    call.method != nullptr &&
                        CxxKinds::givesApart(*call.method, pointerType(call)));
      }
      // RFC 0052 §3: a view a member function returns by value, whose type
      // could name nothing the object owns (a token's text, of a parser that
      // owns none), points where the object's own views do.
      const clang::CXXRecordDecl *made =
          expression->getType()->getAsCXXRecordDecl();
      if (!names && !constructs && made != nullptr &&
          !kinds.erased(expression->getType()) && call.method != nullptr &&
          kinds.tracked(objectType(call)) &&
          (isLibrary(*call.method)
               // (`context.out()`.)
               ? CxxKinds::tableIs(pointerType(call), "context")
               : !kinds.mayBorrow(made, objectType(call))))
        given = seenThrough(flow, viewOf(flow, objectOf(flow, call)), *made);
      // Amendment 124: `[[clang::lifetimebound]]` says that a value borrows
      // the object, whatever its type shows; unless the body, read here, says
      // that it borrows only what the object refers to.
      if (boundThis && !names && !type->isPointerType() &&
          !returnsWhatItNames(call)) {
        const Value bound = objectOf(flow, call);
        given.add(bound);
        given.add(bound.inside());
      }
      value.add(given);
    }
    // §7: but what it copies out of a local that was given a callable with a
    // borrow, it takes from its caller.
    if (owning && !viewsCallables(expression->getType()))
      value.add(givenLocals(flow, call));
    bool views = false;
    // Amendment 118: an object made from a reference to `const` does not write
    // what that names.
    const auto lent = [&](const Call::Argument &argument, Value from) {
      if (!names && !type->isPointerType() && givenConst(argument))
        for (Loan &loan : from.loans)
          loan.reads = true;
      return from;
    };
    // Amendment 126: `std::visit([&](const auto &node) { … }, expr)`, whose
    // lambda returns what a function of the program does.
    const auto followed =
        [&](const Call::Argument &argument) -> std::optional<Value> {
      if (constructs || names || call.callee == nullptr ||
          !isLibrary(*call.callee) || !onlyPolymorphic(type))
        return std::nullopt;
      return returnedBy(flow, argument.expression);
    };
    for (const Call::Argument &argument : call.arguments) {
      if (part.has_value())
        break;
      if (apart(argument))
        continue;
      if (const std::optional<Value> returns = followed(argument)) {
        value.add(*returns);
        continue;
      }
      const clang::QualType given = argument.expression->getType();
      // (`std::remove_if(first, last, [&](auto &e) { return e == name; })`
      // returns an iterator, which holds nothing of what it asked.)
      if (!constructs && onlyAsked(call, argument) &&
          (names || type->isPointerType() ||
           (type->isRecordType() && !madeFor(type, given))))
        continue;
      const bool byReference = argument.parameter != nullptr &&
                               argument.parameter->getType()->isReferenceType();
      // RFC 0053, amendment 126: `NodePtr pick(std::span<const NodePtr>)`.
      // (Through a pointer to a function, or a `std::function`, too, and
      // `std::vector<NodePtr>(first, last)`.)
      const clang::CXXRecordDecl *made =
          constructs ? type->getAsCXXRecordDecl() : nullptr;
      if (!marked && !names &&
          (!constructs || (made != nullptr && isLibrary(*made))) &&
          onlyPolymorphic(type) && leadsToHolders(given)) {
        value.add(heldFrom(flow, argument.expression));
        continue;
      }
      if (marked) {
        if (argument.parameter != nullptr &&
            (argument.parameter->hasAttr<clang::LifetimeBoundAttr>() ||
             (constructs && keeps(argument.parameter)))) {
          value.add(
              contribution(flow, call, argument, type, names, constructs));
          // RFC 0053 §6: a value a parameter marked `lifetimebound` gives
          // borrows it, whatever the value's type shows.
          if (!names && !type->isPointerType() &&
              argument.expression->isGLValue()) {
            const Value bound = object(flow, argument.expression);
            value.add(bound);
            if (!takesWhole(call, argument, type, constructs))
              value.add(bound.inside());
          }
        }
      } else if (!byReference &&
                 (given->isPointerType() || kinds.tracked(given)) &&
                 !given->isFunctionPointerType()) {
        // A pointer can be what a reference or pointer result names only
        // if it points to the result's type; RFC 0052 §3: or into what it
        // points to, when that reaches the result's type.
        if (given->isPointerType() && (names || type->isPointerType()) &&
            !constructs && !CxxKinds::related(given->getPointeeType(), type)) {
          if (kinds.reaches(given->getPointeeType(), type)) {
            value.add(points(flow, argument.expression).inside());
            views = true;
          }
          continue;
        }
        // An owning callable takes borrows only from a callable it wraps;
        // a class of the program keeps a view only if a member could.
        if (owning && !kinds.erased(given))
          continue;
        // Nor does a reference or pointer to an object a view could not name
        // point where the view does (the stream `out << text` returns; the
        // `const Item *` a `std::string_view` found).
        if ((names || type->isPointerType()) && !constructs &&
            !given->isPointerType() && !kinds.erased(given)) {
          llvm::SmallVector<clang::QualType, 4> of;
          if (kinds.pointsTo(given, of) &&
              llvm::none_of(of, [&](clang::QualType each) {
                return kinds.reaches(each, type) ||
                       CxxKinds::related(each, named);
              }))
            continue;
        }
        // RFC 0053, amendment 56: a polymorphic object passed by value may
        // be what is returned, or in it.
        const bool carried = kinds.polymorphicHolder(given) &&
                             !given->isPointerType() &&
                             kinds.polymorphicHolder(type);
        // (`std::as_bytes(ints)`.)
        const bool bytes = call.callee != nullptr && !constructs &&
                           isLibrary(*call.callee) && namesBytes(type);
        if (!names && type->isRecordType() && !carried && !bytes &&
            !(given->isPointerType()
                  ? kinds.mayBorrow(type->getAsCXXRecordDecl(),
                                    given->getPointeeType())
                  : kinds.mayBorrowThrough(type->getAsCXXRecordDecl(), given)))
          continue;
        // RFC 0053 §5: a class that copies the elements of a list (a
        // `std::vector` made from braces) points where they do, not into
        // the array the braces made.
        const auto *list = llvm::dyn_cast<clang::CXXStdInitializerListExpr>(
            strip(argument.expression));
        if (constructs && copiesElements(given, &call)) {
          value.add(viewOf(flow, points(flow, argument.expression)));
          views = true;
          continue;
        }
        value.add(list != nullptr && constructs && !CxxKinds::pointerClass(type)
                      ? points(flow, list->getSubExpr())
                      : points(flow, argument.expression));
        views = true;
      } else if (!byReference && constructs) {
        // (libc++'s `std::function` takes its callable by value.)
        value.add(copiedCallables(flow, *argument.expression, type));
      }
    }
    // RFC 0052 §3: a member function's reference or pointer result may
    // point into a reference argument whose type reaches it, as well as
    // into its object. (The standard library's do not, unless they call
    // what they hold: `map[key]` is in the map, never in the key.)
    if (!marked && !owning && !constructs && !part.has_value() &&
        call.object != nullptr && (names || type->isPointerType()) &&
        (call.method == nullptr || !isStandard(*call.method) ||
         call.method->getOverloadedOperator() == clang::OO_Call) &&
        // (A defaulted assignment returns its object.)
        (call.method == nullptr || !call.method->isDefaulted()))
      for (const Call::Argument &argument : call.arguments)
        if (argument.parameter != nullptr && !apart(argument) &&
            argument.parameter->getType()->isReferenceType() &&
            argument.expression->isGLValue() &&
            kinds.reaches(argument.expression->getType(), type))
          value.add(object(flow, argument.expression).inside());
    // §9: without a view passed by value, the result of a function that is
    // not a member points into its reference arguments. What is
    // constructed may keep every one.
    // Amendment 129: with one, or of a member function, into those that its
    // body, if the unit has it, returns a borrow of, and any if that is not
    // known. Another file's says so (WEAVEC_LIFETIMEBOUND), and is checked for
    // it: `unseen`. A reference or a pointer, by what the arguments reach.
    // (A `std::function` and a pointer to a function show no body.)
    const bool seen =
        call.callee == nullptr ||
        (call.method != nullptr && call.object != nullptr &&
         call.method->getOverloadedOperator() == clang::OO_Call &&
         isLibrary(*call.method) && CxxKinds::anyCallable(objectType(call))) ||
        (!isLibrary(*call.callee) &&
         (call.object == nullptr
              ? names || type->isPointerType() || ofBody.has_value() ||
                    showsBody(*call.callee)
              : !names && !type->isPointerType() &&
                    (ofBody.has_value() || showsBody(*call.callee))));
    const bool everyOne =
        constructs || seen || (!views && call.object == nullptr);
    // (A token given by reference is one given by value, when the result could
    // be only of what its views point to.)
    const auto copied = [&](const Call::Argument &argument) {
      return !names && call.callee != nullptr && !isLibrary(*call.callee) &&
             kinds.tracked(argument.expression->getType()) &&
             onlyThrough(type->getAsCXXRecordDecl(),
                         argument.expression->getType());
    };
    if (!marked && !owning)
      for (const Call::Argument &argument : call.arguments) {
        if (argument.parameter == nullptr || apart(argument) ||
            !argument.parameter->getType()->isReferenceType() ||
            followed(argument).has_value())
          continue;
        if (!everyOne) {
          if (copied(argument))
            value.add(points(flow, argument.expression));
          continue;
        }
        // What a library accessor returns is inside its argument
        // (`std::get<T>(variant)`), whatever its type.
        if (CxxKinds::accessorParameter(*argument.parameter) ||
            accessorTwin(*argument.parameter))
          value.add(through(flow, argument.expression, namesView));
        else
          value.add(lent(argument, contribution(flow, call, argument, type,
                                                names, constructs)));
      }
    // RFC 0053 §1: what a callable's call returns points where the
    // callable's loans reach.
    if (call.method != nullptr && call.object != nullptr &&
        call.method->getOverloadedOperator() == clang::OO_Call &&
        CxxKinds::anyCallable(objectType(call)) &&
        // (A class of the program whose call operator makes an object of a
        // class with virtual functions says of it what a function with a name
        // does: its body is checked.)
        (isLibrary(*call.method) || call.method->getParent()->isLambda() ||
         !onlyPolymorphic(type) || !call.method->hasBody() ||
         kinds.mayBorrow(type->getAsCXXRecordDecl(), objectType(call)))) {
      const std::optional<Value> returns = onlyPolymorphic(type) && !names
                                               ? returnedBy(flow, call.object)
                                               : std::nullopt;
      Value reached =
          returns.has_value() ? *returns : reachOf(flow, call.object);
      // (A token that a lambda cuts from a view it captured by reference, and
      // steps, points where the view does: it could not name the view.)
      const clang::CXXRecordDecl *made =
          expression->getType()->getAsCXXRecordDecl();
      if (!names && made != nullptr && !kinds.erased(expression->getType()) &&
          !onlyPolymorphic(type) && !lambdasOf(call.object).empty())
        reached = seenThrough(flow, reached, *made);
      value.add(reached);
    }
    // RFC 0047 §5.2 (W): what is reached only through a shared pointer.
    if (!owning) {
      const llvm::SmallVector<clang::QualType, 4> targets =
          written(names ? ast.getLValueReferenceType(expression->getType())
                        : expression->getType());
      const auto handsOut = [&](const clang::Expr *given) {
        const bool out =
            !freshShared(given) && sharesOut(given->getType(), targets) &&
            (given->isGLValue() || given->getType()->isPointerType());
        // (RFC 0068 §3: and other shared pointers may lead there.)
        if (const clang::QualType pointee = subject(given->getType());
            out && pointee != given->getType().getNonReferenceType() &&
            CxxKinds::aliased(pointee->getAsCXXRecordDecl()))
          value.reference.follow(
              pointee->getAsCXXRecordDecl()->getCanonicalDecl());
        return out;
      };
      if (call.object != nullptr && (!marked || boundThis))
        value.shared |= handsOut(call.object->IgnoreParenImpCasts());
      for (const Call::Argument &argument : call.arguments)
        if (!marked ||
            (argument.parameter != nullptr &&
             argument.parameter->hasAttr<clang::LifetimeBoundAttr>()))
          value.shared |= handsOut(argument.expression->IgnoreParenImpCasts());
    }
    // §7: a reference or pointer a function of the program returns with
    // nothing it could point into is the globals'.
    // So is a value that may hold a borrow (`R get()` of a struct of a
    // reference).
    if ((names || type->isPointerType() || kinds.view(type) ||
         kinds.borrowing(type->getAsCXXRecordDecl())) &&
        value.loans.empty() && call.callee != nullptr &&
        !isLibrary(*call.callee) && !constructs && !value.reference &&
        !type.isConstQualified() && !kinds.erased(type) &&
        (!ofBody.has_value() || ofBody->loans.empty() ||
         llvm::any_of(ofBody->loans, [](const Loan &loan) {
           return loan.root.kind == RootKind::Global;
         })))
      value.add(
          {.root = {.kind = RootKind::Global,
                    .perThread = threadsOwn(names ? ast.getLValueReferenceType(
                                                        expression->getType())
                                                  : type)},
           .depth = 0});
    if (names || type->isPointerType())
      value = fit(value, type);
    else if (call.object != nullptr && !constructs && !part.has_value() &&
             !kinds.erased(type))
      value = atObjects(value, type);
    llvm::SmallVector<Loan, 4> wholes;
    for (const Call::Argument &argument : call.arguments)
      if (takesWhole(call, argument, type, constructs))
        for (const Loan &loan : object(flow, argument.expression).loans)
          wholes.push_back(loan);
    // Amendment 98: nothing says where in its arguments the result points.
    if (!part.has_value() && hidesWhere(call, type))
      hideWhere(value,
                names ? ast.getLValueReferenceType(expression->getType())
                      : type,
                /*unknown=*/!constructs, wholes);
    else if (!part.has_value() && !names && !kinds.pureView(type))
      for (const Call::Argument &argument : call.arguments)
        ofElements(value, argument.expression->getType(), type);
    return value;
  }

  /// Amendment 126: the object of type `type` that `call` makes borrows of
  /// `argument`, which it takes by reference, the whole, and nothing that this
  /// owns: a `std::ostream &` shows nothing of what the stream owns, and an
  /// object of a class that the call names (`Printer printer(table);`,
  /// `std::make_unique<Printer>(table)`) has only references to the whole.
  [[nodiscard]] bool takesWhole(const Call &call,
                                const Call::Argument &argument,
                                clang::QualType type, bool constructs) {
    if (argument.parameter == nullptr || !argument.expression->isGLValue() ||
        !type->isRecordType())
      return false;
    const clang::QualType taken =
        argument.parameter->getType().getNonReferenceType();
    const clang::CXXRecordDecl *of = taken->getAsCXXRecordDecl();
    if (of == nullptr)
      return false;
    if (isLibrary(*of) && onlyPolymorphic(type) && !kinds.lendsParts(taken) &&
        !kinds.givesViews(*of))
      return true;
    clang::QualType made = constructs ? type : clang::QualType();
    if (const auto *owner =
            llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
                type->getAsCXXRecordDecl());
        !constructs && owner != nullptr && standardFunction(call, "makes"))
      if (const llvm::SmallVector<clang::QualType, 4> parts =
              CxxKinds::typeArguments(*owner);
          !parts.empty() && !kinds.holdsParts(*owner))
        made = parts.front();
    return !made.isNull() && kinds.namesWhole(made, taken);
  }

  /// Amendment 98: the loans of `value`, a borrow of type `borrow`, may be
  /// deeper in their roots, if what the borrow names may be (but for `wholes`,
  /// amendment 126). `unknown`: the
  /// answer where that is not known.
  void hideWhere(Value &value, clang::QualType borrow, bool unknown,
                 llvm::ArrayRef<Loan> wholes = {}) {
    Value deeper;
    for (Loan &loan : value.loans) {
      const clang::QualType root = rootType(loan.root);
      const bool whole = llvm::any_of(wholes, [&](const Loan &each) {
        return each.root.same(loan.root) && each.depth == loan.depth;
      });
      loan.deeper = !whole && loan.root.except == nullptr &&
                    (loan.root.kind != RootKind::Global ||
                     loan.root.variable() != nullptr) &&
                    (root.isNull() || asBytes(root, borrow) ||
                     kinds.mayOwn(root, borrow, /*near=*/false, unknown));
      deeper.add(loan);
    }
    value.loans = std::move(deeper.loans);
  }

  /// Amendment 127: the views that `views`, a container of them or an iterator
  /// into one, holds are made of the elements of the range that `given` leads
  /// to, or is, if those are owners: `std::vector<std::string_view>
  /// names(lines.begin(), lines.end())`. Each is of what its element owns,
  /// deeper than the element that the iterator points at.
  void ofElements(Value &value, clang::QualType given, clang::QualType views) {
    given = given.getNonReferenceType();
    if (CxxKinds::anyCallable(given) || given->isFunctionPointerType())
      return;
    const clang::QualType element = given->isPointerType() || kinds.view(given)
                                        ? steppedOver(given)
                                        : elementOf(given);
    if (!element.isNull())
      ofOwner(value, element.getNonReferenceType(), views);
  }

  /// The same, of an object of type `owner`: one that could own what the views
  /// name, not in its own bytes (`&entry.second`).
  void ofOwner(Value &value, clang::QualType owner, clang::QualType views) {
    llvm::SmallVector<clang::QualType, 4> named;
    if (value.loans.empty() || kinds.tracked(owner) ||
        !kinds.holdsOwners(owner) || !kinds.namedBy(views, named) ||
        llvm::none_of(named, [&](clang::QualType target) {
          return !CxxKinds::related(target, owner) &&
                 kinds.reaches(owner, target) &&
                 (target->isAnyCharacterType() ||
                  !kinds.holdsInside(owner, target));
        }))
      return;
    Value deeper = value;
    hideWhere(deeper, views, /*unknown=*/false);
    value.add(deeper);
  }

  /// `view` is one of bytes, which may be those of any object.
  [[nodiscard]] bool namesBytes(clang::QualType view) {
    llvm::SmallVector<clang::QualType, 4> named;
    return kinds.pureView(view) && kinds.namedBy(view, named) &&
           llvm::any_of(named, [](clang::QualType each) {
             return each->isStdByteType();
           });
  }

  /// `borrow` names bytes, and an object of type `root` owns none: it is of
  /// the bytes of something it owns (`std::as_bytes`).
  [[nodiscard]] bool asBytes(clang::QualType root, clang::QualType borrow) {
    llvm::SmallVector<clang::QualType, 4> named;
    return kinds.holdsOwners(root) && kinds.namedBy(borrow, named) &&
           llvm::any_of(named,
                        [](clang::QualType each) {
                          return each->isCharType() || each->isStdByteType() ||
                                 each->isVoidType();
                        }) &&
           !kinds.mayOwn(root, borrow, /*near=*/false);
  }

  /// Amendment 98: the result of `call` may point deeper into what it is given
  /// than one step: a function of the program gives it, or a callable that the
  /// library calls (`std::visit`, `std::views::transform`). An algorithm gives
  /// a place in the range, a constructor keeps what it is given, and what a
  /// callable holds is asked where it is made and called.
  [[nodiscard]] bool hidesWhere(const Call &call, clang::QualType type) {
    if (CxxKinds::anyCallable(type) || kinds.erased(type))
      return false;
    if (call.callee == nullptr || !isLibrary(*call.callee))
      return true;
    // (`std::make_unique<Reader>(table)`, a `std::optional<Reader>` made from
    // a table: the program's constructor chooses. Not a move or a copy, nor a
    // pointer that owns what another did, which run none of these:
    // `auto child = std::move(children[i]);`.)
    const auto *made = llvm::dyn_cast<clang::CXXConstructorDecl>(call.callee);
    if (standardFunction(call, "makes") ||
        (made != nullptr && !made->isCopyOrMoveConstructor() &&
         !CxxKinds::apart(type) && kinds.runsProgram(type)))
      return true;
    if (algorithm(call) || rangeView(type) ||
        llvm::isa<clang::CXXConstructorDecl>(call.callee))
      return false;
    return (call.object != nullptr && callsInside(objectType(call))) ||
           llvm::any_of(call.arguments, [&](const Call::Argument &argument) {
             return callsInside(argument.expression->getType());
           });
  }

  /// `type` is a callable, a library view that calls one or an iterator of it.
  [[nodiscard]] static bool callsInside(clang::QualType type,
                                        unsigned depth = 0) {
    type = type.getNonReferenceType();
    if (CxxKinds::anyCallable(type) || type->isFunctionType() ||
        type->isFunctionPointerType() || type->isMemberPointerType())
      return true;
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || !rangeOrIterator(type) || depth > 8)
      return false;
    if (const auto *view =
            llvm::dyn_cast<clang::CXXRecordDecl>(record->getDeclContext()))
      record = view;
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
    return specialization != nullptr &&
           llvm::any_of(CxxKinds::typeArguments(*specialization),
                        [&](clang::QualType argument) {
                          return callsInside(argument, depth + 1);
                        });
  }

  /// The objects a value of `type` (a reference, a pointer, a view) lets its
  /// holder change: the types it names that are not `const`.
  [[nodiscard]] llvm::SmallVector<clang::QualType, 4>
  written(clang::QualType type) {
    llvm::SmallVector<clang::QualType, 4> named;
    if (type->isReferenceType() || type->isPointerType())
      named.push_back(type->getPointeeType());
    else if (kinds.view(type))
      (void)kinds.pointsTo(type, named);
    llvm::erase_if(named, [&](clang::QualType target) {
      return target.isConstQualified() || !kinds.holdsOwners(target);
    });
    return named;
  }

  /// RFC 0047 §5.2 (W): an object of one of the types `targets` that an
  /// object of type `given` (or what it points to) leads to is behind a
  /// shared pointer.
  [[nodiscard]] bool sharesOut(clang::QualType given,
                               llvm::ArrayRef<clang::QualType> targets) {
    given = given.getNonReferenceType();
    if (given->isPointerType())
      given = given->getPointeeType();
    return llvm::any_of(targets, [&](clang::QualType target) {
      return kinds.reachesShared(given, target);
    });
  }

  /// What a view of class `made`, copied out of a view that points at
  /// `value`'s loans, points at: an object it could name, or into it; where
  /// the object's own views do, when it owns nothing `made` could name (a
  /// token, of a lexer that a parser refers to).
  [[nodiscard]] Value seenThrough(const Flow &flow, const Value &value,
                                  const clang::CXXRecordDecl &made) {
    Value seen;
    seen.reference = value.reference;
    seen.shared = value.shared;
    seen.through = value.through;
    for (Loan loan : value.loans) {
      if (loan.depth != 0 || loan.root.beyond || loan.root.except != nullptr) {
        seen.add(loan);
        continue;
      }
      const clang::QualType root = rootType(loan.root);
      if (root.isNull() || !kinds.pointsAt(&made, root)) {
        if (!root.isNull() && kinds.tracked(root) &&
            !kinds.mayBorrow(&made, root)) {
          Value object;
          object.add(loan);
          seen.add(viewOf(flow, object));
          continue;
        }
        loan.depth = 1;
      }
      seen.add(loan);
    }
    return seen;
  }

  /// RFC 0052 §3: a reference or pointer to `type` is at a root only if the
  /// root has a related type; at any other it is inside it (`rv[0]` of a
  /// `std::ranges::ref_view` at a vector is an element, not the vector).
  [[nodiscard]] Value fit(Value value, clang::QualType type) const {
    for (Loan &loan : value.loans) {
      if (loan.root.except != nullptr || loan.depth != 0 || loan.root.beyond)
        continue;
      const clang::QualType root = rootType(loan.root);
      if (!root.isNull() && !CxxKinds::related(root, type))
        loan.depth = 1;
    }
    Value unique;
    unique.add(value);
    return unique;
  }

  /// RFC 0052 amendment 27: `Session Server::connect()`: a value whose borrows
  /// name nothing that an object of the root's type owns, but such an object
  /// itself (its one member that borrows is a `Server &`), refers to the object
  /// and not into it.
  [[nodiscard]] Value atObjects(Value value, clang::QualType type) const {
    llvm::SmallVector<clang::QualType, 4> named;
    for (Loan &loan : value.loans) {
      const clang::QualType root = rootType(loan.root);
      if (loan.root.except != nullptr || loan.depth != 1 || root.isNull() ||
          root->isPointerType() || kinds.mayOwn(root, type, /*near=*/false))
        continue;
      if (named.empty() && !kinds.namedBy(type, named))
        break;
      if (llvm::any_of(named, [&](clang::QualType target) {
            return CxxKinds::related(root, target);
          })) {
        loan.root = loan.root.whole();
        loan.depth = 0;
      }
    }
    Value unique;
    unique.add(value);
    return unique;
  }

  /// The type of what a root names, with arrays taken as their elements.
  [[nodiscard]] clang::QualType rootType(const Root &root) const {
    clang::QualType type;
    if (root.field != nullptr)
      type = root.field->getType();
    else if (const clang::VarDecl *variable = root.variable())
      type = variable->getType();
    else if (root.kind == RootKind::Temp)
      type = static_cast<const clang::Expr *>(root.base)->getType();
    else if (const auto *method =
                 llvm::dyn_cast<clang::CXXMethodDecl>(&function);
             root.kind == RootKind::This && method != nullptr &&
             !method->isStatic())
      type = method->getFunctionObjectParameterType();
    if (type.isNull())
      return type;
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    return type;
  }

  /// RFC 0052 §6: a call of the library's function object, an empty class
  /// whose `operator()` stands for a function (`std::views::all`).
  [[nodiscard]] static bool functionObject(const Call &call) {
    if (call.method == nullptr || call.object == nullptr ||
        call.method->getOverloadedOperator() != clang::OO_Call ||
        !isLibrary(*call.method))
      return false;
    const clang::CXXRecordDecl *record = call.method->getParent();
    return record != nullptr && record->hasDefinition() &&
           record->getDefinition()->isEmpty();
  }

  /// `[[clang::lifetimebound]]` on a member function's implicit object, in
  /// any of its declarations.
  [[nodiscard]] static bool
  lifetimeBoundThis(const clang::FunctionDecl &method) {
    for (const clang::FunctionDecl *declaration : method.redecls()) {
      const clang::TypeSourceInfo *written = declaration->getTypeSourceInfo();
      if (written == nullptr)
        continue;
      clang::AttributedTypeLoc attributed;
      for (clang::TypeLoc at = written->getTypeLoc();
           (attributed = at.getAsAdjusted<clang::AttributedTypeLoc>());
           at = attributed.getModifiedLoc())
        if (attributed.getAttrAs<clang::LifetimeBoundAttr>() != nullptr)
          return true;
    }
    return false;
  }

  /// The const side of a library accessor that is not a member.
  [[nodiscard]] static bool accessorTwin(const clang::ParmVarDecl &parameter) {
    const auto *function =
        llvm::dyn_cast<clang::FunctionDecl>(parameter.getDeclContext());
    const clang::QualType type = parameter.getType();
    if (function == nullptr || !isLibrary(*function) ||
        llvm::isa<clang::CXXMethodDecl>(function) ||
        !type->isLValueReferenceType() ||
        !type->getPointeeType().isConstQualified() ||
        function->getNumParams() != 1)
      return false;
    const clang::QualType result = function->getReturnType();
    return result->isLValueReferenceType() || result->isPointerType();
  }

  /// Whether the function called is the standard library's and the table
  /// says `trait` of it: a function, or one of the library's function
  /// objects (`std::ranges::find`).
  /// Whether the table says that a function of the standard library only
  /// reads, moves or assigns the elements of the ranges it is given.
  [[nodiscard]] static bool algorithm(const Call &call) {
    return standardFunction(call, "reads") || changesElements(call);
  }

  /// Whether it changes the elements of a range it is given.
  [[nodiscard]] static bool changesElements(const Call &call) {
    return standardFunction(call, "moves") ||
           standardFunction(call, "writes") || standardFunction(call, "fills");
  }

  /// Amendment 18: an algorithm of the standard library assigns the elements
  /// of the ranges it is given, by their iterators or as views of them, or
  /// moves them (the table's `writes`, `fills`, `moves`): what they own
  /// ends, but in a move what a pointer owns.
  void elements(Flow &flow, const Call &call) {
    const bool moves = standardFunction(call, "moves");
    const bool fills = standardFunction(call, "fills");
    if (!moves && !fills && !standardFunction(call, "writes"))
      return;
    for (const Call::Argument &argument : llvm::reverse(call.arguments)) {
      const clang::QualType type = argument.expression->getType();
      llvm::SmallVector<clang::QualType, 4> named;
      // (What it adds to a container, `insert` follows.)
      if (fills && inserts(type))
        return;
      if (CxxKinds::anyCallable(type) || type->isFunctionType() ||
          type->isFunctionPointerType() || type->isMemberPointerType() ||
          !(type->isPointerType() || kinds.view(type)) || inserts(type) ||
          !kinds.pointsTo(type, named) || named.empty())
        continue;
      // (An output no borrow can be into, a `std::ostream_iterator`: this is
      // the end of the range it reads.)
      if (fills && &argument == &call.arguments[1] &&
          clang::ASTContext::hasSameUnqualifiedType(
              type, call.arguments[0].expression->getType()))
        return;
      if (llvm::none_of(named, [&](clang::QualType element) {
            return !element.isConstQualified() && kinds.holdsOwners(element);
          })) {
        if (fills)
          return;
        continue;
      }
      const bool plain = moves && passesConst(call) &&
                         llvm::all_of(named, [&](clang::QualType element) {
                           return kinds.movesPlainly(element);
                         });
      invalidate(flow, fit(points(flow, argument.expression), named.front()),
                 plain ? Ends::Itself : Ends::Into, End::Why::Called, call.at,
                 call.callee, nullptr, nullptr, named.front());
      if (fills)
        return;
    }
  }

  [[nodiscard]] static bool standardFunction(const Call &call,
                                             llvm::StringRef trait) {
    if (call.callee == nullptr || !isStandard(*call.callee))
      return false;
    const core::LibrarySpec &table = core::LibrarySpec::shipped();
    if (!llvm::isa<clang::CXXMethodDecl>(call.callee))
      return table.functionIs(CxxKinds::qualifiedName(*call.callee),
                              trait.str());
    const clang::Expr *object = call.functionObject;
    const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(
        object == nullptr ? nullptr : object->IgnoreParenImpCasts());
    return named != nullptr &&
           table.functionIs(CxxKinds::qualifiedName(*named->getDecl()),
                            trait.str());
  }

  /// Whether the object of class `made` a call returns or constructs can
  /// keep a borrow of `argument`, of type `given`, that it takes by
  /// reference.
  [[nodiscard]] bool madeKeeps(const Call &call, const Call::Argument &argument,
                               const clang::CXXRecordDecl &made,
                               clang::QualType given, bool constructs) {
    const auto index =
        static_cast<unsigned>(&argument - call.arguments.begin());
    const auto count = static_cast<unsigned>(call.arguments.size());
    if (constructs)
      return kinds.keepsArgument(made, given, index, count);
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&made);
    if (specialization == nullptr || !standardFunction(call, "makes"))
      return kinds.mayBorrow(&made, given);
    // `std::make_pair` makes each part from an argument; `std::make_unique`
    // the one object from all of them.
    const llvm::SmallVector<clang::QualType, 4> parts =
        CxxKinds::typeArguments(*specialization);
    if (parts.empty() ||
        (parts.size() == count && kinds.holdsParts(*specialization)))
      return kinds.keepsArgument(made, given, index, count);
    return kinds.partKeeps(parts.front(), given, index, count);
  }

  /// An argument the standard library compares a range's elements with, and
  /// does not point its result into: a view it returns by value
  /// (`std::ranges::find(v, 3)`) is into the argument that owns or views
  /// what it names, when there is one that holds objects of its type (or a
  /// view of a range), and not at another argument that is only of that type.
  [[nodiscard]] bool onlyCompared(const Call &call,
                                  const Call::Argument &argument,
                                  clang::QualType type, bool constructs) {
    const auto *record = type->getAsCXXRecordDecl();
    if (constructs || record == nullptr || call.callee == nullptr ||
        !isStandard(*call.callee) || standardFunction(call, "makes") ||
        !kinds.pointsAt(record, argument.expression->getType()))
      return false;
    return llvm::any_of(call.arguments, [&](const Call::Argument &other) {
      const clang::QualType given = other.expression->getType();
      if (&other != &argument && rangeView(given) && !rangeView(type))
        return true;
      return &other != &argument &&
             (given->isArrayType() || given->isRecordType()) &&
             kinds.mayBorrow(record, given) && !kinds.pointsAt(record, given) &&
             kinds.reaches(given, argument.expression->getType());
    });
  }

  /// Amendment 93: `parameter` is an rvalue reference to an object that holds
  /// no view: its caller gives the object up, and reads no reference or pointer
  /// the function returns as one into it (`returned` holds the function to
  /// that).
  [[nodiscard]] bool givenUp(const clang::ParmVarDecl &parameter) {
    const clang::QualType type = parameter.getType();
    return type->isRValueReferenceType() &&
           !parameter.hasAttr<clang::LifetimeBoundAttr>() &&
           !kinds.tracked(type->getPointeeType()) &&
           !kinds.holdsErased(type->getPointeeType());
  }

  /// A lambda that captured a copy of a callable holds what that one does, and
  /// so does what is made of it, of `type`, which hides it:
  /// `std::function<void()>([f = run_] { f(); })`.
  [[nodiscard]] Value copiedCallables(const Flow &flow,
                                      const clang::Expr &expression,
                                      clang::QualType type) {
    Value value;
    if (kinds.erased(type) && !kinds.view(type) &&
        !kinds.tracked(expression.getType()) &&
        kinds.holdsErased(expression.getType()))
      for (const Loan &loan : lentCallables(flow, &expression).loans)
        if (loan.root.except != nullptr || localRoot(loan.root))
          value.add(loan);
    return value;
  }

  /// What a reference (or marked) argument gives a result of `type`.
  [[nodiscard]] Value contribution(const Flow &flow, const Call &call,
                                   const Call::Argument &argument,
                                   clang::QualType type, bool names,
                                   bool constructs) {
    const clang::Expr *expression = argument.expression;
    // (The standard library keeps no reference to a default argument.)
    if (llvm::isa<clang::CXXDefaultArgExpr>(expression) &&
        call.callee != nullptr && isStandard(*call.callee))
      return {};
    const clang::QualType given = expression->getType();
    if (given->isNullPtrType())
      return {};
    if (given->isPointerType())
      // (`std::function<int(int)>(f)` of a pointer to a function.)
      return given->isFunctionPointerType() && constructs
                 ? Value{}
                 : pointee(flow, expression);
    if (!expression->isGLValue())
      return kinds.tracked(given) ? points(flow, expression) : Value{};
    Value value;
    // What an algorithm finds in a view of a range is in the range.
    if (kinds.tracked(given) && !constructs && rangeView(given) &&
        !rangeView(type))
      value.add(inRange(flow, expression));
    const bool same = CxxKinds::related(given, type);
    // A copy or a move of a view; and what erases its contents copies them
    // in (`std::function`, `std::async`): it keeps their borrows, not
    // their place.
    // RFC 0053 §6: a conversion of a smart pointer to a base
    // (`std::unique_ptr<Base>` from `std::unique_ptr<D>`) is a move.
    const auto *from =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            given->getAsCXXRecordDecl());
    const auto *to =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type->getAsCXXRecordDecl());
    const bool converts =
        from != nullptr && to != nullptr &&
        from->getSpecializedTemplate() == to->getSpecializedTemplate() &&
        !CxxKinds::typeArguments(*from).empty() &&
        !CxxKinds::typeArguments(*to).empty() &&
        CxxKinds::related(CxxKinds::typeArguments(*from)[0],
                          CxxKinds::typeArguments(*to)[0]);
    // (`std::exchange(rest->next, nullptr)`: an object that a function of the
    // library returns, of the type it was given, is that one's, moved.)
    const bool copies =
        (constructs &&
         (same || converts || CxxKinds::holdsCopy(type, given))) ||
        (!constructs && !names && same && !type->isPointerType() &&
         call.callee != nullptr && isStandard(*call.callee));
    const bool erases = kinds.erased(type) && !kinds.view(type);
    // RFC 0052 §6: an object no member of which could name the view, or what
    // it points to, copies it (a `std::string` made from a
    // `std::string_view`). (What a smart pointer to a base points to, its
    // type does not say.)
    if (kinds.tracked(given)) {
      const clang::CXXRecordDecl *made =
          names ? nullptr : type->getAsCXXRecordDecl();
      if (made == nullptr || copies || erases ||
          kinds.polymorphicHolder(given) ||
          (argument.parameter != nullptr &&
           argument.parameter->hasAttr<clang::LifetimeBoundAttr>()) ||
          kinds.mayBorrow(made, given) || kinds.mayBorrowThrough(made, given))
        value.add(made != nullptr && !copies && !erases &&
                          kinds.pointsAt(made, given)
                      ? via(points(flow, expression), expression)
                      : points(flow, expression));
    } else {
      value.add(copiedCallables(flow, *expression, type));
    }
    if ((names || type->isPointerType()) && !constructs) {
      // A reference or pointer result can be the argument itself only if
      // it has its type.
      if (same)
        value.add(object(flow, expression));
      else if (kinds.reaches(given, type))
        value.add(object(flow, expression).inside());
    } else if (!constructs && call.callee != nullptr && inViews(*call.callee) &&
               rangeView(type)) {
      // A view an adaptor makes refers to the range it is given, whatever it
      // may find in it later; it copies another view, a predicate or a number
      // (and an adaptor's own, `std::views::take(3)`), and moves a temporary.
      if (expression->isLValue() && isRange(given) && !rangeView(given) &&
          !kinds.pureView(given))
        value.add(object(flow, expression));
    } else if ((!kinds.pureView(given) ||
                (type->isRecordType() &&
                 (kinds.pointsAt(type->getAsCXXRecordDecl(), given) ||
                  (isRange(given) && !rangeView(given) &&
                   !CxxKinds::pointerClass(given) &&
                   kinds.mayBorrow(type->getAsCXXRecordDecl(), given))))) &&
               !copies && !erases &&
               !(constructs && kinds.copiesLambda(type, given)) &&
               !onlyCompared(call, argument, type, constructs) &&
               (!type->isRecordType() ||
                madeKeeps(call, argument, *type->getAsCXXRecordDecl(), given,
                          constructs))) {
      // A copy or a move of a view points where the view does, not into
      // the object it was copied from; and a class whose members could
      // not refer to the argument keeps no borrow of it. RFC 0052 §6: a
      // view whose members name an object of the argument's type points
      // at it (`std::ref(v)`, a span of an array). (An array of views holds
      // them itself: a span of one points into it.)
      const clang::CXXRecordDecl *made = type->getAsCXXRecordDecl();
      Value named = object(flow, expression);
      if (onlyRefersToAliased(type, given))
        llvm::erase_if(named.loans, [&](const Loan &loan) {
          return loan.depth > 0 && !localRoot(loan.root);
        });
      if ((made != nullptr && kinds.pointsAt(made, given)) ||
          takesWhole(call, argument, type, constructs))
        value.add(named);
      else
        value.add(named.inside());
    }
    return value;
  }

  /// RFC 0068 amendment 2: what is made (`type`, or what the `std::unique_ptr`
  /// owns) can keep of `given`, an object of an aliased class, a reference to
  /// it and nothing that it owns. One that some owner holds in a block outlives
  /// every reference to it.
  [[nodiscard]] bool onlyRefersToAliased(clang::QualType type,
                                         clang::QualType given) {
    given = given.getNonReferenceType();
    if (!kinds.refersToAliased(ast.getLValueReferenceType(given)))
      return false;
    if (kinds.polymorphicHolder(type))
      if (const auto *holder =
              llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
                  type->getAsCXXRecordDecl());
          holder != nullptr && !CxxKinds::typeArguments(*holder).empty())
        type = CxxKinds::typeArguments(*holder).front();
    return !kinds.mayOwn(given, type, /*near=*/false);
  }

  //===--------------------------------------------------------------------===//
  // Effects
  //===--------------------------------------------------------------------===//

  [[nodiscard]] static bool ended(const Loan &loan, const Loan &object,
                                  Ends ends) {
    // (What a guard says of a locked member ends with the lock; a change of
    // one ends what points into the member.)
    if (ends != Ends::All && object.root.kind == RootKind::Guard &&
        object.root.field != nullptr)
      return false;
    // (The deepest level stands for every one below it.)
    const unsigned level = std::min(object.depth, Loan::Deepest - 1);
    switch (ends) {
    case Ends::All:
      return true;
    case Ends::Into:
    case Ends::Iterators:
      return loan.depth > level;
    case Ends::Nothing:
      return false;
    case Ends::Elements:
      return loan.depth > level && !loan.apartBelow(level, 2);
    case Ends::Itself:
      return loan.depth > level && !loan.apartBelow(level, 1);
    }
    llvm_unreachable("covered switch");
  }

  /// A local whose borrows are references to objects, and not iterators: a
  /// reference or a pointer, or a view of contiguous memory (the table's
  /// `checked`: a `std::string_view` into a string that did not move); or an
  /// object that only holds such (a `std::tuple` of pointers, a struct of the
  /// program with one).
  [[nodiscard]] bool plainReference(clang::QualType declared,
                                    unsigned depth = 0) {
    clang::QualType type = declared.getNonReferenceType();
    if (type->isPointerType())
      type = type->getPointeeType();
    // (A polymorphic object, and a class with a member that owns one, is no
    // iterator.)
    const bool parts = CxxKinds::pointerLike(declared) && onlyPolymorphic(type);
    if (!kinds.tracked(type) || parts || CxxKinds::tableIs(type, "checked"))
      return true;
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition() || record->isLambda() ||
        kinds.erased(type) || depth > 4)
      return false;
    if (CxxKinds::tableIs(type, "values")) {
      const auto *made =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      return made != nullptr &&
             llvm::all_of(CxxKinds::typeArguments(*made),
                          [&](clang::QualType argument) {
                            const clang::CXXRecordDecl *of =
                                argument->getAsCXXRecordDecl();
                            // (An allocator, a comparison.)
                            return (of != nullptr && of->hasDefinition() &&
                                    of->isEmpty()) ||
                                   plainReference(argument, depth + 1);
                          });
    }
    record = record->getDefinition();
    return !isLibrary(*record) &&
           llvm::all_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return plainReference(base.getType(), depth + 1);
                        }) &&
           llvm::all_of(record->fields(), [&](const clang::FieldDecl *field) {
             return plainReference(field->getType(), depth + 1);
           });
  }

  /// Whether a local of `type` with `loan` iterates what an element of
  /// `object` holds, not `object`: `u[1].begin()`, for a hash table of vectors,
  /// is as good after `u[2]`. (An iterator of a view of a range may keep one
  /// into each, and so may a class of the program that holds more than one
  /// pointer.)
  [[nodiscard]] bool inElement(clang::QualType type, const Loan &loan,
                               const Loan &object) {
    if (loan.depth <= object.depth + 1 || loan.depth >= Loan::Deepest ||
        !kinds.pureView(type) || rangeView(type) || rangeIterator(type))
      return false;
    const clang::CXXRecordDecl *record =
        type.getNonReferenceType()->getAsCXXRecordDecl();
    return isStandard(*record) || onePointer(record);
  }

  /// A class whose only member, or its only member's, and so on, is a pointer.
  [[nodiscard]] static bool onePointer(const clang::CXXRecordDecl *record) {
    for (unsigned step = 0; record != nullptr && step < 4; ++step) {
      if (!record->hasDefinition() || record->getNumBases() != 0 ||
          std::distance(record->field_begin(), record->field_end()) != 1)
        return false;
      const clang::QualType member = (*record->field_begin())->getType();
      if (member->isPointerType())
        return true;
      record = member->getAsCXXRecordDecl();
    }
    return false;
  }

  /// What a parameter that holds a reference names (`object`: `a.v`, for an
  /// `Adder &a` with a `std::vector<...> &v`) may change as a whole where it is
  /// changed through the parameter: a borrow into it (`a.v[0]`) ends, if a
  /// borrow of its type can. (Through a `std::span` only elements change, and
  /// a call of a callable does not change what it is.)
  [[nodiscard]] bool throughNamed(const Loan &object,
                                  const clang::VarDecl &borrow, End::Why why) {
    const clang::VarDecl *holder = object.root.variable();
    if (!object.root.beyond || holder == nullptr ||
        (why != End::Why::Reached && why != End::Why::Object &&
         why != End::Why::Runs))
      return false;
    clang::QualType type = typeOf(*holder).getNonReferenceType();
    if (type->isPointerType())
      type = type->getPointeeType();
    return writable(type) &&
           kinds.endsThrough(type, typeOf(borrow), /*written=*/true);
  }

  /// Whether `loan` is a `const` member of the object it is into, or what the
  /// member holds: what changes the object leaves both where they are (a
  /// `const` table of commands), as nothing assigns the object.
  [[nodiscard]] static bool lasting(const Loan &loan) {
    const clang::FieldDecl *field = loan.root.field;
    if (field == nullptr || !field->getType().isConstQualified() ||
        loan.depth > 1 || loan.root.beyond)
      return false;
    if (loan.root.kind == RootKind::This)
      return true;
    const clang::VarDecl *variable = loan.root.variable();
    if (variable == nullptr)
      return false;
    clang::QualType type = variable->getType().getNonReferenceType();
    if (type->isPointerType())
      type = type->getPointeeType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    const auto *parent =
        llvm::dyn_cast<clang::CXXRecordDecl>(field->getParent());
    return record != nullptr && parent != nullptr &&
           record->getCanonicalDecl() == parent->getCanonicalDecl();
  }

  /// RFC 0052 §5.2: `variable` names, or holds, a callable of a parameter, or
  /// some of them, which a call of another one leaves as it is: the caller
  /// passes none that changes what it is passed with (`for (const auto &run :
  /// callbacks) run();`).
  [[nodiscard]] bool lentWith(const Loan &loan,
                              const clang::VarDecl &variable) {
    if (!loan.root.beyond ||
        !llvm::isa_and_nonnull<clang::ParmVarDecl>(loan.root.variable()))
      return false;
    clang::QualType type = typeOf(variable).getNonReferenceType();
    if (const clang::QualType element = steppedOver(type); !element.isNull())
      type = element.getNonReferenceType();
    return kinds.holdsErased(type);
  }

  /// " through 'x'", for a message that says what changes `root`; nothing if
  /// that is `root` by its name.
  [[nodiscard]] std::string through(const clang::Expr &changer,
                                    const Root &root) {
    const std::string by = spell(&changer, ast);
    return by == nameOf(root) ? "" : " through " + by;
  }

  /// Amendment 98: whether a change of `object`, of `type` (if it is known),
  /// ends `loan`, held in a local of type `borrow`, which came out of a call
  /// that does not say how deep it is in its root: if the object can own what
  /// the borrow names.
  [[nodiscard]] bool endsDeeper(const Loan &loan, const Loan &object, Ends ends,
                                clang::QualType type, clang::QualType borrow) {
    // (What is reached through a view, at the place it is known to be at, is
    // what the view points at.)
    if (!loan.deeper || (type.isNull() && loan == object) ||
        ends == Ends::Nothing || object.root.kind == RootKind::Guard ||
        object.root.except != nullptr)
      return false;
    if (type.isNull())
      type = rootType(object.root);
    if (type.isNull())
      type = rootType(loan.root);
    return type.isNull() ||
           (kinds.holdsOwners(type) && !rootType(loan.root).isNull() &&
            asBytes(rootType(loan.root), borrow)) ||
           kinds.mayOwn(type, borrow,
                        /*near=*/ends == Ends::Elements ||
                            ends == Ends::Itself);
  }

  /// RFC 0053, amendment 117: `object`, which changes, is a member, and `loan`,
  /// held in a local of type `borrow`, is of the whole object, for no one says
  /// what in it the borrow is into (`row = app.find(id); write(app.log);`): the
  /// member can own nothing that the borrow names.
  [[nodiscard]] bool besideMember(const Loan &loan, const Loan &object,
                                  clang::QualType borrow) {
    if (object.root.field == nullptr || loan.root.field != nullptr ||
        object.root.kind == RootKind::Guard || object.root.except != nullptr ||
        loan.root.except != nullptr)
      return false;
    clang::QualType member = object.root.field->getType().getNonReferenceType();
    if (member->isPointerType())
      member = member->getPointeeType();
    const clang::QualType whole = rootType(loan.root);
    return !whole.isNull() && !member->isVoidType() &&
           !(kinds.holdsOwners(member) && asBytes(whole, borrow)) &&
           !kinds.mayOwn(member, borrow, /*near=*/false);
  }

  /// RFC 0068 §3: the type of the object that `root` stands for, if other paths
  /// may lead to it or to what it owns: what a pointer or a reference parameter
  /// or `this` refers to, what a member of theirs does, or, for the place of a
  /// borrow (`own`), a local.
  [[nodiscard]] clang::QualType reachedAt(const Root &root, bool own) const {
    clang::QualType type;
    if (root.beyond && root.field != nullptr)
      type = root.field->getType();
    else if (const clang::VarDecl *variable = root.variable();
             variable != nullptr &&
             (own || llvm::isa<clang::ParmVarDecl>(variable)))
      type = CxxKinds::pointerLike(variable->getType()) || !own
                 ? variable->getType()
                 : ast.getPointerType(variable->getType());
    else if (const auto *method =
                 llvm::dyn_cast<clang::CXXMethodDecl>(&function);
             root.kind == RootKind::This && method != nullptr &&
             method->isInstance())
      type = ast.getPointerType(method->getFunctionObjectParameterType());
    return type.isNull() || !CxxKinds::pointerLike(type)
               ? clang::QualType()
               : type->getPointeeType();
  }

  /// Amendment 3: `holder`, the type of an owner that borrows nothing but
  /// objects of aliased classes (a tree with links back), outlives `root`,
  /// which it was taken from: those objects are in blocks, not in `root`.
  [[nodiscard]] bool outlivesRoot(clang::QualType holder, const Root &root) {
    if (root.beyond || root.field != nullptr || !kinds.refersToAliased(holder))
      return false;
    const clang::QualType type = rootType(root);
    // (What only refers to one does too, if it is of what `root` refers to and
    // does not own: `return &*it;`, of an iterator over a tree.)
    return !type.isNull() && !type->isPointerType() &&
           !kinds.endsWithAliased(type) &&
           ((holder->isRecordType() && kinds.holdsOwners(holder)) ||
            !kinds.mayOwn(type, holder, /*near=*/false));
  }

  /// §3: a place in an object, or the object, which may be, or own, one of an
  /// aliased class.
  struct Reached {
    clang::QualType type;
    unsigned depth = 0;
    const Root *root = nullptr;
    const clang::FieldDecl *member = nullptr;
    bool shared = false;
    [[nodiscard]] bool direct() const {
      return CxxKinds::aliased(type->getAsCXXRecordDecl());
    }
    [[nodiscard]] const clang::FieldDecl *field() const {
      if (root == nullptr)
        return member;
      return root->beyond ? nullptr : root->field;
    }
  };
  [[nodiscard]] llvm::SmallVector<Reached, 2>
  reachedBy(llvm::ArrayRef<Loan> loans, const Reference &reference,
            bool own) const {
    llvm::SmallVector<Reached, 2> all;
    for (const Loan &loan : loans)
      if (const clang::QualType type = reachedAt(loan.root, own);
          !type.isNull() && (!loan.root.beyond || loan.root.field != nullptr))
        all.push_back({.type = type,
                       .depth = loan.depth,
                       .root = &loan.root,
                       .member = nullptr,
                       .shared = false});
    for (const Reference::Object &each : reference.into)
      if (own || !each.passed)
        all.push_back({.type = ast.getCanonicalTagType(each.record),
                       .depth = each.depth,
                       .root = nullptr,
                       .member = each.field,
                       .shared = each.shared});
    return all;
  }

  /// A shared pointer to an object of an aliased class.
  [[nodiscard]] static bool sharesAliased(clang::QualType type) {
    const clang::QualType pointee = subject(type);
    return pointee != type.getNonReferenceType() &&
           CxxKinds::aliased(pointee->getAsCXXRecordDecl());
  }

  /// §3: a change of `object`, of `type` if that is known, ends a borrow into
  /// what an aliased object owns, at `place`, that another path leads to: the
  /// two may be one object, or what changes may own the other.
  [[nodiscard]] bool endsAliased(const Reached &place, const Reached &object,
                                 Ends ends, clang::QualType type) {
    const bool direct = place.direct();
    if (place.depth == 0 || ends == Ends::Nothing ||
        object.type.isConstQualified() ||
        (place.root != nullptr && object.root != nullptr &&
         place.root->kind == object.root->kind &&
         place.root->base == object.root->base))
      return false;
    if (!direct) {
      // (What an object that owns aliased ones holds of one of them: the
      // object's own bytes are at depth 1, unless it is a part of the owner.
      // Of a shared pointer to one, `reference` says which each is: here, only
      // whether what changes may own that pointer.)
      clang::QualType changed = type;
      if (changed.isNull())
        changed =
            object.field() != nullptr ? object.field()->getType() : object.type;
      return object.direct() &&
             (!sharesAliased(place.field() != nullptr ? place.field()->getType()
                                                      : place.type) ||
              kinds.mayOwn(changed, ast.getPointerType(place.type),
                           /*near=*/false)) &&
             (place.depth > 1 || kinds.aliasedPart(place.type) != nullptr) &&
             kinds.mayOwn(place.type, ast.getPointerType(object.type),
                          /*near=*/false);
    }
    if (CxxKinds::related(place.type, object.type) &&
        (place.field() == nullptr || object.field() == nullptr ||
         place.field() == object.field()) &&
        (ends == Ends::All || place.depth > object.depth))
      return true;
    // (An owner of it that is changed is another than the one that led there.)
    if (place.shared)
      return false;
    if (type.isNull())
      type =
          object.field() != nullptr ? object.field()->getType() : object.type;
    return kinds.mayOwn(type, ast.getPointerType(place.type), /*near=*/false);
  }

  /// `type`: of the objects, where it is known.
  void
  invalidate(Flow &flow, const Value &reached, Ends ends, End::Why why,
             clang::SourceLocation at, const clang::NamedDecl *by,
             const clang::Expr *with = nullptr,
             llvm::function_ref<bool(const clang::VarDecl &)> only = nullptr,
             clang::QualType type = {}) {
    Value objects = reached;
    // (Amendment 118: what an object was given as `const` it does not change.)
    if (why == End::Why::Reached || why == End::Why::Object)
      llvm::erase_if(objects.loans,
                     [](const Loan &loan) { return loan.reads; });
    const bool byOwn = ofObject && ofClass(by);
    if (observed != nullptr && objects.reference && ends != Ends::Nothing)
      observed->changesGiven = observed->changesHeld = true;
    if (observed != nullptr)
      for (const Loan &loan : objects.loans) {
        const auto *given =
            llvm::dyn_cast_or_null<clang::ParmVarDecl>(loan.root.variable());
        // (What a member that is a view points to; a parameter taken by value
        // is the function's own.)
        if (loan.root.kind == RootKind::This
                ? loan.root.beyond
                : given != nullptr &&
                      (loan.depth != 0 || given->getType()->isReferenceType() ||
                       given->getType()->isPointerType()))
          observed->changesGiven = true;
        if (loan.root.kind == RootKind::This && loan.root.beyond)
          observed->changesHeld = true;
        if (loan.root.kind == RootKind::This && !loan.root.beyond)
          if (const MemberFacts::Change change{.object = loan,
                                               .ends = ends,
                                               .empty = flow.empty,
                                               .byOwn = byOwn,
                                               .type = type};
              !llvm::is_contained(observed->changes, change))
            observed->changes.push_back(change);
      }
    // (What changes a member may store in it.)
    if (!flow.empty.empty() && ends != Ends::Nothing)
      for (const Loan &loan : objects.loans)
        fills(flow, loan.root);
    const bool change = why == End::Why::Changed || why == End::Why::Called ||
                        why == End::Why::Reached || why == End::Why::Object ||
                        why == End::Why::Runs;
    endsKept(flow, objects, ends, why, at, by, type);
    // RFC 0068 §2: what calls of the program change, or a move, ends no
    // pointer to an object of an aliased class: its block waits.
    // (One that a `std::unique_ptr`, which is moved, held is a reference then.)
    if (why == End::Why::Moved)
      for (auto &[variable, borrow] : flow.borrows)
        if (borrow.end.why == End::Why::None &&
            kinds.refersToAliased(typeOf(*variable)))
          llvm::erase_if(borrow.loans, [&](const Loan &loan) {
            const bool held =
                llvm::any_of(objects.loans, [&](const Loan &object) {
                  return loan.root.overlaps(object.root) &&
                         loan.apartBelow(object.depth, 1);
                });
            borrow.reference = borrow.reference || held;
            return held;
          });
    // (Nor does the end of what an owner of such objects was taken from.)
    if (why == End::Why::Destroyed)
      for (auto &[variable, borrow] : flow.borrows)
        if (borrow.end.why == End::Why::None)
          llvm::erase_if(borrow.loans, [&](const Loan &loan) {
            return outlivesRoot(typeOf(*variable), loan.root) &&
                   llvm::any_of(objects.loans, [&](const Loan &object) {
                     return loan.root.overlaps(object.root);
                   });
          });
    const bool stays = why == End::Why::Moved ||
                       (change && (by == nullptr || !isLibrary(*by) ||
                                   why != End::Why::Changed));
    // §3: which of them others may have pointers to.
    const auto changed = change || why == End::Why::Moved
                             ? reachedBy(objects.loans, objects.reference,
                                         /*own=*/false)
                             : llvm::SmallVector<Reached, 2>();
    for (auto &[variable, borrow] : flow.borrows) {
      if (borrow.end.why != End::Why::None ||
          llvm::is_contained(objects.through, variable) ||
          (stays && kinds.refersToAliased(typeOf(*variable))) ||
          (only && !only(*variable)) ||
          (ends == Ends::Iterators && plainReference(variable->getType())))
        continue;
      for (const Loan &loan : borrow.loans) {
        if (why == End::Why::Runs && lentWith(loan, *variable))
          continue;
        // RFC 0068 §3: what an aliased object refers to is no part of what a
        // borrow into the object is into (a node's children, not its parent's).
        if (change && loan.root.beyond && loan.root.field == nullptr)
          if (const clang::QualType holder = reachedAt(loan.root, false);
              !holder.isNull() &&
              CxxKinds::aliased(holder->getAsCXXRecordDecl()) &&
              kinds.borrowsOfAliased(holder, typeOf(*variable)))
            continue;
        if (change && !objects.loans.empty() &&
            llvm::all_of(objects.loans, [&](const Loan &object) {
              return anotherMember(*variable, loan, object) ||
                     besideMember(loan, object, typeOf(*variable)) ||
                     (!loan.root.overlaps(object.root) &&
                      !shareOwner(*variable, loan, object));
            }))
          continue;
        // (A reference parameter whose member is moved names the object, which
        // is there: what is moved of it, `usePlace` knows.)
        const bool named = why == End::Why::Moved && loan.depth == 0 &&
                           loan.root.variable() == variable &&
                           loan.root.field == nullptr && !loan.root.beyond;
        // A change of an object ends what points into it, not what points
        // at it or beside it.
        const auto *hit = llvm::find_if(objects.loans, [&](const Loan &object) {
          return loan.root.overlaps(object.root) &&
                 (object.via == nullptr || object.via != variable) &&
                 (!named || object.root.field == nullptr) &&
                 (ended(loan, object, ends) ||
                  endsDeeper(loan, object, ends, type, typeOf(*variable)) ||
                  (loan.depth == object.depth &&
                   throughNamed(object, *variable, why))) &&
                 (ends != Ends::Iterators ||
                  !inElement(typeOf(*variable), loan, object)) &&
                 (!change || object.root.field != nullptr || !lasting(loan));
        });
        const auto *shared =
            hit == objects.loans.end() && change
                ? llvm::find_if(objects.loans,
                                [&](const Loan &object) {
                                  return shareOwner(*variable, loan, object) &&
                                         (ended(loan, object, ends) ||
                                          (loan.depth == object.depth &&
                                           why != End::Why::Changed));
                                })
                : objects.loans.end();
        if (shared != objects.loans.end()) {
          borrow.end = {.why = End::Why::Shared,
                        .at = at,
                        .root = shared->root,
                        .by = by,
                        .kept = loan.root};
          break;
        }
        if (hit == objects.loans.end())
          continue;
        // ("The globals" a call may change: the one the borrow is into.)
        borrow.end = {.why = why,
                      .at = at,
                      .root = hit->root.kind == RootKind::Global &&
                                      hit->root.base == nullptr
                                  ? loan.root
                                  : hit->root,
                      .by = by,
                      .with = with};
        break;
      }
      if (borrow.end.why == End::Why::None && !changed.empty() &&
          !kinds.refersToAliased(typeOf(*variable))) {
        // (An object behind a pointer to its base holds a borrow only if what
        // gave it says so: a call that made it (`node->clone()`) or a member
        // that it was taken from does not.)
        Loans held = borrow.loans;
        if (onlyPolymorphic(typeOf(*variable)))
          llvm::erase_if(held, [](const Loan &loan) {
            return loan.deeper || loan.root.beyond;
          });
        for (const Reached &place :
             reachedBy(held, borrow.reference, /*own=*/true))
          if (llvm::any_of(changed, [&](const Reached &object) {
                return endsAliased(place, object, ends, type);
              })) {
            borrow.end = {.why = End::Why::Aliased,
                          .at = at,
                          .root = objects.loans.empty()
                                      ? Root{}
                                      : objects.loans.front().root,
                          .by = by,
                          .with = with};
            break;
          }
      }
    }
  }

  /// Amendment 88: `target`, a member of `*this`, now keeps the borrows of
  /// `source`: what a parameter owns among them does not change before the
  /// constructor returns. (Another function keeps no view of what its
  /// parameters own.)
  void keepsGiven(Flow &flow, const Value &target, const Value &source,
                  clang::QualType stored) {
    if (writtenAs != nullptr || target.loans.size() != 1 ||
        !llvm::isa<clang::CXXConstructorDecl>(&function))
      return;
    const Loan &into = target.loans.front();
    if (into.root.kind != RootKind::This || into.root.beyond ||
        into.root.field == nullptr || into.root.except != nullptr)
      return;
    Loans given;
    for (const Loan &loan : source.loans)
      if (const auto *parameter =
              llvm::dyn_cast_or_null<clang::ParmVarDecl>(loan.root.variable());
          parameter != nullptr && loan.depth > 0 && ownLocal(*parameter) &&
          CxxKinds::pointerLike(parameter->getType()))
        given.push_back(loan);
    const clang::FieldDecl *field = into.root.field;
    auto *found = llvm::find_if(
        flow.kept, [&](const auto &each) { return each.first == field; });
    // (Assigned as a whole, it no longer keeps what it did.)
    if (found != flow.kept.end() &&
        (into.depth == 0 &&
         clang::ASTContext::hasSameUnqualifiedType(
             field->getType().getNonReferenceType(),
             stored.getNonReferenceType()) &&
         (CxxKinds::pointerLike(stored) || kinds.pureView(stored)))) {
      flow.kept.erase(found);
      found = flow.kept.end();
    }
    if (given.empty())
      return;
    if (found == flow.kept.end()) {
      flow.kept.push_back({field, Borrow{.loans = given, .end = {}}});
      return;
    }
    for (const Loan &loan : given)
      if (!llvm::is_contained(found->second.loans, loan))
        found->second.loans.push_back(loan);
  }

  /// Amendment 88: what a parameter gave the object is ended by the changes the
  /// unit sees: by the library, an assignment, or a member function it read.
  void endsKept(Flow &flow, const Value &objects, Ends ends, End::Why why,
                clang::SourceLocation at, const clang::NamedDecl *by,
                clang::QualType type) {
    const auto *callee = llvm::dyn_cast_or_null<clang::FunctionDecl>(by);
    if (flow.kept.empty() || why != End::Why::Changed ||
        (callee != nullptr && !isLibrary(*callee) &&
         !factsOf(*callee).has_value()))
      return;
    for (auto &[field, borrow] : flow.kept) {
      if (borrow.end.why != End::Why::None ||
          (ends == Ends::Iterators && plainReference(field->getType())))
        continue;
      for (const Loan &object : objects.loans)
        if (llvm::any_of(borrow.loans, [&](const Loan &loan) {
              return loan.root.overlaps(object.root) &&
                     (ended(loan, object, ends) ||
                      endsDeeper(loan, object, ends, type, field->getType()));
            })) {
          borrow.end = {.why = why,
                        .at = at,
                        .root = object.root,
                        .by = by,
                        .with = nullptr};
          break;
        }
    }
  }

  /// Not what the pointers in the variable that `named` names lead to. (What a
  /// reference refers to may be there itself: `for (std::string &s : span)`.)
  [[nodiscard]] static Value withoutBeyond(Value target,
                                           const clang::DeclRefExpr &named) {
    const clang::VarDecl *variable = variableOf(named);
    llvm::erase_if(target.loans, [&](const Loan &loan) {
      return loan.root.beyond && variable != nullptr &&
             loan.root.variable() == variable->getCanonicalDecl();
    });
    return target;
  }

  /// `call`, of a member function of a container, may run code of the program
  /// that changes something else: a copy, a move or the end of an element that
  /// the program wrote, or a constructor that is given what it may change
  /// (`scopes.emplace_back(table)`; not `views.push_back(View(node))`).
  [[nodiscard]] bool makesElement(const Call &call) {
    const clang::QualType type = objectType(call);
    if (!kinds.runsProgram(type))
      return false;
    return kinds.copyRunsProgram(type) ||
           llvm::any_of(call.arguments, [&](const Call::Argument &argument) {
             const clang::QualType given = argument.expression->getType();
             return !CxxKinds::holdsCopy(type, given) &&
                    (kinds.writesThrough(given) ||
                     (given->isRecordType() && !given.isConstQualified() &&
                      argument.expression->isGLValue() &&
                      !llvm::isa<clang::MaterializeTemporaryExpr>(
                          argument.expression->IgnoreParenImpCasts())));
           });
  }

  /// Amendment 122: what a member function of a container of the library
  /// changes when its object, `target`, is a member of an object that the
  /// function names (`defs.used.push_back(p)`): the member, and nothing that
  /// the pointers beside it lead to.
  /// Amendment 123: or is such a container itself, of objects that hold borrows
  /// (`tokens.pop()`): what these point to stays.
  [[nodiscard]] Value memberItself(const Call &call, Value target) {
    if (const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(
            call.object == nullptr ? nullptr : strip(call.object));
        named != nullptr && call.method != nullptr &&
        CxxKinds::libraryOwner(call.method->getParent()) &&
        !kinds.erased(objectType(call)) && !makesElement(call)) {
      return withoutBeyond(std::move(target), *named);
    }
    const auto *member =
        call.object == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::MemberExpr>(strip(call.object));
    const clang::CXXRecordDecl *record =
        member == nullptr ? nullptr : member->getType()->getAsCXXRecordDecl();
    if (record == nullptr || !isLibrary(*record) ||
        kinds.erased(member->getType()) ||
        (viewOrErased(member->getType()) && !CxxKinds::libraryOwner(record)))
      return target;
    const clang::Expr *base = member;
    while (const auto *part = llvm::dyn_cast<clang::MemberExpr>(base)) {
      if (part->isArrow() || part->getType()->isReferenceType() ||
          part->getMemberDecl()->getType()->isReferenceType())
        return target;
      base = strip(part->getBase());
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(base);
    return named == nullptr ? target : withoutBeyond(std::move(target), *named);
  }

  /// What the member function `call` calls changes of its object.
  void changeObject(Flow &flow, const Value &changed, Ends ends,
                    const Call &call, clang::QualType type) {
    ofObject = true;
    invalidate(flow, changed, ends, End::Why::Changed, call.at, call.method,
               nullptr, nullptr, type);
    ofObject = false;
  }

  /// `by` is another member function of this function's class.
  [[nodiscard]] bool ofClass(const clang::NamedDecl *by) const {
    const auto *callee = llvm::dyn_cast_or_null<clang::CXXMethodDecl>(by);
    const auto *own = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
    return callee != nullptr && own != nullptr && !callee->isStatic() &&
           callee->getParent()->getCanonicalDecl() ==
               own->getParent()->getCanonicalDecl();
  }

  /// Amendment 84: something may be stored in what `root` names.
  static void fills(Flow &flow, const Root &root) {
    if (root.kind == RootKind::This && !root.beyond)
      llvm::erase_if(flow.empty, [&](const clang::FieldDecl *field) {
        return (root.field == nullptr || root.field == field) &&
               (root.except == nullptr || !root.except->contains(field));
      });
  }

  /// RFC 0053, amendment 51: what the member function `call` calls does to
  /// its object, if its body is in the unit and is checked, and no other
  /// function may run in its place.
  [[nodiscard]] std::optional<MemberFacts> factsOf(const Call &call) {
    if (call.object == nullptr || call.method == nullptr ||
        call.method->isStatic() || isLibrary(*call.method) ||
        call.method->getParent()->isLambda() ||
        llvm::isa<clang::CXXConstructorDecl, clang::CXXDestructorDecl>(
            call.method) ||
        (call.method->isVirtual() &&
         !call.method->hasAttr<clang::FinalAttr>() &&
         !call.method->getParent()->hasAttr<clang::FinalAttr>()))
      return std::nullopt;
    return factsOf(*call.method);
  }

  /// The same, of one function.
  [[nodiscard]] std::optional<MemberFacts>
  factsOf(const clang::FunctionDecl &callee) {
    const clang::FunctionDecl *definition = nullptr;
    const clang::Stmt *written = callee.getBody(definition);
    if (written == nullptr || definition->isDefaulted() ||
        definition->isDependentContext() ||
        llvm::isa<clang::CoroutineBodyStmt>(written) || !kinds.checked ||
        !kinds.checked(*definition))
      return std::nullopt;
    if (kinds.callees == nullptr)
      kinds.callees = std::make_shared<CalleeFacts>();
    CalleeFacts &callees = *kinds.callees;
    const clang::FunctionDecl *named = definition->getCanonicalDecl();
    if (const auto found = callees.of.find(named); found != callees.of.end())
      return found->second.known ? std::optional(found->second) : std::nullopt;
    for (std::size_t i = 0; i < callees.reading.size(); ++i)
      if (callees.reading[i].function == named) {
        callees.reading.back().used = std::min(callees.reading.back().used, i);
        return callees.reading[i].sofar;
      }
    const std::size_t mine = callees.reading.size();
    MemberFacts found;
    bool unknown = false;
    if (const auto before = callees.partly.find(named);
        before != callees.partly.end()) {
      const CalleeFacts::Partly &partly = before->second;
      if (partly.used < mine &&
          partly.at > callees.reading[partly.used].since) {
        callees.reading.back().used =
            std::min(callees.reading.back().used, partly.used);
        return partly.facts.known ? std::optional(partly.facts) : std::nullopt;
      }
      found = partly.facts;
      unknown = !found.known;
    }
    if (mine >= DeepestCallee)
      return std::nullopt;
    unsigned since = 0;
    for (unsigned round = 0;; ++round) {
      since = callees.bodies;
      callees.reading.push_back(
          {.function = named, .sofar = found, .used = mine, .since = since});
      callees.reading.back().sofar.known = true;
      const unsigned grown = callees.grown;
      MemberFacts now =
          CxxFlow(ast, kinds, *definition, *written, nullptr, report).facts();
      const std::size_t used = callees.reading.back().used;
      callees.reading.pop_back();
      ++callees.bodies;
      const bool grew =
          !now.known || now.changes.size() != found.changes.size() ||
          now.runs != found.runs || now.changesGiven != found.changesGiven ||
          now.changesHeld != found.changesHeld ||
          now.stored.size() != found.stored.size() ||
          now.storedOwn.size() != found.storedOwn.size() ||
          now.storedViews != found.storedViews ||
          now.leaves.size() != found.leaves.size() ||
          now.given.size() != found.given.size() || now.hides != found.hides ||
          now.result.loans.size() != found.result.loans.size();
      found = std::move(now);
      if (used < mine) {
        // (Only as good as what is known of the function still being read,
        // which reads this one again as long as anything it reaches grows.)
        callees.reading.back().used =
            std::min(callees.reading.back().used, used);
        callees.grown += grew && (!unknown || found.known) ? 1 : 0;
        callees.partly[named] = {
            .facts = found, .used = used, .at = callees.bodies};
        return found.known ? std::optional(found) : std::nullopt;
      }
      if (!found.known || (!grew && grown == callees.grown))
        break;
      if (round >= MostReadings) {
        found.known = false;
        break;
      }
    }
    // (Those that were read for it are as good now, if it is known.)
    for (auto &[each, partly] : callees.partly)
      if (partly.used >= mine && found.known && partly.at > since)
        callees.of.emplace(each, partly.facts);
    std::erase_if(callees.partly, [&](const auto &each) {
      return each.second.used >= mine || each.first == named;
    });
    callees.of[named] = found;
    return found.known ? std::optional(found) : std::nullopt;
  }
  static constexpr unsigned DeepestCallee = 24;
  static constexpr unsigned MostReadings = 16;

  /// Amendment 108: a function keeps nothing of the view `parameter`, passed
  /// by value: it says so (`std::string_view WEAVEC_BORROWED text`), or it is
  /// virtual and does not say that it does (WEAVEC_ESCAPES). What is virtual
  /// is called where its class is not known.
  [[nodiscard]] bool lentView(const clang::ParmVarDecl &parameter) {
    const auto *of =
        llvm::dyn_cast<clang::FunctionDecl>(parameter.getDeclContext());
    const clang::QualType type = parameter.getType();
    if (of == nullptr || type->isReferenceType() || !kinds.pureView(type) ||
        CxxKinds::anyCallable(type) || kinds.erased(type) ||
        llvm::isa<clang::CXXConstructorDecl>(of))
      return false;
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(of);
    const unsigned index = parameter.getFunctionScopeIndex();
    return says(*of, index, BorrowedAnnotation) ||
           (method != nullptr && method->isVirtual() && !isLibrary(*method) &&
            !says(*of, index, EscapesAnnotation));
  }
  [[nodiscard]] bool says(const clang::FunctionDecl &of, unsigned index,
                          llvm::StringRef annotation) {
    return llvm::any_of(of.redecls(), [&](const clang::FunctionDecl *each) {
      return index < each->getNumParams() &&
             hasAnnotation(
                 annotationsOf(each->getParamDecl(index)->getType(), ast),
                 annotation);
    });
  }

  /// The function through which `of` may be called, itself or one that it
  /// overrides, that lends it the view `index`: null if each says it is kept.
  [[nodiscard]] const clang::FunctionDecl *
  lentThrough(const clang::FunctionDecl &of, unsigned index) {
    if (index < of.getNumParams() && lentView(*of.getParamDecl(index)))
      return &of;
    if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&of))
      for (const clang::CXXMethodDecl *base : method->overridden_methods())
        if (const clang::FunctionDecl *found = lentThrough(*base, index))
          return found;
    return nullptr;
  }

  /// What to do about a view that `call`, of a function whose body the unit
  /// does not have, may keep.
  [[nodiscard]] std::string lentFix(const Call &call) {
    if (call.callee == nullptr || isLibrary(*call.callee) ||
        llvm::isa<clang::CXXConstructorDecl>(call.callee) ||
        factsOf(*call.callee).has_value())
      return {};
    for (const Call::Argument &argument : call.arguments)
      if (argument.parameter != nullptr &&
          !argument.parameter->getType()->isReferenceType() &&
          kinds.pureView(argument.parameter->getType()) &&
          !CxxKinds::anyCallable(argument.parameter->getType()))
        return "keep the object it points into alive as long, or, if " +
               called(call.callee) +
               " keeps nothing of it, declare its parameter "
               "'" +
               shownType(argument.parameter->getType(), ast) +
               " WEAVEC_BORROWED " + argument.parameter->getNameAsString() +
               "'";
    return {};
  }

  /// Amendment 108: no view of a parameter that is lent is kept.
  void checkLent(const Value &source, clang::SourceLocation at) {
    if (!emit)
      return;
    for (const Loan &loan : source.loans) {
      const auto *parameter =
          llvm::dyn_cast_or_null<clang::ParmVarDecl>(loan.root.variable());
      if (parameter == nullptr || !loan.root.beyond || !ownLocal(*parameter) ||
          parameter->getDeclContext() != &function)
        continue;
      const unsigned index = parameter->getFunctionScopeIndex();
      const clang::FunctionDecl *lends = lentThrough(function, index);
      if (lends == nullptr)
        continue;
      if (says(*lends, index, BorrowedAnnotation))
        error(at, rule::Escape,
              "the view " + nameOf(loan.root) +
                  " is kept here, and its function says that it is only lent",
              parameter->getLocation(),
              "store a copy that owns its data ('std::string'), or remove "
              "WEAVEC_BORROWED: callers then keep what they pass alive");
      else
        error(at, rule::Escape,
              "the view " + nameOf(loan.root) + " is kept here, and '" +
                  lends->getQualifiedNameAsString() +
                  "', which is virtual, does not say so",
              lends->getParamDecl(index)->getLocation(),
              "store a copy that owns its data ('std::string'), or declare "
              "the parameter WEAVEC_ESCAPES here and in each override, so "
              "that callers keep what they pass alive");
    }
  }

  /// Amendment 64: what `source` borrows is stored where `facts` cannot
  /// follow it.
  /// `target`: where, if that is known.
  void noteStored(const Value &source, clang::SourceLocation at,
                  const Value *target = nullptr) {
    checkLent(source, at);
    if (observed == nullptr)
      return;
    const bool beyond =
        target == nullptr || target->loans.empty() ||
        llvm::any_of(target->loans, [](const Loan &loan) {
          return loan.root.kind != RootKind::This || loan.root.beyond;
        });
    if (beyond)
      noteOwn(source, observed->leaves);
    for (const Loan &loan : source.loans) {
      if (loan.root.kind == RootKind::This) {
        if (loan.root.beyond)
          observed->storedViews = true;
        else if (!llvm::is_contained(observed->storedOwn, loan))
          observed->storedOwn.push_back(loan);
        continue;
      }
      const auto *parameter =
          llvm::dyn_cast_or_null<clang::ParmVarDecl>(loan.root.variable());
      if (parameter == nullptr || !ownLocal(*parameter))
        continue;
      const unsigned index = parameter->getFunctionScopeIndex();
      if (!llvm::is_contained(observed->stored, index))
        observed->stored.push_back(index);
      if (beyond && !llvm::is_contained(observed->storedBeyond, index))
        observed->storedBeyond.push_back(index);
    }
  }

  /// Amendment 91: a function of the program may store a view it is given in
  /// what its object, or another argument, refers to: `names.add(text)`, of a
  /// `struct Names { std::vector<std::string_view> &all; }`.
  void storesThrough(Flow &flow, const Call &call) {
    if (call.callee == nullptr || isLibrary(*call.callee) ||
        llvm::isa<clang::CXXConstructorDecl>(call.callee))
      return;
    const std::optional<MemberFacts> facts = factsOf(*call.callee);
    const auto into = [&](const clang::Expr *holder, clang::QualType type,
                          const Value &through, bool own) {
      type = type.getNonReferenceType();
      if (type->isPointerType() || !kinds.tracked(type) || kinds.erased(type) ||
          CxxKinds::anyCallable(type))
        return;
      for (const Call::Argument &argument : call.arguments) {
        if (argument.expression == holder || argument.parameter == nullptr)
          continue;
        const clang::QualType given = argument.expression->getType();
        if (given->isPointerType() || !kinds.pureView(given) ||
            kinds.erased(given) || CxxKinds::anyCallable(given) ||
            (facts.has_value() &&
             !llvm::is_contained(
                 facts->storedBeyond,
                 argument.parameter->getFunctionScopeIndex())) ||
            !kinds.leadsToPlace(type, given))
          continue;
        const Value source = stored(flow, argument, &call);
        // (What `this` keeps is reported as that.)
        if (own) {
          noteStored(source, argument.expression->getExprLoc(), &through);
          continue;
        }
        Value places = through;
        // (Where what it was given before points is no place.)
        llvm::erase_if(places.loans, [&](const Loan &loan) {
          const clang::VarDecl *variable = loan.root.variable();
          return variable != nullptr && !loan.root.beyond &&
                 !kinds.tracked(typeOf(*variable).getNonReferenceType());
        });
        if (outside(places))
          storedOutside(places, source, argument.expression->getExprLoc(),
                        "what " + spell(holder, ast) + " refers to",
                        /*viewTarget=*/true, type);
        keepWithin(flow, places, source);
      }
    };
    if (call.object != nullptr && call.method != nullptr &&
        !call.method->getParent()->isLambda()) {
      const Value target = objectOf(flow, call);
      into(call.object, objectType(call), viewOf(flow, target),
           outside(target));
    }
    for (const Call::Argument &argument : call.arguments)
      if (argument.parameter != nullptr)
        into(argument.expression, argument.expression->getType(),
             points(flow, argument.expression), /*own=*/false);
  }

  /// Amendment 84: what `value` has of `*this` is added to `into`.
  static void noteOwn(const Value &value, llvm::SmallVectorImpl<Loan> &into) {
    for (const Loan &loan : value.loans)
      if (loan.root.kind == RootKind::This && !llvm::is_contained(into, loan))
        into.push_back(loan);
  }

  /// Amendment 64: `argument` is a view that the body of the function called,
  /// which the unit has, stores nowhere but in its own locals: a class that
  /// holds a view or a reference (a printer on its stream, a parser on its
  /// tokens) only reads it (`void line(std::string_view text)`).
  [[nodiscard]] bool onlyLent(const Call &call,
                              const Call::Argument &argument) {
    if (argument.parameter == nullptr || call.callee == nullptr ||
        isLibrary(*call.callee))
      return false;
    const clang::QualType type = argument.parameter->getType();
    if (type->isReferenceType() || !kinds.pureView(type) ||
        kinds.erased(type) || CxxKinds::anyCallable(type) ||
        kinds.writesThrough(type) || keeps(argument.parameter))
      return false;
    // Amendment 126: a copy of an object that it leads to is no borrow of it,
    // and is seen by no check of the body.
    const auto takesCopy = [&](const Call::Argument &other) {
      return &other != &argument && other.parameter != nullptr &&
             CxxKinds::pointerLike(other.parameter->getType()) &&
             onlyPolymorphic(other.parameter->getType()->getPointeeType());
    };
    if (leadsToHolders(type) &&
        ((call.object != nullptr && onlyPolymorphic(objectType(call))) ||
         llvm::any_of(call.arguments, takesCopy)))
      return false;
    if (lentView(*argument.parameter))
      return true;
    if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(call.callee);
        method != nullptr &&
        (llvm::isa<clang::CXXConstructorDecl>(method) ||
         method->getParent()->isLambda() ||
         (method->isVirtual() && !method->hasAttr<clang::FinalAttr>() &&
          !method->getParent()->hasAttr<clang::FinalAttr>())))
      return false;
    const std::optional<MemberFacts> facts = factsOf(*call.callee);
    if (facts.has_value())
      return !llvm::is_contained(facts->stored,
                                 argument.parameter->getFunctionScopeIndex());
    // Amendment 89: nor does one whose body the unit does not have, if nothing
    // it is called on or given has a place for the view.
    return call.object != nullptr &&
           !kinds.keepsSomewhere(objectType(call), type) &&
           llvm::none_of(call.arguments, [&](const Call::Argument &other) {
             return &other != &argument && other.parameter != nullptr &&
                    CxxKinds::pointerLike(other.parameter->getType()) &&
                    kinds.keepsSomewhere(
                        other.parameter->getType()->getPointeeType(), type);
           });
  }

  /// Amendment 64: what a member function of the program stores of its object
  /// in what else it is given: what its body says, or anything in the object
  /// that something of type `into` can point to.
  [[nodiscard]] Value givesOwn(const Flow &flow, const Call &call,
                               clang::QualType into) {
    Value given;
    if (call.method == nullptr || CxxKinds::lendsObject(*call.method))
      return given;
    const Value object = objectOf(flow, call);
    const std::optional<MemberFacts> facts = factsOf(call);
    if (kinds.tracked(objectType(call)) &&
        (!facts.has_value() || facts->storedViews))
      given.add(viewOf(flow, object));
    if (isLibrary(*call.method))
      return given;
    if (facts.has_value())
      for (const Loan &part : facts->storedOwn)
        given.add(placed(object, part));
    else if (couldName(into, objectType(call)))
      given.add(object.inside());
    return given;
  }

  /// Amendment 94: the body of the member function called stores nothing that
  /// it is given as `argument`: a callable it only calls.
  [[nodiscard]] bool lentByBody(const Call &call,
                                const Call::Argument &argument) {
    if (argument.parameter == nullptr || keeps(argument.parameter))
      return false;
    const std::optional<MemberFacts> facts = factsOf(call);
    return facts.has_value() &&
           !llvm::is_contained(facts->stored,
                               argument.parameter->getFunctionScopeIndex());
  }

  /// Amendment 64: what a function of the program refers to by a parameter
  /// that is no view and does not say WEAVEC_ESCAPES, and what it is only
  /// lent, it keeps nowhere.
  [[nodiscard]] bool keptNowhere(const Call &call,
                                 const Call::Argument &argument) {
    if (argument.parameter == nullptr)
      return false;
    // (Amendment 126: nor is anything kept of what a number was read from.)
    if (const clang::QualType type = argument.parameter->getType();
        type->isArithmeticType() || type->isEnumeralType())
      return true;
    if (call.callee == nullptr || isLibrary(*call.callee))
      return false;
    return lentByBody(call, argument) || onlyLent(call, argument) ||
           (argument.parameter->getType()->isReferenceType() &&
            !kinds.tracked(argument.expression->getType()) &&
            !CxxKinds::anyCallable(argument.expression->getType()) &&
            !keeps(argument.parameter));
  }

  /// `part`, a place in the object of a call, seen from the caller.
  [[nodiscard]] static Value placed(const Value &objects, const Loan &part) {
    Value value;
    value.reference = objects.reference;
    value.shared = objects.shared;
    value.through = objects.through;
    for (Loan loan : objects.loans) {
      if (loan.depth == 0 && loan.root.field == nullptr) {
        loan.root.field = part.root.field;
        loan.root.except = part.root.except;
        loan.root.part = part.root.part;
        loan.root.level = part.root.level;
        loan.root.inner = part.root.inner;
      } else if (part.root.field != nullptr && part.root.except == nullptr) {
        loan.select(*part.root.field);
      }
      loan.apart |= static_cast<std::uint8_t>(part.apart << loan.depth);
      loan.deeper |= part.deeper;
      loan.depth = std::min(loan.depth + part.depth, Loan::Deepest);
      value.add(loan);
    }
    return value;
  }

  /// What the reference, pointer or view a member function returns points
  /// into, when its body says it.
  [[nodiscard]] std::optional<Value> returnedPart(const Flow &flow,
                                                  const Call &call) {
    const std::optional<MemberFacts> facts = factsOf(call);
    if (!facts.has_value())
      return std::nullopt;
    // (`table(name)`, of this object: what the body reached is what this
    // function reaches.)
    if (!facts->returns.has_value() && facts->returnsReached.has_value() &&
        !facts->returnsReached->loans.empty() &&
        llvm::isa<clang::CXXThisExpr>(
            strip(call.object)->IgnoreParenImpCasts()))
      return facts->returnsReached;
    if (!facts->returns.has_value() || facts->returns->loans.empty())
      return std::nullopt;
    const Value objects = objectOf(flow, call);
    Value value;
    value.reference = facts->returns->reference;
    value.shared = facts->returns->shared;
    for (const Loan &part : facts->returns->loans)
      value.add(placed(objects, part));
    return value;
  }

  /// The member function `call` calls returns only borrows of what the
  /// references and views in its object lead to, its body says.
  [[nodiscard]] bool returnsWhatItNames(const Call &call) {
    const std::optional<MemberFacts> facts = factsOf(call);
    return facts.has_value() && facts->returnsReached.has_value() &&
           !facts->returnsReached->loans.empty() &&
           llvm::all_of(facts->returnsReached->loans,
                        [](const Loan &loan) { return loan.root.beyond; });
  }

  /// `facts`: a `return` of `value`, made from `expression`.
  void observeReturn(const Value &value, const clang::Expr &expression) {
    if (observed == nullptr ||
        expression.isNullPointerConstant(
            ast, clang::Expr::NPC_ValueDependentIsNotNull) !=
            clang::Expr::NPCK_NotNull)
      return;
    const auto outside = [](const Loan &loan) {
      return loan.root.kind != RootKind::This;
    };
    if (value.loans.empty() || llvm::any_of(value.loans, outside)) {
      observed->returnsOwn = false;
      observed->returnsReached.reset();
    }
    if (observed->returnsReached.has_value()) {
      observed->returnsReached->add(value);
      observed->returnsReached->through.clear();
    }
    if (value.loans.empty() || llvm::any_of(value.loans, [](const Loan &loan) {
          return loan.root.kind == RootKind::This
                     ? loan.root.beyond
                     : !llvm::isa_and_nonnull<clang::ParmVarDecl>(
                           loan.root.variable());
        }))
      observed->returnsPart.reset();
    if (observed->returnsPart.has_value())
      for (const Loan &loan : value.loans)
        if (loan.root.kind == RootKind::This)
          observed->returnsPart->add(loan);
    if (!observed->returnsOwn ||
        llvm::any_of(value.loans,
                     [](const Loan &loan) { return loan.root.beyond; }))
      observed->returns.reset();
    if (!observed->returns.has_value())
      return;
    observed->returns->add(value);
    observed->returns->through.clear();
  }

  /// Amendment 51: the object of `call` (a smart pointer, a `std::optional`:
  /// the table's `nullable`) is empty there: the call is the first thing done
  /// where the object was tested so (`if (!slot) slot = ...;`). It holds
  /// nothing for the call to end.
  [[nodiscard]] bool knownEmpty(const Call &call,
                                const clang::Expr &expression) {
    if (!CxxKinds::tableIs(pointerType(call), "nullable"))
      return false;
    const std::optional<Place> place = placeOf(call.object);
    if (!place.has_value() ||
        llvm::any_of(call.arguments, [&](const Call::Argument &argument) {
          return mentions(*argument.expression, *place);
        }))
      return false;
    const clang::Stmt *at = &expression;
    const clang::Stmt *up = parents.getParent(at);
    while (llvm::isa_and_nonnull<clang::Expr>(up)) {
      if (!llvm::isa<clang::ExprWithCleanups, clang::ParenExpr, clang::CastExpr,
                     clang::CXXBindTemporaryExpr>(up))
        return false;
      at = up;
      up = parents.getParent(at);
    }
    if (const auto *block = llvm::dyn_cast_or_null<clang::CompoundStmt>(up)) {
      if (block->body_empty() || block->body_front() != at)
        return false;
      at = up;
      up = parents.getParent(at);
    }
    const auto *test = llvm::dyn_cast_or_null<clang::IfStmt>(up);
    if (test == nullptr || (test->getThen() != at && test->getElse() != at))
      return false;
    bool empty = false;
    const std::optional<Place> tested = testedPlace(*test->getCond(), empty);
    return tested == place && empty == (test->getThen() == at);
  }

  /// The place whose emptiness is what `condition` tests: `empty`, whether
  /// it is empty where the condition holds.
  [[nodiscard]] static std::optional<Place>
  testedPlace(const clang::Expr &condition, bool &empty) {
    const clang::Expr *at = &condition;
    while (true) {
      at = strip(at)->IgnoreParenImpCasts();
      const auto *negated = llvm::dyn_cast<clang::UnaryOperator>(at);
      if (negated == nullptr || negated->getOpcode() != clang::UO_LNot)
        break;
      empty = !empty;
      at = negated->getSubExpr();
    }
    if (const auto *converts = llvm::dyn_cast<clang::CXXMemberCallExpr>(at))
      return llvm::isa_and_nonnull<clang::CXXConversionDecl>(
                 converts->getMethodDecl())
                 ? placeOf(converts->getImplicitObjectArgument())
                 : std::nullopt;
    const auto *compares = llvm::dyn_cast<clang::CXXOperatorCallExpr>(at);
    if (compares == nullptr || compares->getNumArgs() != 2 ||
        (compares->getOperator() != clang::OO_EqualEqual &&
         compares->getOperator() != clang::OO_ExclaimEqual) ||
        !compares->getArg(1)->getType()->isNullPtrType())
      return std::nullopt;
    if (compares->getOperator() == clang::OO_EqualEqual)
      empty = !empty;
    return placeOf(compares->getArg(0));
  }

  [[nodiscard]] static bool mentions(const clang::Stmt &within,
                                     const Place &place) {
    if (const auto *expression = llvm::dyn_cast<clang::Expr>(&within))
      if (const std::optional<Place> named = placeOf(expression);
          named.has_value() && *named == place)
        return true;
    return llvm::any_of(within.children(), [&](const clang::Stmt *child) {
      return child != nullptr && mentions(*child, place);
    });
  }

  /// §5: the place `std::move(x)` (or a cast to an rvalue) moves from.
  [[nodiscard]] std::optional<Place> movedFrom(const clang::Expr *expression) {
    expression = strip(expression);
    while (
        const auto *temporary =
            llvm::dyn_cast_or_null<clang::MaterializeTemporaryExpr>(expression))
      expression = strip(temporary->getSubExpr());
    const clang::Expr *operand = nullptr;
    if (const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(expression);
        call != nullptr && call->isCallToStdMove())
      operand = call->getArg(0);
    else if (const auto *cast =
                 llvm::dyn_cast_or_null<clang::CXXStaticCastExpr>(expression);
             cast != nullptr && cast->isXValue())
      operand = cast->getSubExpr();
    if (operand == nullptr || !kinds.holdsOwners(operand->getType()))
      return std::nullopt;
    operand = operand->IgnoreParenImpCasts();
    const clang::FieldDecl *field = nullptr;
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(operand)) {
      field = llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
      if (field == nullptr)
        return std::nullopt;
      operand = member->getBase()->IgnoreParenImpCasts();
      if (llvm::isa<clang::CXXThisExpr>(operand))
        return Place{nullptr, field};
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(operand);
    const clang::VarDecl *variable =
        named == nullptr ? nullptr : variableOf(*named);
    if (variable == nullptr || !variable->hasLocalStorage())
      return std::nullopt;
    return Place{variable->getCanonicalDecl(), field};
  }

  [[nodiscard]] static Value rootOf(const Place &place) {
    Value value;
    value.loans.push_back(
        {.root = {.kind =
                      place.first == nullptr ? RootKind::This : RootKind::Var,
                  .base = place.first,
                  .field = place.second},
         .depth = 0});
    return value;
  }

  /// Whether a parameter takes what `std::move` offers.
  [[nodiscard]] static bool takes(const clang::ParmVarDecl *parameter) {
    if (parameter == nullptr)
      return false;
    const clang::QualType type = parameter->getType();
    return type->isRValueReferenceType() ||
           (!type->isReferenceType() && type->isRecordType());
  }

  /// §7: the callee keeps the argument: the parameter says WEAVEC_ESCAPES,
  /// or takes by value a type that hides what it holds (a `std::function`
  /// taken by value is one the callee means to store; one it only calls is
  /// taken by reference to const).
  [[nodiscard]] bool keeps(const clang::ParmVarDecl *parameter) {
    if (parameter == nullptr)
      return false;
    const clang::QualType type = parameter->getType();
    if (hasAnnotation(annotationsOf(type, ast), EscapesAnnotation) ||
        hasAnnotation(annotationsOf(type, ast), SendsAnnotation))
      return true;
    // RFC 0057 §4.2: a row of the table says the C library keeps it
    // (`kept`: the value given to pthread_setspecific).
    if (const auto *declared =
            llvm::dyn_cast<clang::FunctionDecl>(parameter->getDeclContext());
        declared != nullptr && declared->getIdentifier() != nullptr &&
        declared->isExternC() && !declared->hasBody())
      if (const auto row = libraryRowOf(*declared, declared->getNumParams());
          row && row->entry != nullptr && row->alias == nullptr)
        if (const core::LibraryParam *kept =
                row->entry->param(parameter->getFunctionScopeIndex());
            kept != nullptr && kept->kept)
          return true;
    if (type->isLValueReferenceType() || !kinds.erased(type) ||
        viewsCallables(type))
      return false;
    // A template's parameter that an instantiation gave such a type was
    // not declared with it: a callable taken as `F f` is called. (One of a
    // class template's own type is an element's: `bool push(T value)`; and a
    // `std::function<void(const Event &)>` says what it is, whatever `Event`
    // the call names.)
    const auto *callee =
        llvm::dyn_cast<clang::FunctionDecl>(parameter->getDeclContext());
    const clang::FunctionDecl *pattern =
        callee == nullptr ? nullptr : callee->getTemplateInstantiationPattern();
    const unsigned index = parameter->getFunctionScopeIndex();
    if (pattern == nullptr || index >= pattern->getNumParams() ||
        (callee->getPrimaryTemplate() == nullptr && !isLibrary(*callee)))
      return true;
    const clang::QualType written = pattern->getParamDecl(index)->getType();
    return isLibrary(*callee)
               ? !written->isDependentType()
               : !written.getNonReferenceType()->isTemplateTypeParmType();
  }

  /// Whether a call can change what an argument for `parameter` owns (§6,
  /// rule 3).
  [[nodiscard]] bool changes(const clang::ParmVarDecl *parameter) const {
    if (parameter == nullptr)
      return false;
    const clang::QualType type = parameter->getType();
    if (!type->isLValueReferenceType() && !type->isPointerType())
      return false;
    const clang::QualType target = type->getPointeeType();
    // RFC 0053 §7 (D7): `mutable` makes `const` shallow for the caller.
    return (!target.isConstQualified() || kinds.mutableOwners(target)) &&
           kinds.holdsOwners(target) &&
           !CxxKinds::accessorParameter(*parameter, type->isPointerType());
  }

  /// What a call may change of an argument: nothing it owns; what its
  /// elements own (a range algorithm's, which sorts them but neither adds
  /// nor removes one); all of it.
  enum class Change : std::uint8_t { Nothing, Elements, Everything };

  /// `changes`, told more closely for the standard library's templates that
  /// take what they are given by a forwarding reference: those that copy it
  /// into what they make (a constructor, `emplace_back`, `std::make_pair`)
  /// change it only if a constructor of the program could; an algorithm of
  /// `std::ranges` changes the elements at most, and a view changes
  /// nothing; and the table's `reads` functions change nothing themselves.
  [[nodiscard]] Change changedBy(const Call &call,
                                 const Call::Argument &argument) {
    if (!changes(argument.parameter) || lambdaOnlyReads(argument) ||
        (call.callee != nullptr && !isLibrary(*call.callee) &&
         onlyLooks(*call.callee)))
      return Change::Nothing;
    const auto *callee = llvm::dyn_cast<clang::FunctionDecl>(
        argument.parameter->getDeclContext());
    const clang::QualType given = argument.expression->getType();
    if (callee == nullptr || !isStandard(*callee) || given->isPointerType())
      return Change::Everything;
    const bool reads = standardFunction(call, "reads");
    if (!forwarding(*argument.parameter))
      return reads ? Change::Nothing : Change::Everything;
    // (A callable passed on is called, which may change itself.)
    const clang::CXXRecordDecl *record = given->getAsCXXRecordDecl();
    if (CxxKinds::anyCallable(given) || record == nullptr)
      return Change::Everything;
    if (inRanges(*callee) && !callee->getReturnType()->isVoidType()) {
      // (A range of the program may do anything where it is iterated.)
      if (!isLibrary(*record))
        return Change::Everything;
      return (reads || inViews(*callee)) && passesConst(call)
                 ? Change::Nothing
                 : Change::Elements;
    }
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(callee);
    if (reads && passesConst(call))
      return Change::Nothing;
    const bool makes = standardFunction(call, "makes") ||
                       (method != nullptr && call.functionObject == nullptr &&
                        method->getOverloadedOperator() != clang::OO_Call);
    if (!makes)
      return Change::Everything;
    // What it makes: the function's own type arguments, or its class's.
    llvm::SmallVector<clang::QualType, 8> made;
    if (const clang::TemplateArgumentList *own =
            callee->getTemplateSpecializationArgs())
      for (const clang::TemplateArgument &each : own->asArray())
        if (each.getKind() == clang::TemplateArgument::Type &&
            !each.getAsType()->isReferenceType())
          made.push_back(each.getAsType());
    if (method != nullptr)
      if (const auto *of =
              llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(
                  method->getParent()))
        made.append(CxxKinds::typeArguments(*of));
    return llvm::any_of(made,
                        [&](clang::QualType part) {
                          return madeByChanging(part, given, 0);
                        })
               ? Change::Everything
               : Change::Nothing;
  }

  /// Amendment 22: `argument` is given to a parameter of a lambda written in
  /// this function, whose body only reads what it refers to, returns it (its
  /// uses are the caller's), or keeps its address.
  [[nodiscard]] bool lambdaOnlyReads(const Call::Argument &argument) {
    const auto *call = argument.parameter == nullptr
                           ? nullptr
                           : llvm::dyn_cast<clang::CXXMethodDecl>(
                                 argument.parameter->getDeclContext());
    if (call == nullptr || !call->getParent()->isLambda() ||
        call->getBody() == nullptr || !parents.hasParent(call->getBody()) ||
        !reading.insert(argument.parameter->getCanonicalDecl()).second)
      return false;
    const bool pointer = argument.parameter->getType()->isPointerType();
    const bool reads = everyUse(
        call->getBody(), *argument.parameter,
        [&](const clang::DeclRefExpr &use) {
          return (!pointer && llvm::isa_and_nonnull<clang::ReturnStmt>(
                                  parents.getParentIgnoreParens(&use))) ||
                 constUse(&use, false, pointer, 0, /*numbers=*/true);
        });
    reading.erase(argument.parameter->getCanonicalDecl());
    return reads;
  }

  /// A parameter declared `T &&` for the function's own template parameter
  /// `T` (`Args &&...`), which takes an lvalue as it is.
  [[nodiscard]] static bool forwarding(const clang::ParmVarDecl &parameter) {
    const auto *callee =
        llvm::dyn_cast<clang::FunctionDecl>(parameter.getDeclContext());
    const clang::FunctionTemplateDecl *primary =
        callee == nullptr ? nullptr : callee->getPrimaryTemplate();
    const clang::FunctionDecl *pattern =
        primary == nullptr ? nullptr
                           : callee->getTemplateInstantiationPattern();
    if (pattern == nullptr)
      pattern = primary == nullptr ? nullptr : primary->getTemplatedDecl();
    if (pattern == nullptr || pattern->getNumParams() == 0)
      return false;
    clang::QualType type =
        pattern
            ->getParamDecl(std::min(parameter.getFunctionScopeIndex(),
                                    pattern->getNumParams() - 1))
            ->getType();
    if (const auto *pack = type->getAs<clang::PackExpansionType>())
      type = pack->getPattern();
    if (!type->isRValueReferenceType() ||
        type->getPointeeType().isConstQualified())
      return false;
    const auto *own =
        type->getPointeeType()->getAs<clang::TemplateTypeParmType>();
    return own != nullptr &&
           own->getDepth() >= primary->getTemplateParameters()->getDepth();
  }

  /// A view of `std::ranges`, which may refer to a range that owns its
  /// elements; an iterator is not one.
  [[nodiscard]] static bool rangeView(clang::QualType type) {
    return rangeView(type.getNonReferenceType()->getAsCXXRecordDecl());
  }
  [[nodiscard]] static bool rangeView(const clang::CXXRecordDecl *record) {
    return record != nullptr && isLibrary(*record) &&
           llvm::isa<clang::NamespaceDecl>(
               record->getDeclContext()->getRedeclContext()) &&
           llvm::StringRef(CxxKinds::qualifiedName(*record))
               .starts_with("std::ranges::");
  }

  /// A function of `std::ranges`, or of one of its inner namespaces.
  [[nodiscard]] static bool inRanges(const clang::FunctionDecl &function) {
    return inside(function, "std::ranges") || pipes(function);
  }
  [[nodiscard]] static bool inViews(const clang::FunctionDecl &function) {
    return inside(function, "std::ranges::views") || pipes(function);
  }
  /// `range | adaptor`: older versions of libc++ declare the operator in
  /// `std` itself.
  [[nodiscard]] static bool pipes(const clang::FunctionDecl &function) {
    return function.getOverloadedOperator() == clang::OO_Pipe &&
           isStandard(function);
  }
  [[nodiscard]] static bool inside(const clang::FunctionDecl &function,
                                   llvm::StringRef space) {
    const std::string name = CxxKinds::qualifiedName(function);
    return llvm::StringRef(name).starts_with((space + "::").str());
  }

  /// Amendment 101: `range | adaptor` of the library's calls none of what the
  /// adaptor holds: a step of the view it makes does.
  [[nodiscard]] static bool onlyMakesView(const Call &call) {
    return call.callee != nullptr && pipes(*call.callee) &&
           llvm::none_of(call.arguments, [](const Call::Argument &argument) {
             const clang::CXXRecordDecl *record =
                 argument.expression->getType()->getAsCXXRecordDecl();
             return record != nullptr && !isLibrary(*record) &&
                    CxxKinds::anyCallable(argument.expression->getType());
           });
  }

  /// No callable the call is given (or that one of its arguments holds: a
  /// range adaptor's closure) takes an element it could change.
  [[nodiscard]] bool passesConst(const Call &call) {
    return llvm::all_of(call.arguments, [&](const Call::Argument &argument) {
      return takesConst(argument.expression->getType(), 0);
    });
  }
  [[nodiscard]] bool takesConst(clang::QualType type, unsigned depth) {
    type = type.getNonReferenceType();
    clang::QualType called = type;
    if (called->isPointerType())
      called = called->getPointeeType();
    if (const auto *member = called->getAs<clang::MemberPointerType>()) {
      const auto *prototype =
          member->getPointeeType()->getAs<clang::FunctionProtoType>();
      return prototype == nullptr || prototype->isConst();
    }
    const auto reads = [&](clang::QualType parameter) {
      return !parameter->isReferenceType() && !parameter->isPointerType()
                 ? !writable(parameter)
                 : parameter->getPointeeType().isConstQualified();
    };
    if (const auto *prototype = called->getAs<clang::FunctionProtoType>())
      return llvm::all_of(prototype->param_types(), reads);
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition() || depth > 8)
      return record == nullptr;
    if (isLibrary(*record)) {
      // (What it holds; its own comparisons and projections only read.)
      const auto *specialization =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      return specialization == nullptr ||
             llvm::all_of(CxxKinds::typeArguments(*specialization),
                          [&](clang::QualType argument) {
                            return takesConst(argument, depth + 1);
                          });
    }
    if (!CxxKinds::hasCallOperator(record))
      return true;
    const auto operatorReads = [&](const clang::FunctionDecl &body) {
      return llvm::all_of(body.parameters(),
                          [&](const clang::ParmVarDecl *parameter) {
                            return reads(parameter->getType());
                          });
    };
    for (const clang::Decl *declared : record->getDefinition()->decls()) {
      if (const auto *generic =
              llvm::dyn_cast<clang::FunctionTemplateDecl>(declared)) {
        if (generic->getTemplatedDecl()->getOverloadedOperator() ==
                clang::OO_Call &&
            !operatorReads(*generic->getTemplatedDecl()))
          return false;
      } else if (const auto *method =
                     llvm::dyn_cast<clang::CXXMethodDecl>(declared);
                 method != nullptr &&
                 method->getOverloadedOperator() == clang::OO_Call &&
                 !operatorReads(*method)) {
        return false;
      }
    }
    return record->getNumBases() == 0;
  }

  /// Making an object of `made` from an lvalue of type `given` could change
  /// it: a class of the program, in it or in a part of it, has a
  /// constructor (not its copy) that takes one by a reference that is not
  /// `const`, and does not, by its body, only bind it (amendment 119).
  [[nodiscard]] bool madeByChanging(clang::QualType made, clang::QualType given,
                                    unsigned depth) {
    made = made.getNonReferenceType();
    if (made->isPointerType())
      return false;
    const clang::CXXRecordDecl *record = made->getAsCXXRecordDecl();
    if (record == nullptr)
      return false;
    if (record->getDefinition() == nullptr || depth > 8)
      return true;
    record = record->getDefinition();
    if (isLibrary(*record)) {
      const auto *specialization =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      return specialization != nullptr &&
             llvm::any_of(CxxKinds::typeArguments(*specialization),
                          [&](clang::QualType argument) {
                            return madeByChanging(argument, given, depth + 1);
                          });
    }
    const auto takesIt = [&](const clang::CXXConstructorDecl &constructor,
                             bool generic) {
      return llvm::any_of(constructor.parameters(),
                          [&](const clang::ParmVarDecl *parameter) {
                            const clang::QualType type = parameter->getType();
                            if (generic && type->isReferenceType() &&
                                !type->getPointeeType().isConstQualified())
                              return true;
                            return type->isLValueReferenceType() &&
                                   !type->getPointeeType().isConstQualified() &&
                                   CxxKinds::related(given, type);
                          });
    };
    for (const clang::Decl *declared : record->decls()) {
      if (const auto *constructor =
              llvm::dyn_cast<clang::CXXConstructorDecl>(declared)) {
        if (!takesIt(*constructor, false))
          continue;
        const std::optional<MemberFacts> facts = factsOf(*constructor);
        if (!facts.has_value() || facts->runs || facts->changesGiven)
          return true;
      } else if (const auto *generic =
                     llvm::dyn_cast<clang::FunctionTemplateDecl>(declared)) {
        if (const auto *of = llvm::dyn_cast<clang::CXXConstructorDecl>(
                generic->getTemplatedDecl());
            of != nullptr && takesIt(*of, true))
          return true;
      }
    }
    return record->isAggregate() &&
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             return !field->getType()->isReferenceType() &&
                    madeByChanging(field->getType(), given, depth + 1);
           });
  }

  /// A callable whose calls all return a number (or nothing): a comparator, a
  /// predicate. Each instance of a generic lambda is one.
  [[nodiscard]] bool givesNumber(const clang::Expr *callable) {
    const auto number = [](clang::QualType type) {
      return !type.isNull() && (type->isArithmeticType() || type->isVoidType());
    };
    const clang::LambdaExpr *lambda = lambdaOf(callable);
    const clang::FunctionTemplateDecl *generic =
        lambda == nullptr ? nullptr : lambda->getDependentCallOperator();
    if (generic == nullptr)
      return number(resultOf({callable}));
    // (One whose result is not known yet is not called.)
    bool known = false;
    for (const clang::FunctionDecl *instance : generic->specializations()) {
      const clang::QualType type = instance->getReturnType();
      if (type->isUndeducedType())
        continue;
      if (!number(type))
        return false;
      known = true;
    }
    return known;
  }

  /// A comparator or a predicate a function of the standard library asks, and
  /// keeps nothing of: one it takes by value (`std::fill` takes what it copies
  /// by reference).
  [[nodiscard]] bool onlyAsked(const Call &call,
                               const Call::Argument &argument) {
    return call.callee != nullptr && isStandard(*call.callee) &&
           (call.method == nullptr || call.functionObject != nullptr) &&
           argument.parameter != nullptr &&
           !argument.parameter->getType()->isReferenceType() &&
           givesNumber(argument.expression);
  }

  /// Whether an object of `type` may hold a callable of type `held`: its class
  /// is made for it (a view that filters), or hides what it holds.
  [[nodiscard]] bool madeFor(clang::QualType type, clang::QualType held,
                             unsigned depth = 0) {
    type = type.getNonReferenceType();
    if (kinds.erased(type) ||
        clang::ASTContext::hasSameUnqualifiedType(type, held))
      return true;
    if (type->isPointerType())
      return false;
    const auto *made =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type->getAsCXXRecordDecl());
    return depth > 8 || made == nullptr || !isLibrary(*made) ||
           llvm::any_of(
               CxxKinds::typeArguments(*made), [&](clang::QualType each) {
                 return each->isRecordType() && madeFor(each, held, depth + 1);
               });
  }

  /// What an algorithm of `std::ranges` that has a result takes by a
  /// forwarding reference is a range, of which it takes the ends and which it
  /// does not assign; `swap`, which has none, does.
  [[nodiscard]] static bool takesRange(const clang::ParmVarDecl &parameter) {
    const auto *callee =
        llvm::dyn_cast<clang::FunctionDecl>(parameter.getDeclContext());
    return callee != nullptr && isStandard(*callee) && inRanges(*callee) &&
           !callee->getReturnType()->isVoidType() && forwards(parameter);
  }

  /// A parameter through which the callee may assign what it is given:
  /// a reference or pointer to what is not `const`.
  [[nodiscard]] static bool outParameter(const clang::ParmVarDecl *parameter) {
    if (parameter == nullptr || takesRange(*parameter))
      return false;
    const clang::QualType type = parameter->getType();
    return (type->isLValueReferenceType() || type->isPointerType()) &&
           !type->getPointeeType().isConstQualified();
  }

  /// The object `&object` names, or the expression itself.
  [[nodiscard]] static const clang::Expr *
  addressed(const clang::Expr *expression) {
    if (const auto *unary =
            llvm::dyn_cast<clang::UnaryOperator>(strip(expression));
        unary != nullptr && unary->getOpcode() == clang::UO_AddrOf)
      return unary->getSubExpr();
    return expression;
  }

  /// Amendment 102: a `const` member function of the library calls none of its
  /// elements' member functions, which may change what is `mutable` in them:
  /// a container's `begin()` and `size()`, and all of those of a pointer to an
  /// object, and of the base an object finds its own by.
  [[nodiscard]] bool runsNoElement(const Call &call) {
    if (!isLibrary(*call.method))
      return false;
    const clang::QualType type = objectType(call);
    return onlyReaches(call) || CxxKinds::tableIs(type, "apart") ||
           CxxKinds::tableIs(type, "shareable");
  }

  [[nodiscard]] bool changing(const Call &call) {
    return call.method != nullptr && !call.method->isConst() &&
           !call.method->isStatic() &&
           !llvm::isa<clang::CXXConstructorDecl, clang::CXXDestructorDecl>(
               call.method) &&
           !kinds.accessor(*call.method);
  }

  /// RFC 0053, amendment 54: `call`, of a function of the library, makes,
  /// copies, compares and destroys no element, whatever class the elements
  /// have: a step, a comparison or an access of an iterator or a view, or a
  /// member function of a container that is given a number at most and
  /// returns a place in it, or a number (`begin`, `size`, `at`).
  [[nodiscard]] bool onlyReaches(const Call &call) {
    const auto plain = [&](clang::QualType type) {
      type = type.getNonReferenceType();
      return type->isArithmeticType() || kinds.onlySteps(type);
    };
    // (A copy or a conversion of an iterator.)
    if (const auto *made =
            llvm::dyn_cast<clang::CXXConstructorDecl>(call.callee))
      return isLibrary(*made) &&
             llvm::all_of(call.arguments,
                          [&](const Call::Argument &argument) {
                            return plain(argument.expression->getType());
                          }) &&
             kinds.onlySteps(ast.getCanonicalTagType(made->getParent()));
    // (`std::begin(v)`: of an array or a container of the library.)
    const bool reaches = standardFunction(call, "reaches");
    const auto range = [&](clang::QualType type) {
      type = type.getNonReferenceType();
      const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
      return type->isArrayType() || type->isPointerType() ||
             (record != nullptr && isLibrary(*record) &&
              !kinds.callsProgram(*record));
    };
    const bool given =
        llvm::all_of(call.arguments, [&](const Call::Argument &argument) {
          const clang::QualType type = argument.expression->getType();
          return plain(type) || (reaches && range(type));
        });
    if (given && reaches)
      return true;
    if (!given)
      return false;
    if (call.object == nullptr)
      return call.callee->isOverloadedOperator();
    const clang::QualType object = objectType(call);
    if (kinds.onlySteps(object))
      return true;
    const clang::CXXRecordDecl *record = object->getAsCXXRecordDecl();
    const clang::QualType result = call.method->getReturnType();
    return !changing(call) &&
           !llvm::isa<clang::CXXConstructorDecl, clang::CXXDestructorDecl>(
               call.method) &&
           record != nullptr && isLibrary(*record) &&
           !kinds.callsProgram(*record) &&
           (result->isReferenceType() || result->isPointerType() ||
            plain(result));
  }

  /// Amendment 55: a copy or a move the compiler wrote, of a class none of
  /// whose parts is copied, moved or destroyed by a function of the program.
  [[nodiscard]] bool onlyCopies(const clang::FunctionDecl &callee) {
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&callee);
    const auto *made = llvm::dyn_cast<clang::CXXConstructorDecl>(&callee);
    return method != nullptr && !method->isUserProvided() &&
           ((made != nullptr && made->isCopyOrMoveConstructor()) ||
            method->isCopyAssignmentOperator() ||
            method->isMoveAssignmentOperator()) &&
           !kinds.copyRunsProgram(ast.getCanonicalTagType(method->getParent()));
  }

  /// Amendment 61: a call of the library that runs only the copies, the moves
  /// and the destructor of its arguments' class, none of which the program
  /// wrote: `std::swap(p, q)`, `people.push_back(p)`. (Not one of a container
  /// with a comparator or a hash.)
  [[nodiscard]] bool onlyMovesObjects(const Call &call) {
    if (call.arguments.empty())
      return false;
    clang::QualType moved;
    if (standardFunction(call, "swaps")) {
      moved = call.arguments.front().expression->getType();
    } else {
      // (Not `emplace`, a template: any constructor.)
      if (call.object == nullptr || call.method == nullptr ||
          call.method->getPrimaryTemplate() != nullptr ||
          !CxxKinds::memberIs(*call.method, objectType(call), "takes"))
        return false;
      const auto *container =
          llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
              objectType(call)->getAsCXXRecordDecl());
      if (container == nullptr ||
          llvm::any_of(CxxKinds::typeArguments(*container),
                       [](clang::QualType argument) {
                         return CxxKinds::anyCallable(argument);
                       }))
        return false;
      moved = CxxKinds::typeArguments(*container).front();
    }
    moved = moved.getNonReferenceType();
    return !moved->isArrayType() && !kinds.copyRunsProgram(moved) &&
           llvm::all_of(call.arguments, [&](const Call::Argument &argument) {
             const clang::QualType given = argument.expression->getType();
             return clang::ASTContext::hasSameUnqualifiedType(
                        given.getNonReferenceType(), moved) ||
                    kinds.onlySteps(given);
           });
  }

  /// Amendment 61: `parent`, a call or a construction, takes what the owning
  /// pointer (the table's `apart`) that is its argument `given` owns: the
  /// pointer is empty afterwards. By a move of the pointer, as an element, or
  /// as a parameter that the callee hands on first of all.
  [[nodiscard]] bool takes(const clang::Expr &parent, const clang::Expr &given,
                           unsigned depth = 0) {
    if (depth > 8 ||
        !llvm::isa<clang::CallExpr, clang::CXXConstructExpr>(parent))
      return false;
    const Call call = describe(parent);
    const auto *found =
        llvm::find_if(call.arguments, [&](const Call::Argument &argument) {
          return takenFrom(argument.expression) == &given;
        });
    if (found == call.arguments.end() || found->parameter == nullptr ||
        call.callee == nullptr)
      return false;
    const auto owner = [](clang::QualType type) {
      return CxxKinds::tableIs(type.getNonReferenceType(), "apart");
    };
    if (!isLibrary(*call.callee))
      return owner(found->parameter->getType()) &&
             !found->parameter->getType()->isReferenceType() &&
             handsOn(*call.callee, found->parameter->getFunctionScopeIndex(),
                     depth + 1);
    if (llvm::isa<clang::CXXConstructExpr>(parent))
      return owner(parent.getType()) && call.arguments.size() == 1;
    if (call.object == nullptr || call.method == nullptr)
      return false;
    if (call.method->getOverloadedOperator() == clang::OO_Equal)
      return owner(objectType(call));
    const auto *container =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            objectType(call)->getAsCXXRecordDecl());
    return container != nullptr && call.arguments.size() == 1 &&
           CxxKinds::memberIs(*call.method, objectType(call), "takes") &&
           owner(CxxKinds::typeArguments(*container).front());
  }

  /// The pointer that the object `expression` makes takes from: through the
  /// conversions of one owning pointer to another.
  [[nodiscard]] static const clang::Expr *
  takenFrom(const clang::Expr *expression) {
    while (true) {
      expression = strip(expression);
      if (const auto *temporary =
              llvm::dyn_cast_or_null<clang::MaterializeTemporaryExpr>(
                  expression))
        expression = temporary->getSubExpr();
      else if (const auto *cast =
                   llvm::dyn_cast_or_null<clang::ImplicitCastExpr>(expression))
        expression = cast->getSubExpr();
      else
        return expression;
    }
  }

  /// Every call of `callee`, whose body the unit has and checks, gives what
  /// its parameter `index` owns away, before it can return.
  [[nodiscard]] bool handsOn(const clang::FunctionDecl &callee, unsigned index,
                             unsigned depth) {
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&callee);
    const clang::FunctionDecl *definition = nullptr;
    const auto *written =
        llvm::dyn_cast_or_null<clang::CompoundStmt>(callee.getBody(definition));
    if (written == nullptr || !kinds.checked || !kinds.checked(*definition) ||
        definition->isDependentContext() ||
        (method != nullptr && method->isVirtual() &&
         !method->hasAttr<clang::FinalAttr>() &&
         !method->getParent()->hasAttr<clang::FinalAttr>()))
      return false;
    if (const std::optional<MemberFacts> facts = factsOf(callee);
        !facts.has_value() || facts->runs)
      return false;
    const clang::ParmVarDecl *parameter = definition->getParamDecl(index);
    // (`std::move(parameter)`, or an owning pointer made from it.)
    const auto moves = [&](const clang::Expr *given) {
      given = takenFrom(given);
      if (const auto *made =
              llvm::dyn_cast_or_null<clang::CXXConstructExpr>(given);
          made != nullptr && made->getNumArgs() == 1 &&
          CxxKinds::tableIs(made->getType(), "apart"))
        given = takenFrom(made->getArg(0));
      const auto *move = llvm::dyn_cast_or_null<clang::CallExpr>(given);
      if (move == nullptr || !move->isCallToStdMove())
        return false;
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
          move->getArg(0)->IgnoreParenImpCasts());
      return named != nullptr && named->getDecl() == parameter;
    };
    if (const auto *constructor =
            llvm::dyn_cast<clang::CXXConstructorDecl>(definition))
      for (const clang::CXXCtorInitializer *initializer : constructor->inits())
        if (const auto *made = llvm::dyn_cast_or_null<clang::CXXConstructExpr>(
                takenFrom(initializer->getInit()));
            made != nullptr && made->getNumArgs() == 1 &&
            CxxKinds::tableIs(made->getType(), "apart") &&
            moves(made->getArg(0)))
          return true;
    for (const clang::Stmt *statement : written->body()) {
      const auto *expression = llvm::dyn_cast<clang::Expr>(statement);
      expression = expression == nullptr ? nullptr : strip(expression);
      if (llvm::isa_and_nonnull<clang::CallExpr>(expression)) {
        const Call call = describe(*expression);
        for (const Call::Argument &argument : call.arguments)
          if (moves(argument.expression))
            return takes(*expression, *takenFrom(argument.expression), depth);
      }
      if (leavesEarly(*statement) && !leavesWhenNull(*statement, *parameter))
        return false;
    }
    return false;
  }

  /// `if (!p) return;`: the function leaves only where `parameter` owns
  /// nothing.
  [[nodiscard]] static bool
  leavesWhenNull(const clang::Stmt &statement,
                 const clang::ParmVarDecl &parameter) {
    const auto *test = llvm::dyn_cast<clang::IfStmt>(&statement);
    if (test == nullptr || test->getInit() != nullptr ||
        test->getConditionVariable() != nullptr ||
        (test->getElse() != nullptr && leavesEarly(*test->getElse())))
      return false;
    const auto names = [&](const clang::Expr *expression) {
      expression = strip(expression)->IgnoreParenImpCasts();
      if (const auto *asked =
              llvm::dyn_cast<clang::CXXMemberCallExpr>(expression);
          asked != nullptr && llvm::isa_and_nonnull<clang::CXXConversionDecl>(
                                  asked->getMethodDecl()))
        expression = asked->getImplicitObjectArgument()->IgnoreParenImpCasts();
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(expression);
      return named != nullptr && named->getDecl() == &parameter;
    };
    const clang::Expr *condition =
        strip(test->getCond())->IgnoreParenImpCasts();
    if (const auto *no = llvm::dyn_cast<clang::UnaryOperator>(condition))
      return no->getOpcode() == clang::UO_LNot && names(no->getSubExpr());
    if (const auto *rewritten =
            llvm::dyn_cast<clang::CXXRewrittenBinaryOperator>(condition))
      condition = rewritten->getSemanticForm()->IgnoreParenImpCasts();
    const auto *equal = llvm::dyn_cast<clang::CXXOperatorCallExpr>(condition);
    const auto null = [](const clang::Expr *expression) {
      return expression->IgnoreParenImpCasts()->getType()->isNullPtrType();
    };
    return equal != nullptr && equal->getOperator() == clang::OO_EqualEqual &&
           ((names(equal->getArg(0)) && null(equal->getArg(1))) ||
            (null(equal->getArg(0)) && names(equal->getArg(1))));
  }

  /// `statement` may end the function it is in, or handle an exception.
  [[nodiscard]] static bool leavesEarly(const clang::Stmt &statement) {
    if (llvm::isa<clang::LambdaExpr>(statement))
      return false;
    return llvm::isa<clang::ReturnStmt, clang::GotoStmt, clang::LabelStmt,
                     clang::CXXTryStmt, clang::CoroutineSuspendExpr,
                     clang::CoreturnStmt>(statement) ||
           llvm::any_of(statement.children(), [](const clang::Stmt *child) {
             return child != nullptr && leavesEarly(*child);
           });
  }

  /// Amendment 61: the temporary owning pointer `bound` is empty when it is
  /// destroyed: what it is an argument of took what it owned (and no `try`
  /// around it lets the function go on if that was left undone).
  [[nodiscard]] bool emptied(const clang::CXXBindTemporaryExpr &bound) {
    if (!CxxKinds::tableIs(bound.getType(), "apart"))
      return false;
    const clang::Stmt *up = parents.getParent(&bound);
    while (llvm::isa_and_nonnull<clang::ParenExpr, clang::ImplicitCastExpr,
                                 clang::MaterializeTemporaryExpr>(up))
      up = parents.getParent(up);
    const auto *parent = llvm::dyn_cast_or_null<clang::Expr>(up);
    if (parent == nullptr || !takes(*parent, *takenFrom(&bound)))
      return false;
    for (; up != nullptr; up = parents.getParent(up))
      if (llvm::isa<clang::CXXTryStmt>(up))
        return false;
    return true;
  }

  /// `std::begin(range)` of a class of the program calls its `begin()`.
  [[nodiscard]] static bool rangeOfProgram(const Call &call) {
    return standardFunction(call, "reaches") &&
           llvm::any_of(call.arguments, [](const Call::Argument &argument) {
             const clang::CXXRecordDecl *record = argument.expression->getType()
                                                      .getNonReferenceType()
                                                      ->getAsCXXRecordDecl();
             return record != nullptr && !isLibrary(*record);
           });
  }

  [[nodiscard]] static clang::QualType objectType(const Call &call) {
    const clang::QualType type = call.object->getType();
    return type->isPointerType() ? type->getPointeeType() : type;
  }

  /// The class of a call's object as it is written, not the base of it that
  /// declares the member function (libstdc++'s `std::shared_ptr`).
  [[nodiscard]] static clang::QualType pointerType(const Call &call) {
    const clang::QualType type = call.object->IgnoreParenImpCasts()->getType();
    return type->isPointerType() ? type->getPointeeType() : type;
  }

  /// What the object a member function is called on holds; of one a smart
  /// pointer owns, what the pointer does.
  [[nodiscard]] Value sharedBy(const Flow &flow, const Call &call) {
    if (!call.object->getType()->isPointerType())
      return points(flow, call.object);
    const auto *arrow = llvm::dyn_cast<clang::CXXOperatorCallExpr>(
        call.object->IgnoreParenImpCasts());
    return viewOf(flow,
                  arrow != nullptr && arrow->getOperator() == clang::OO_Arrow
                      ? object(flow, arrow->getArg(0))
                      : objectOf(flow, call));
  }

  [[nodiscard]] Value objectOf(const Flow &flow, const Call &call) {
    return call.object->getType()->isPointerType() ? pointee(flow, call.object)
                                                   : object(flow, call.object);
  }

  /// A local view or erased object named directly.
  [[nodiscard]] const clang::VarDecl *viewLocal(const clang::Expr *expression) {
    const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(
        expression == nullptr ? nullptr : expression->IgnoreParenImpCasts());
    const clang::VarDecl *variable =
        named == nullptr ? nullptr : variableOf(*named);
    if (variable == nullptr || !variable->hasLocalStorage() ||
        CxxKinds::pointerLike(typeOf(*variable)) ||
        !kinds.tracked(typeOf(*variable)))
      return nullptr;
    return variable->getCanonicalDecl();
  }

  /// The local a member (of a member…) belongs to.
  [[nodiscard]] const clang::VarDecl *
  memberOfLocal(const clang::Expr *expression) const {
    expression = expression->IgnoreParenImpCasts();
    bool member = false;
    while (const auto *access = llvm::dyn_cast<clang::MemberExpr>(expression)) {
      if (access->isArrow() ||
          !llvm::isa<clang::FieldDecl>(access->getMemberDecl()))
        return nullptr;
      expression = access->getBase()->IgnoreParenImpCasts();
      member = true;
    }
    return member ? ownObject(expression) : nullptr;
  }

  /// A local object of the function, named directly.
  [[nodiscard]] const clang::VarDecl *
  ownObject(const clang::Expr *expression) const {
    const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(
        expression == nullptr ? nullptr : expression->IgnoreParenImpCasts());
    const clang::VarDecl *variable =
        named == nullptr ? nullptr : variableOf(*named);
    return variable != nullptr && ownLocal(*variable) &&
                   !llvm::isa<clang::ParmVarDecl>(variable) &&
                   typeOf(*variable)->isRecordType()
               ? variable->getCanonicalDecl()
               : nullptr;
  }

  /// Amendment 123: the local that owns what `expression` names, or points
  /// to: by a member, an element of a container, or what a
  /// `std::unique_ptr` points to (`parser->add(&x)`), and no pointer.
  [[nodiscard]] const clang::VarDecl *ownedBy(const clang::Expr *expression) {
    for (unsigned depth = 0; expression != nullptr && depth < 8; ++depth) {
      expression = expression->IgnoreParenImpCasts();
      if (const clang::VarDecl *own = ownObject(expression))
        return own;
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(expression)) {
        if (CxxKinds::pointerLike(member->getMemberDecl()->getType()))
          return nullptr;
        expression = member->getBase();
        continue;
      }
      if (!llvm::isa<clang::CXXMemberCallExpr, clang::CXXOperatorCallExpr>(
              expression))
        return nullptr;
      const Call call = describe(*expression);
      const clang::QualType result = call.method == nullptr
                                         ? clang::QualType()
                                         : call.method->getReturnType();
      // (An element that is a pointer, `parsers[0]->add(&x)`, owns nothing.)
      if (call.object == nullptr || call.method == nullptr ||
          !CxxKinds::libraryOwner(call.method->getParent()) ||
          CxxKinds::shared(call.method->getParent()) ||
          !CxxKinds::pointerLike(result) ||
          (result->isReferenceType() &&
           result->getPointeeType()->isPointerType()) ||
          (!call.method->isConst() && !kinds.accessor(*call.method) &&
           call.method->getOverloadedOperator() != clang::OO_Subscript))
        return nullptr;
      expression = call.object;
    }
    return nullptr;
  }

  /// A library container's own position (an iterator: what a member of it
  /// that takes nothing, `begin()`, returns by value). A member given one
  /// is told where in the container to work; it keeps no copy of it.
  [[nodiscard]] static bool positionOf(const clang::CXXRecordDecl *container,
                                       clang::QualType type) {
    if (container != nullptr)
      container = container->getDefinition();
    if (container == nullptr || !isStandard(*container) ||
        type->getAsCXXRecordDecl() == nullptr)
      return false;
    if (llvm::any_of(container->methods(),
                     [&](const clang::CXXMethodDecl *method) {
                       return method->getNumParams() == 0 &&
                              method->getReturnType()->isRecordType() &&
                              clang::ASTContext::hasSameUnqualifiedType(
                                  method->getReturnType(), type);
                     }))
      return true;
    return llvm::any_of(
        container->bases(), [&](const clang::CXXBaseSpecifier &base) {
          return positionOf(base.getType()->getAsCXXRecordDecl(), type);
        });
  }

  /// Amendment 118: whether the parameter that `argument` is for is a
  /// reference or a pointer to `const`, to an object that refers to no other:
  /// what the callee keeps of it, or makes, does not write it either.
  [[nodiscard]] bool givenConst(const Call::Argument &argument) {
    if (argument.parameter == nullptr)
      return false;
    const clang::QualType type = argument.parameter->getType();
    if (!type->isReferenceType() && !type->isPointerType())
      return false;
    const clang::QualType given = type->getPointeeType();
    return given.isConstQualified() && !given->isPointerType() &&
           !given->isVoidType() && !kinds.tracked(given) &&
           !kinds.mutableOwners(given);
  }

  /// RFC 0053, amendment 139: a `std::function` given by reference to a
  /// function of the program that does not say it keeps it, and called on an
  /// object that keeps no callable: it gives out nothing of what it captured
  /// but by its calls, which return a number.
  [[nodiscard]] bool onlyRuns(const Call::Argument &argument,
                              const Call &into) {
    const clang::ParmVarDecl *parameter = argument.parameter;
    if (into.object == nullptr || into.callee == nullptr ||
        parameter == nullptr || isLibrary(*into.callee) ||
        !parameter->getType()->isReferenceType() || keeps(parameter) ||
        parameter->hasAttr<clang::LifetimeBoundAttr>() ||
        kinds.holdsErased(objectType(into)) || kinds.erased(objectType(into)) ||
        onlyPolymorphic(objectType(into)))
      return false;
    const clang::QualType given = parameter->getType().getNonReferenceType();
    const auto *callable =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            given->getAsCXXRecordDecl());
    if (callable == nullptr || !isLibrary(*callable) || !kinds.erased(given))
      return false;
    const llvm::SmallVector<clang::QualType, 4> arguments =
        CxxKinds::typeArguments(*callable);
    const auto *signature =
        arguments.empty()
            ? nullptr
            : arguments.front()->getAs<clang::FunctionProtoType>();
    return signature != nullptr &&
           !CxxKinds::pointerLike(signature->getReturnType()) &&
           !kinds.tracked(signature->getReturnType()) &&
           llvm::none_of(signature->param_types(), [&](clang::QualType type) {
             return CxxKinds::pointerLike(type) &&
                    !type->getPointeeType().isConstQualified() &&
                    (type->isPointerType() ||
                     kinds.tracked(type->getPointeeType()));
           });
  }

  /// What a view takes from an argument it may store (§7, widened).
  [[nodiscard]] Value stored(const Flow &flow, const Call::Argument &argument,
                             const Call *into = nullptr) {
    if (into != nullptr && onlyRuns(argument, *into))
      return {};
    Value value = storedBy(flow, argument, into);
    // RFC 0068 amendment 3: what the object of a call keeps of an object of an
    // aliased class that is not given to be kept is a reference to it: a member
    // function that kept a view of a part of it would be an error itself.
    if (into != nullptr && into->object != nullptr &&
        argument.parameter != nullptr &&
        (into->callee == nullptr || !isLibrary(*into->callee)) &&
        CxxKinds::pointerLike(argument.parameter->getType()) &&
        !argument.parameter->getType()->isRValueReferenceType() &&
        !argument.parameter->hasAttr<clang::LifetimeBoundAttr>() &&
        !keeps(argument.parameter) &&
        kinds.refersToAliased(argument.parameter->getType())) {
      llvm::erase_if(value.loans, [&](const Loan &loan) {
        return loan.depth > 0 || !localRoot(loan.root);
      });
      for (Loan &loan : value.loans)
        loan.deeper = false;
      value.reference = {};
    }
    if (onlyReads(argument.expression->getType()) || givenConst(argument))
      for (Loan &loan : value.loans)
        loan.reads = true;
    // Amendment 98: `readers.emplace_back(table)`.
    if (const clang::QualType given = argument.expression->getType();
        into != nullptr && into->object != nullptr && into->callee != nullptr &&
        isLibrary(*into->callee) && argument.parameter != nullptr &&
        argument.parameter->getType()->isReferenceType() &&
        !given->isPointerType() && !kinds.tracked(given) &&
        kinds.runsProgram(objectType(*into)))
      hideWhere(value, objectType(*into), /*unknown=*/false);
    if (copiesElements(argument.expression->getType(), into))
      return viewOf(flow, value);
    if (into != nullptr && into->object != nullptr && into->callee != nullptr &&
        isLibrary(*into->callee) && !kinds.pureView(objectType(*into)))
      ofElements(value, argument.expression->getType(), objectType(*into));
    if (into == nullptr || into->object == nullptr || value.loans.empty() ||
        !positionOf(objectType(*into)->getAsCXXRecordDecl(),
                    argument.expression->getType().getNonReferenceType()))
      return value;
    // (An iterator into another container copies its elements.)
    const Value container = objectOf(flow, *into);
    dropInside(value, container);
    return value;
  }

  /// Amendment 114: `into`, a member of a library container of views, copies
  /// the views that an iterator of type `given` points at, which point where
  /// they did: `wanted.insert(wanted.end(), args.begin(), args.end())`. (Two
  /// of one type are a range; a `std::unique_ptr` is given one pointer.)
  [[nodiscard]] bool copiesElements(clang::QualType given, const Call *into) {
    given = given.getNonReferenceType();
    if (into == nullptr || into->callee == nullptr ||
        !isLibrary(*into->callee) ||
        !(given->isPointerType() || iterator(given).has_value()))
      return false;
    const clang::CXXRecordDecl *filled = nullptr;
    if (into->object != nullptr)
      filled = objectType(*into)->getAsCXXRecordDecl();
    else if (const auto *made =
                 llvm::dyn_cast<clang::CXXConstructorDecl>(into->callee))
      filled = made->getParent();
    const auto *container =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(filled);
    const clang::QualType element = steppedOver(given);
    const auto range = [&](const Call::Argument &each) {
      return clang::ASTContext::hasSameUnqualifiedType(
          each.expression->getType().getNonReferenceType(), given);
    };
    return container != nullptr && !element.isNull() &&
           container->hasDefinition() &&
           !container->getDefinition()->hasTrivialDestructor() &&
           !CxxKinds::pointerClass(ast.getCanonicalTagType(container)) &&
           llvm::count_if(into->arguments, range) >= 2 &&
           (element->isPointerType() || kinds.pureView(element)) &&
           !element->isFunctionPointerType() && !kinds.erased(element) &&
           !CxxKinds::typeArguments(*container).empty() &&
           clang::ASTContext::hasSameUnqualifiedType(
               CxxKinds::typeArguments(*container).front(), element);
  }

  /// Without the loans of `value` that point into `container` itself.
  static void dropInside(Value &value, const Value &container) {
    llvm::erase_if(value.loans, [&](const Loan &loan) {
      return llvm::any_of(container.loans, [&](const Loan &own) {
        return loan.root.same(own.root) && loan.depth > own.depth;
      });
    });
  }

  /// Whether the element a library container's member makes from what it is
  /// given can keep a borrow of `argument`.
  [[nodiscard]] bool keptElement(const Call &into,
                                 const Call::Argument &argument) {
    const clang::CXXRecordDecl *container =
        objectType(into)->getAsCXXRecordDecl();
    if (container == nullptr || container->getDefinition() == nullptr)
      return true;
    unsigned index = 0;
    unsigned count = 0;
    for (const Call::Argument &each : into.arguments) {
      if (positionOf(container,
                     each.expression->getType().getNonReferenceType()))
        continue;
      if (each.expression == argument.expression)
        index = count;
      ++count;
    }
    return kinds.elementKeeps(*container->getDefinition(),
                              argument.expression->getType(), index, count);
  }

  /// What an object a member function of the program is called on takes from
  /// a view the function is lent (`token = Token{text, 1}`, whose implicit
  /// assignment takes a reference): not its address, but a copy, which points
  /// where the view does.
  [[nodiscard]] Value copiedView(const Flow &flow,
                                 const clang::Expr *expression,
                                 const Call &into) {
    const bool pointer = expression->getType()->isPointerType();
    const clang::QualType view = pointer
                                     ? expression->getType()->getPointeeType()
                                     : expression->getType();
    // (The assignment the compiler writes of a class copies its members.)
    if (into.object != nullptr && !pointer && onlyPolymorphic(view) &&
        into.method != nullptr && !into.method->isUserProvided() &&
        into.method->getOverloadedOperator() == clang::OO_Equal)
      return points(flow, expression);
    // Amendment 126: `scene.add(node)`, by reference: a copy of it.
    if (into.object != nullptr && onlyPolymorphic(objectType(into)) &&
        (onlyPolymorphic(view) || leadsToHolders(expression->getType())))
      return heldFrom(flow, expression);
    if (into.object == nullptr || view->isPointerType() ||
        !kinds.tracked(view) || onlyPolymorphic(view) ||
        !kinds.tracked(objectType(into)) ||
        !kinds.mayBorrowThrough(objectType(into)->getAsCXXRecordDecl(), view))
      return {};
    // (No function but a lambda's own names what it captured: of one that the
    // object cannot hold, the function has what its calls give.)
    const clang::CXXRecordDecl *closure = view->getAsCXXRecordDecl();
    if (!pointer && closure->isLambda() &&
        !mayHold(objectType(into), *closure) && givesNumber(expression) &&
        !closure->isGenericLambda() &&
        llvm::none_of(closure->getLambdaCallOperator()->parameters(),
                      [](const clang::ParmVarDecl *each) {
                        return CxxKinds::pointerLike(each->getType());
                      }))
      return {};
    return pointer ? viewOf(flow, pointee(flow, expression))
                   : points(flow, expression);
  }

  [[nodiscard]] Value storedBy(const Flow &flow, const Call::Argument &argument,
                               const Call *into) {
    const clang::Expr *expression = argument.expression;
    const clang::QualType given = expression->getType();
    if (given->isNullPtrType())
      return {};
    // RFC 0048 §4: a function of the program keeps the address a pointer or
    // reference parameter is given only if the parameter says
    // WEAVEC_ESCAPES (or its class is aliased), which a safe one is
    // checked for and one that is not is trusted with (X-A1).
    if (into != nullptr && into->callee != nullptr &&
        !isLibrary(*into->callee) && argument.parameter != nullptr &&
        CxxKinds::pointerLike(argument.parameter->getType()) &&
        !hasAnnotation(annotationsOf(argument.parameter->getType(), ast),
                       EscapesAnnotation) &&
        !sends(argument.parameter))
      return copiedView(flow, expression, *into);
    if (given->isPointerType())
      return given->isFunctionPointerType() ? Value{}
                                            : pointee(flow, expression);
    // RFC 0053 §5: a container given a list made from braces copies its
    // elements, and keeps no view of the array the braces made.
    if (into != nullptr && into->object != nullptr && into->method != nullptr &&
        isLibrary(*into->method) && !CxxKinds::pointerClass(objectType(*into)))
      if (const auto *list = llvm::dyn_cast<clang::CXXStdInitializerListExpr>(
              strip(expression)))
        return points(flow, list->getSubExpr());
    Value value;
    // Amendment 126: `scene.add(nodes)`, a span of them, and `v.assign(first,
    // last)`. (An element of `v.emplace_back(text)`, made from a view that its
    // class has no place for, holds nothing of it.)
    if (into != nullptr && into->object != nullptr && into->callee != nullptr &&
        onlyPolymorphic(objectType(*into))) {
      if (leadsToHolders(given))
        return heldFrom(flow, expression);
      if (isLibrary(*into->callee) && kinds.pureView(given) &&
          !CxxKinds::anyCallable(given) && !leadsToObjects(given) &&
          !kinds.mayBorrowThrough(objectType(*into)->getAsCXXRecordDecl(),
                                  given))
        return {};
    }
    if (kinds.tracked(given))
      value = points(flow, expression);
    // An owner passed by reference is lent for the call: a callee that is
    // not a constructor does not keep a view of it (checked in the callee).
    // A library container makes its elements from what it is passed
    // (`emplace_back`), and they keep what their class could: an object they
    // name, or what it holds.
    if (into != nullptr && into->object != nullptr && into->method != nullptr &&
        isLibrary(*into->method) && expression->isGLValue() &&
        given->isRecordType() && kinds.view(objectType(*into)) &&
        !(into->method->isCopyAssignmentOperator() ||
          into->method->isMoveAssignmentOperator()) &&
        keptElement(*into, argument)) {
      const Value named = object(flow, expression);
      const auto *container =
          llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
              objectType(*into)->getAsCXXRecordDecl());
      const bool whole =
          container != nullptr &&
          llvm::any_of(CxxKinds::typeArguments(*container),
                       [&](clang::QualType element) {
                         return kinds.pointsAt(element->getAsCXXRecordDecl(),
                                               given);
                       });
      if (whole)
        value.add(named);
      else if (!kinds.pureView(given))
        value.add(named.inside());
    }
    return value;
  }

  /// What an out parameter `into` may take from another argument: what a
  /// view takes, and RFC 0053 §5: what a reference parameter that says
  /// WEAVEC_ESCAPES refers to, or a part of it when the local's type could
  /// point into it (a `std::optional` of a reference wrapper to a string
  /// of a variant).
  [[nodiscard]] Value outStored(const Flow &flow, bool assigns,
                                const Call::Argument &argument,
                                clang::QualType into, const Value &target) {
    const clang::Expr *expression = argument.expression;
    if (expression->getType()->isNullPtrType())
      return {};
    // Amendment 116: what an aliased class, or one that others are derived
    // from, keeps of a pointer, the function says (WEAVEC_ESCAPES), and it is
    // a reference (RFC 0058): only a view in it can be a borrow.
    if (argument.parameter != nullptr && !isLibrary(*argument.parameter) &&
        expression->getType()->isPointerType() && !keeps(argument.parameter) &&
        !sends(argument.parameter) && !kinds.view(into) &&
        CxxKinds::aliased(into->getAsCXXRecordDecl())) {
      const clang::QualType to = expression->getType()->getPointeeType();
      return to->isPointerType() || !kinds.tracked(to) || onlyPolymorphic(to)
                 ? Value{}
                 : viewOf(flow, pointee(flow, expression));
    }
    // Amendment 126: a copy of what the span leads to, not a borrow of it.
    if (argument.parameter != nullptr && !isLibrary(*argument.parameter) &&
        onlyPolymorphic(into)) {
      if (leadsToHolders(expression->getType()))
        return heldFrom(flow, expression);
      // (A view that it keeps in one, the function says.)
      if (kinds.pureView(argument.parameter->getType()) &&
          !leadsToObjects(argument.parameter->getType()) &&
          !keeps(argument.parameter))
        return {};
    }
    Value value = stored(flow, argument);
    if (argument.parameter != nullptr && isLibrary(*argument.parameter))
      ofElements(value, expression->getType(), into);
    // (`w.splice(w.begin(), w)`: a place in `into`, not a borrow it keeps.)
    if (positionOf(into->getAsCXXRecordDecl(),
                   expression->getType().getNonReferenceType()))
      dropInside(value, target);
    // (`std::exchange(view, text)` assigns what it is given; what erases its
    // contents, `std::exchange(run_, nullptr)`, copies it.)
    if (assigns && (!kinds.erased(into) || kinds.view(into)) &&
        argument.parameter != nullptr &&
        argument.parameter->getType()->isReferenceType() &&
        expression->isGLValue() && !kinds.tracked(expression->getType()) &&
        couldName(into, expression->getType()))
      value.add(object(flow, expression).inside());
    if (argument.parameter == nullptr ||
        !argument.parameter->getType()->isReferenceType() ||
        !expression->isGLValue() || kinds.tracked(expression->getType()) ||
        !hasAnnotation(annotationsOf(argument.parameter->getType(), ast),
                       EscapesAnnotation))
      return value;
    const Value given = object(flow, expression);
    value.add(given);
    const clang::CXXRecordDecl *record = into->getAsCXXRecordDecl();
    if (record == nullptr || !kinds.pointsAt(record, expression->getType()))
      value.add(given.inside());
    return value;
  }

  /// Whether a lambda captured something that can hold a borrow.
  /// A lambda is called with itself: `walk(walk, root)`. (What its body does
  /// with a view it is given is what the call does.)
  [[nodiscard]] static bool givesItself(const Call &call,
                                        const Call::Argument &argument) {
    const clang::QualType type = argument.expression->getType();
    if (call.object == nullptr || !type->isRecordType() ||
        !CxxKinds::anyLambda(type))
      return false;
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
        argument.expression->IgnoreParenImpCasts());
    const clang::VarDecl *variable =
        named == nullptr ? nullptr : variableOf(*named);
    return variable != nullptr && isNamed(call.object, *variable);
  }

  [[nodiscard]] bool capturesView(const clang::CXXRecordDecl &closure) {
    return llvm::any_of(
        closure.captures(), [&](const clang::LambdaCapture &capture) {
          if (!capture.capturesVariable())
            return true;
          const clang::QualType type = capture.getCapturedVar()->getType();
          return kinds.tracked(type.getNonReferenceType());
        });
  }

  /// A parameter written `T &&` in the template its function is made from.
  [[nodiscard]] static bool forwards(const clang::ParmVarDecl &parameter) {
    const auto *callee =
        llvm::dyn_cast<clang::FunctionDecl>(parameter.getDeclContext());
    const clang::FunctionDecl *pattern =
        callee == nullptr ? nullptr : callee->getTemplateInstantiationPattern();
    if (pattern == nullptr || pattern->getNumParams() == 0)
      return false;
    // (The last stands for the rest of a pack.)
    const clang::ParmVarDecl *written = pattern->getParamDecl(std::min(
        parameter.getFunctionScopeIndex(), pattern->getNumParams() - 1));
    clang::QualType type = written->getType();
    if (const auto *pack = type->getAs<clang::PackExpansionType>())
      type = pack->getPattern();
    return type->isRValueReferenceType();
  }

  /// Amendment 68: `argument` is what `std::invoke` calls a member function on
  /// through a pointer to it (`runsMember` reads that), or gives it for a
  /// parameter by which it assigns nothing.
  [[nodiscard]] static bool byMember(const Call &call,
                                     const Call::Argument &argument) {
    if (call.callee == nullptr || !isLibrary(*call.callee))
      return false;
    const clang::FunctionProtoType *called = nullptr;
    std::size_t next = 0;
    for (const Call::Argument &each : call.arguments) {
      if (called == nullptr) {
        if (&each == &argument)
          return false;
        if (const auto *member =
                each.expression->getType()->getAs<clang::MemberPointerType>())
          called = member->getPointeeType()->getAs<clang::FunctionProtoType>();
        continue;
      }
      if (&each == &argument) {
        if (next == 0)
          return true;
        if (next > called->getNumParams())
          return false;
        const clang::QualType type =
            called->getParamType(static_cast<unsigned>(next - 1));
        return !type->isPointerType() &&
               (!type->isLValueReferenceType() ||
                type->getPointeeType().isConstQualified());
      }
      ++next;
    }
    return false;
  }

  /// Amendment 126: what the polymorphic objects hold that a call of
  /// `callable`, a lambda that this function wrote, returns: read from its
  /// body. (What it is given, it has from the other arguments of the call.)
  /// None if its body is not known.
  [[nodiscard]] std::optional<Value> returnedBy(const Flow &flow,
                                                const clang::Expr *callable) {
    const clang::LambdaExpr *lambda = lambdaOf(callable);
    if (lambda == nullptr || lambda == writtenAs)
      return std::nullopt;
    const std::optional<Value> &inside = returnsInside(*lambda);
    if (!inside.has_value())
      return std::nullopt;
    Value value;
    const auto *init = lambda->capture_init_begin();
    for (const clang::LambdaCapture &capture : lambda->captures()) {
      const clang::Expr *given = *init++;
      if (!capture.capturesVariable() || given == nullptr)
        continue;
      const clang::ValueDecl *variable = capture.getCapturedVar();
      const clang::QualType type = variable->getType();
      for (const Loan &loan : inside->loans) {
        if (loan.root.variable() == nullptr ||
            loan.root.variable()->getCanonicalDecl() !=
                variable->getCanonicalDecl())
          continue;
        if (loan.root.beyond)
          value.add(points(flow, given));
        else if (capture.getCaptureKind() == clang::LCK_ByCopy)
          value.add(object(flow, callable));
        else if (type->isReferenceType())
          value.add(loan.depth == 0 ? object(flow, given)
                                    : object(flow, given).inside());
        else
          value.add(loan);
      }
      // (A copy of what it captured.)
      if (onlyPolymorphic(type.getNonReferenceType()))
        value.add(given->isGLValue() ? known(flow, given)
                                     : points(flow, given));
    }
    for (const Loan &loan : inside->loans)
      if (loan.root.kind == RootKind::This)
        value.add(loan);
    return value;
  }
  /// Amendment 129: what the function that `call` calls returns a borrow of,
  /// by the names of its body, if the unit has it.
  [[nodiscard]] std::optional<Value> resultOf(const Call &call) {
    if (call.callee == nullptr || isLibrary(*call.callee) ||
        llvm::isa<clang::CXXConstructorDecl>(call.callee))
      return std::nullopt;
    if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(call.callee);
        method != nullptr && method->getParent()->isLambda()) {
      const clang::LambdaExpr *lambda =
          call.object == nullptr ? nullptr : lambdaOf(call.object);
      return lambda == nullptr || lambda == writtenAs ? std::nullopt
                                                      : returnsInside(*lambda);
    }
    if (!showsBody(*call.callee))
      return std::nullopt;
    const std::optional<MemberFacts> facts = factsOf(*call.callee);
    return facts.has_value() ? std::optional(facts->result) : std::nullopt;
  }

  /// Another function may run in the place of `callee`.
  [[nodiscard]] static bool overridden(const clang::FunctionDecl &callee) {
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&callee);
    return method != nullptr && method->isVirtual() &&
           !method->hasAttr<clang::FinalAttr>() &&
           !method->getParent()->hasAttr<clang::FinalAttr>();
  }

  /// Every file that calls `callee` has its body.
  [[nodiscard]] static bool showsBody(const clang::FunctionDecl &callee) {
    if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&callee);
        method != nullptr && method->getParent()->isLambda())
      return true;
    return !overridden(callee) && callee.hasBody() &&
           (callee.isInlined() || callee.isTemplateInstantiation() ||
            !callee.isExternallyVisible());
  }

  /// Whether a loan of `result`, by the names of the body of the function that
  /// `call` calls, is of the parameter that `argument` is for.
  [[nodiscard]] static bool comesFrom(const Value &result, const Call &call,
                                      const Call::Argument &argument) {
    return llvm::any_of(result.loans, [&](const Loan &loan) {
      const auto *parameter =
          llvm::dyn_cast_or_null<clang::ParmVarDecl>(loan.root.variable());
      if (parameter == nullptr ||
          parameter->getFunctionScopeIndex() !=
              argument.parameter->getFunctionScopeIndex())
        return false;
      const auto *of =
          llvm::dyn_cast<clang::FunctionDecl>(parameter->getDeclContext());
      if (of == nullptr ||
          of->getCanonicalDecl() == call.callee->getCanonicalDecl())
        return true;
      // (Another instance of a generic lambda.)
      const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(of);
      const auto *called = llvm::dyn_cast<clang::CXXMethodDecl>(call.callee);
      return method != nullptr && called != nullptr &&
             declaresSameEntity(method->getParent(), called->getParent()) &&
             called->getParent()->isLambda();
    });
  }

  /// The same, by the names of the body; nothing if it is not known.
  [[nodiscard]] const std::optional<Value> &
  returnsInside(const clang::LambdaExpr &lambda) {
    if (kinds.callees == nullptr)
      kinds.callees = std::make_shared<CalleeFacts>();
    CalleeFacts &callees = *kinds.callees;
    // (One that calls itself says nothing of itself.)
    const auto [found, isNew] = callees.returned.try_emplace(&lambda);
    if (!isNew)
      return found->second;
    llvm::SmallVector<const clang::FunctionDecl *, 2> operators;
    if (const clang::FunctionTemplateDecl *pattern =
            lambda.getCallOperator()->getDescribedFunctionTemplate())
      llvm::append_range(operators, pattern->specializations());
    else
      operators.push_back(lambda.getCallOperator());
    Value value;
    for (const clang::FunctionDecl *each : operators) {
      if (!each->hasBody())
        return found->second;
      const MemberFacts facts =
          CxxFlow(ast, kinds, *each, *each->getBody(), &lambda, report).facts();
      if (!facts.known)
        return found->second;
      value.add(facts.result);
    }
    if (!operators.empty())
      found->second = std::move(value);
    return found->second;
  }

  /// Amendment 114: what `callable`, a lambda, captured leaves it only where
  /// its body stores it (`storesViews`): it returns nothing that could point
  /// there, and is given nothing that it could hand it to (a callable, or an
  /// object of a class that is not known).
  [[nodiscard]] bool storesItself(const clang::Expr *callable) {
    const clang::LambdaExpr *lambda = lambdaOf(callable);
    if (lambda == nullptr)
      return false;
    llvm::SmallVector<const clang::FunctionDecl *, 2> operators;
    if (const clang::FunctionTemplateDecl *pattern =
            lambda->getCallOperator()->getDescribedFunctionTemplate())
      llvm::append_range(operators, pattern->specializations());
    else
      operators.push_back(lambda->getCallOperator());
    return !operators.empty() &&
           llvm::all_of(operators, [&](const clang::FunctionDecl *each) {
             const clang::QualType result = each->getReturnType();
             return (result->isVoidType() || result->isArithmeticType()) &&
                    llvm::none_of(
                        each->parameters(), [&](const auto *parameter) {
                          const clang::QualType type =
                              parameter->getType().getNonReferenceType();
                          return CxxKinds::anyCallable(type) ||
                                 type->isFunctionPointerType() ||
                                 kinds.erased(type) || onlyPolymorphic(type);
                        });
           });
  }

  /// RFC 0048 amendment 26: an algorithm of the library compares what
  /// `argument`, a reference to `const`, names with the elements (the value of
  /// `std::remove`), and stores it nowhere.
  [[nodiscard]] static bool comparedValue(const Call &call,
                                          const Call::Argument &argument) {
    return argument.parameter != nullptr &&
           argument.parameter->getType()->isLValueReferenceType() &&
           argument.parameter->getType()->getPointeeType().isConstQualified() &&
           standardFunction(call, "compares");
  }

  /// RFC 0052 amendment 25: a function of the program that is given `argument`
  /// to read keeps no address in it where the only borrows are plain pointers:
  /// it would say so (WEAVEC_ESCAPES, RFC 0048 §4), and is checked for it.
  [[nodiscard]] bool saysKept(const Call &call,
                              const Call::Argument &argument) {
    if (call.callee == nullptr || isLibrary(*call.callee) ||
        argument.parameter == nullptr || keeps(argument.parameter) ||
        argument.parameter->hasAttr<clang::LifetimeBoundAttr>())
      return false;
    const clang::QualType type = argument.parameter->getType();
    if (!type->isPointerType() && !type->isLValueReferenceType())
      return false;
    const clang::QualType named = type->getPointeeType();
    return !named->isFunctionType() && !named->isIncompleteType() &&
           !kinds.tracked(named) && !kinds.holdsErased(named);
  }

  /// Amendment 20: what `argument` names, when it holds a borrow the callee
  /// may assign, may hold any borrow the call is given: a local then holds
  /// them, and what outlives the function's locals keeps none of theirs.
  void outInto(Flow &flow, const Call &call, const Call::Argument &argument) {
    if (argument.parameter == nullptr ||
        !(argument.parameter->getType()->isLValueReferenceType() ||
          argument.parameter->getType()->isPointerType()))
      return;
    const clang::QualType into =
        argument.parameter->getType()->getPointeeType();
    if (into.isConstQualified() &&
        (isLibrary(*argument.parameter) || !kinds.holdsMutable(into)))
      return;
    // (A range whose elements an algorithm of `std::ranges` assigns is one.)
    if (!kinds.tracked(into) || into->isFunctionType() ||
        (takesRange(*argument.parameter) && !standardFunction(call, "writes")))
      return;
    if (byMember(call, argument) || kinds.onlyRefers(into) ||
        CxxKinds::tableIs(into, "context"))
      return;
    // (No function assigns a lambda; its body stores in what it captured.)
    if (const clang::CXXRecordDecl *closure = into->getAsCXXRecordDecl();
        closure != nullptr && closure->isLambda() &&
        (!capturesView(*closure) || givesItself(call, argument)))
      return;
    // (A row of the table says what its function keeps: `vfprintf` nothing,
    // in the stream.)
    if (into->isRecordType() && call.callee != nullptr &&
        call.method == nullptr &&
        libraryRowOf(*call.callee, static_cast<unsigned>(call.arguments.size()))
            .has_value())
      return;
    const clang::Expr *given = addressed(argument.expression);
    const Value target = given->getType()->isPointerType() &&
                                 given == argument.expression &&
                                 argument.parameter->getType()->isPointerType()
                             ? pointee(flow, given)
                             : object(flow, given);
    // (One the library's template forwards, `emplace(key, view)`, is what
    // something is made from.)
    const bool assigns = call.callee != nullptr && isLibrary(*call.callee) &&
                         !forwards(*argument.parameter);
    // (An algorithm assigns no element itself, but for those the table says
    // do; a lambda it runs stores what its body does: `storesGiven`.)
    const bool runs =
        isStandard(*argument.parameter) && forwards(*argument.parameter) &&
        !standardFunction(call, "fills") && !standardFunction(call, "writes");
    Value lent;
    Value ownParts;
    // (`words.emplace(words.begin(), view)`: the place says where the element
    // goes, and is given to nothing.)
    const auto place = [&](const Call::Argument &other) {
      return call.object != nullptr && call.method != nullptr &&
             positionOf(objectType(call)->getAsCXXRecordDecl(),
                        other.expression->getType().getNonReferenceType());
    };
    // (A callable that fills a range of them is kept by it: `fillsWith`.)
    const bool kept = standardFunction(call, "writes") &&
                      takesRange(*argument.parameter) && keepsCallables(into);
    // Amendment 109: a constructor of the program whose body, which calls
    // nothing it is not known what it does, keeps the others in its object.
    std::optional<MemberFacts> does;
    if (call.callee != nullptr && !isLibrary(*call.callee) &&
        llvm::isa<clang::CXXConstructorDecl>(call.callee))
      does = factsOf(*call.callee);
    if (does.has_value() && does->runs)
      does.reset();
    const bool plain = into->isRecordType() && loadsPointers(into);
    // (A callable that the function was given, passed on beside an object that
    // it was given and that can keep none: `walk(*child, visit)`. Whoever gave
    // both was asked what the callable stores there.)
    const bool passesOn = !kinds.holdsErased(into) && !onlyPolymorphic(into) &&
                          llvm::all_of(target.loans, [&](const Loan &loan) {
                            return loan.root.kind == RootKind::This ||
                                   llvm::isa_and_nonnull<clang::ParmVarDecl>(
                                       loan.root.variable());
                          });
    for (const Call::Argument &other : call.arguments)
      if (&other != &argument &&
          !(passesOn && receivedCallable(other.expression)) && !place(other) &&
          !comparedValue(call, other) && !(plain && saysKept(call, other)) &&
          !(kept && CxxKinds::anyCallable(other.expression->getType())) &&
          (runs ? lambdaOf(other.expression) == nullptr
                : keepsCallables(into) || !storesItself(other.expression)) &&
          !onlyAsked(call, other) && !onlyLent(call, other) &&
          (!does.has_value() || other.parameter == nullptr ||
           llvm::is_contained(does->storedBeyond,
                              other.parameter->getFunctionScopeIndex())))
        lent.add(outStored(flow, assigns, other, into, target));
    // (`w.swap(v)`; `reader.next(token)`.)
    if (call.object != nullptr && call.method != nullptr &&
        !objectType(call)->isPointerType() &&
        !CxxKinds::anyLambda(objectType(call)) &&
        !(passesOn && receivedCallable(call.object)) &&
        (assigns || !isLibrary(*call.callee))) {
      const Value parts = givesOwn(flow, call, into);
      if (!isLibrary(*call.callee))
        ownParts = parts;
      lent.add(parts);
    }
    if (lent.loans.empty())
      return;
    if (kinds.writesThrough(into))
      noteStored(lent, call.at, &target);
    const clang::VarDecl *local = viewLocal(given);
    if (local == nullptr && into->isPointerType())
      if (const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(
              given->IgnoreParenImpCasts()))
        if (const clang::VarDecl *variable = variableOf(*named);
            variable != nullptr && variable->hasLocalStorage() &&
            !typeOf(*variable)->isReferenceType())
          local = variable->getCanonicalDecl();
    if (local != nullptr) {
      intoCapture(*local, lent, call.at);
      Borrow &borrow = flow.borrows[local];
      for (const Loan &loan : lent.loans)
        if (loan.root.variable() != local &&
            !llvm::is_contained(borrow.loans, loan))
          borrow.loans.push_back(loan);
      return;
    }
    keepWithin(flow, target, lent);
    if (!outside(target) || onlyPolymorphic(into))
      return;
    // (A pointer kept in memory is a reference.)
    const std::string where = spell(given, ast);
    if (into->isPointerType() || !viewOrErased(into) ||
        !pointsIntoItself(target, lent, into, call.at, where))
      storedOutside(target, lent, call.at, where, /*viewTarget=*/false, into,
                    ownParts.loans.empty() || call.callee->hasBody()
                        ? ""
                        : "store a copy that owns its data; or, if '" +
                              call.callee->getNameAsString() +
                              "' keeps nothing of its object, say so after its "
                              "parameter list: WEAVEC_BORROWED",
                    /*pointer=*/false, call.callee);
  }

  /// Amendment 20: an algorithm of the standard library that assigns the
  /// elements of a range stores in them what the others it is given hold.
  void fillsViews(Flow &flow, const Call &call) {
    if (!standardFunction(call, "fills") && !standardFunction(call, "writes"))
      return;
    // (`std::ranges::fill(names, name)`: the range is what it assigns.)
    if (standardFunction(call, "writes") && call.callee != nullptr &&
        inRanges(*call.callee) && !call.arguments.empty()) {
      const Call::Argument &range = call.arguments.front();
      const clang::QualType element = elementOf(range.expression->getType());
      if (range.expression->isGLValue() && !element.isNull() &&
          element->isLValueReferenceType() &&
          !element->getPointeeType().isConstQualified() &&
          kinds.tracked(element->getPointeeType()) &&
          !onlyPolymorphic(element->getPointeeType()))
        fillsWith(flow, call, range, element->getPointeeType(),
                  object(flow, range.expression));
    }
    // (`std::copy(gs.begin(), gs.end(), std::back_inserter(fs))`: of the output
    // alone, as in `elements`.)
    llvm::SmallVector<const Call::Argument *, 4> outputs;
    if (!standardFunction(call, "fills"))
      for (const Call::Argument &argument : call.arguments)
        outputs.push_back(&argument);
    else
      for (const Call::Argument &argument : llvm::reverse(call.arguments)) {
        const clang::QualType type = argument.expression->getType();
        if ((!type->isPointerType() && !kinds.view(type) && !inserts(type)) ||
            CxxKinds::anyCallable(type) || type->isFunctionPointerType())
          continue;
        const bool input = &argument == &call.arguments[1] &&
                           clang::ASTContext::hasSameUnqualifiedType(
                               type, call.arguments[0].expression->getType());
        if (!input)
          outputs.push_back(&argument);
        break;
      }
    Loans filled;
    for (const Call::Argument *each : outputs) {
      const Call::Argument &argument = *each;
      const clang::QualType type = argument.expression->getType();
      if (!(type->isPointerType() || kinds.view(type)) || inserts(type) ||
          CxxKinds::anyCallable(type) || type->isFunctionPointerType())
        continue;
      const clang::QualType element = steppedOver(type);
      if (element.isNull() || element.isConstQualified() ||
          !kinds.tracked(element) || onlyPolymorphic(element))
        continue;
      // (The end of a range is where its begin is.)
      const Value target = points(flow, argument.expression);
      if (target.loans == filled && !target.loans.empty())
        continue;
      filled = target.loans;
      fillsWith(flow, call, argument, element, target);
    }
  }

  /// The type of what a pointer or an iterator points at, as its `*` gives
  /// it (of a `std::vector<std::function<…>>`, which erases what it holds);
  /// null when it does not say.
  [[nodiscard]] clang::QualType steppedOver(clang::QualType type) {
    if (type->isPointerType())
      return type->getPointeeType();
    if (iterator(type).has_value())
      if (const clang::QualType element = elementOf(type);
          !element.isNull() && element->isReferenceType())
        return element->getPointeeType();
    llvm::SmallVector<clang::QualType, 4> named;
    return kinds.pointsTo(type, named) && !named.empty() ? named.front()
                                                         : clang::QualType();
  }

  /// The elements, of type `element`, of the range at `target`, which
  /// `call` is given as `argument`, hold what the other arguments do.
  void fillsWith(Flow &flow, const Call &call, const Call::Argument &argument,
                 clang::QualType element, const Value &target) {
    Value lent;
    for (const Call::Argument &other : call.arguments) {
      const clang::QualType given = other.expression->getType();
      if (&other != &argument && CxxKinds::anyCallable(given) &&
          keepsCallables(element) && other.parameter != nullptr &&
          other.parameter->getType()->isReferenceType()) {
        const std::string where = spell(argument.expression, ast);
        if (outside(target)) {
          keptCallable(flow, other.expression, call.at, where, &target,
                       argument.expression);
          continue;
        }
      }
      // (A comparator or a predicate gives no element, but where the elements
      // are callables.)
      if (&other == &argument || comparedValue(call, other) ||
          (givesNumber(other.expression) && !keepsCallables(element)))
        continue;
      llvm::SmallVector<clang::QualType, 4> from;
      if (!kinds.tracked(given)) {
        // (A callable that captured nothing is copied.)
        if (other.expression->isGLValue() && given->isRecordType() &&
            !CxxKinds::anyLambda(given) && couldName(element, given))
          lent.add(object(flow, other.expression).inside());
      } else if ((given->isPointerType() || kinds.view(given)) &&
                 !clang::ASTContext::hasSameUnqualifiedType(given, element) &&
                 kinds.pointsTo(given, from) && !from.empty()) {
        const Value range = points(flow, other.expression);
        lent.add(viewOf(flow, range));
        if (!clang::ASTContext::hasSameUnqualifiedType(from.front(), element))
          lent.add(range);
      } else {
        lent.add(points(flow, other.expression));
      }
      ofElements(lent, given, element);
    }
    keepWithin(flow, target, lent);
    if (outside(target))
      storedOutside(target, lent, call.at, spell(argument.expression, ast),
                    /*viewTarget=*/false, element, /*fix=*/{},
                    /*pointer=*/false, call.callee);
  }

  /// RFC 0049, amendment 25: the shared pointer that `expression` goes
  /// through, if it says one, and whether by `->`.
  [[nodiscard]] static const clang::Expr *
  handleIn(const clang::Expr *expression) {
    while (expression != nullptr) {
      expression = expression->IgnoreParenImpCasts();
      const auto holds = [](const clang::Expr *handle) {
        return CxxKinds::shared(
            handle->getType().getNonReferenceType()->getAsCXXRecordDecl());
      };
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(expression)) {
        expression = member->getBase();
      } else if (const auto *op =
                     llvm::dyn_cast<clang::CXXOperatorCallExpr>(expression);
                 op != nullptr && op->getNumArgs() >= 1) {
        const clang::Expr *handle = op->getArg(0)->IgnoreParenImpCasts();
        if ((op->getOperator() == clang::OO_Arrow ||
             op->getOperator() == clang::OO_Star) &&
            holds(handle))
          return handle;
        expression = handle;
      } else {
        return holds(expression) ? expression : nullptr;
      }
    }
    return nullptr;
  }

  /// A guard of a lock is a local in `statement`.
  [[nodiscard]] static bool declaresGuard(const clang::Stmt *statement) {
    if (statement == nullptr)
      return false;
    const auto *declared = llvm::dyn_cast<clang::DeclStmt>(statement);
    return (declared != nullptr &&
            llvm::any_of(declared->decls(),
                         [](const clang::Decl *each) {
                           const auto *variable =
                               llvm::dyn_cast<clang::VarDecl>(each);
                           return variable != nullptr &&
                                  CxxKinds::guardClass(variable->getType());
                         })) ||
           llvm::any_of(statement->children(), declaresGuard);
  }

  /// RFC 0049, amendment 25: how to change, as `by` does at `at`, what a
  /// shared pointer in `expression` points to: a `weavec::cell`. `changed` is
  /// the type of what is changed.
  std::string sharedNote(const clang::Expr *expression,
                         const std::string &changed, const clang::NamedDecl *by,
                         clang::SourceLocation at) {
    const auto shorter = [](const std::string &type) {
      return type.size() <= 60 ? type : std::string("...");
    };
    const clang::Expr *handle = handleIn(expression);
    if (handle == nullptr)
      return "put what changes in a 'weavec::cell<" + shorter(changed) +
             ">' (weavec/cell.h), whose write() checks when it runs; or "
             "replace the whole object";
    const clang::QualType object = subject(handle->getType());
    const clang::CXXRecordDecl *record = object->getAsCXXRecordDecl();
    // (An object that makes pointers to itself is not the one in a cell.)
    if (record != nullptr && CxxKinds::sharesFromThis(record)) {
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(
              expression->IgnoreParenImpCasts());
          member != nullptr &&
          llvm::isa<clang::FieldDecl>(member->getMemberDecl()))
        return "make the member '" +
               member->getMemberDecl()->getNameAsString() +
               "' a 'weavec::cell<" + shorter(changed) +
               ">' (weavec/cell.h), and change it with '" + bare(expression) +
               ".set(...)' or through '.write()', which checks when it runs";
      return "make the members of " + typeName(object) + " that " + called(by) +
             " changes 'weavec::cell's (weavec/cell.h), which a 'const' "
             "function changes through 'write()', and " +
             called(by) + " 'const'";
    }
    const std::string named = bare(handle);
    // (A cell is for one thread, and this one takes a lock.)
    if (declaresGuard(function.getBody()))
      return "put " + typeName(object) +
             " and the 'std::mutex' in one class, whose member functions "
             "take the lock and change what it guards, and share that: "
             "'std::shared_ptr<Shared>'";
    std::string use = bare(expression);
    if (const std::size_t from = use.find(named + "->");
        from != std::string::npos)
      use.insert(from + named.size(), "->write()");
    else if (use == named && by != nullptr &&
             llvm::isa<clang::CXXMethodDecl>(by) &&
             by->getDeclName().isIdentifier())
      use += "->write()->" + by->getNameAsString() + "(...)";
    else
      use += "->write()";
    cellWant(*handle, at);
    return "share it as a 'std::shared_ptr<weavec::cell<" +
           shorter(shownType(object.getUnqualifiedType(), ast)) +
           ">>' (weavec/cell.h): '" + use + "' changes it and '" + named +
           "->read()' reads it, which is checked when it runs; or replace the "
           "whole object";
  }

  /// The fix of the same: of a local (`auto log = std::make_shared<T>();`)
  /// that its function, and the lambdas in it that copy it, only dereference,
  /// where a statement that writes the object uses it once.
  void cellWant(const clang::Expr &handle, clang::SourceLocation at) {
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(&handle);
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (!emit || variable == nullptr || !variable->hasLocalStorage() ||
        variable->isInitCapture() || !variable->hasInit() ||
        llvm::isa<clang::ParmVarDecl>(variable) ||
        !variable->getType()->getContainedAutoType())
      return;
    const auto *within =
        llvm::dyn_cast<clang::FunctionDecl>(variable->getDeclContext());
    if (within == nullptr || within->isTemplateInstantiation() ||
        within->getBody() == nullptr)
      return;
    const auto *made = llvm::dyn_cast_or_null<clang::CallExpr>(
        variable->getInit()->IgnoreUnlessSpelledInSource());
    const auto *maker = made == nullptr
                            ? nullptr
                            : llvm::dyn_cast<clang::DeclRefExpr>(
                                  made->getCallee()->IgnoreParenImpCasts());
    if (maker == nullptr || made->getNumArgs() != 0 ||
        maker->getNumTemplateArgs() != 1 || made->getBeginLoc().isMacroID() ||
        !standardFunction(describe(*made), "fresh"))
      return;
    const auto after = [&](clang::SourceLocation token) {
      return clang::Lexer::getLocForEndOfToken(token, 0, ast.getSourceManager(),
                                               ast.getLangOpts());
    };
    const clang::SourceRange object =
        maker->getTemplateArgs()[0].getSourceRange();
    Want wanted;
    wanted.insertions = {{object.getBegin(), "weavec::cell<"},
                         {after(object.getEnd()), ">"}};
    llvm::SmallVector<const clang::Stmt *, 32> above;
    llvm::DenseMap<const clang::Stmt *, bool> statements;
    const std::string name = variable->getNameAsString();
    llvm::SmallVector<clang::SourceRange, 2> loops;
    llvm::SmallVector<clang::SourceLocation, 8> writing;
    const auto found = [&](const clang::DeclRefExpr &use, bool writes,
                           const clang::CXXForRangeStmt *loop) {
      if (writes)
        writing.push_back(use.getLocation());
      if (loop == nullptr) {
        wanted.insertions.emplace_back(after(use.getEndLoc()),
                                       writes ? "->write()" : "->read()");
        return;
      }
      // (The range reads through a local: a temporary ends before the loop.)
      loops.push_back(loop->getSourceRange());
      wanted.insertions.emplace_back(loop->getLoopVarStmt()->getBeginLoc(),
                                     "const auto " + name + "_read = " + name +
                                         "->read(); ");
      wanted.insertions.emplace_back(after(use.getEndLoc()), "_read");
    };
    if (!cellUses(*within->getBody(), *variable, above, statements, found) ||
        llvm::any_of(writing, [&](clang::SourceLocation at) {
          return llvm::any_of(loops, [&](clang::SourceRange loop) {
            return ast.getSourceManager().isPointWithin(at, loop.getBegin(),
                                                        loop.getEnd());
          });
        }))
      return;
    wanted.kind = Want::Kind::Write;
    wanted.declaration = variable;
    wanted.level = "likely";
    wanted.aspect = "cell";
    wanted.fact = "weavec::cell";
    wanted.header = "weavec/cell.h";
    wanted.description = "share a 'weavec::cell<" +
                         clang::Lexer::getSourceText(
                             clang::CharSourceRange::getTokenRange(object),
                             ast.getSourceManager(), ast.getLangOpts())
                             .str() +
                         ">' (weavec/cell.h) in '" + name + "': '" + name +
                         "->write()' changes it and '" + name +
                         "->read()' reads it, which is checked when it runs";
    kinds.want(at, std::move(wanted));
  }

  using CellUse = llvm::function_ref<void(const clang::DeclRefExpr &, bool,
                                          const clang::CXXForRangeStmt *)>;

  /// Every use of `variable` in `statement`; false if one is not a
  /// dereference that a cell's `read()` or `write()` stands for as well.
  [[nodiscard]] bool
  cellUses(const clang::Stmt &statement, const clang::VarDecl &variable,
           llvm::SmallVectorImpl<const clang::Stmt *> &above,
           llvm::DenseMap<const clang::Stmt *, bool> &statements,
           CellUse found) {
    if (const auto *use = llvm::dyn_cast<clang::DeclRefExpr>(&statement);
        use != nullptr && use->getDecl() == &variable)
      return cellUse(*use, above, statements, found);
    above.push_back(&statement);
    bool every = true;
    if (const auto *lambda = llvm::dyn_cast<clang::LambdaExpr>(&statement)) {
      // (`[log]` copies the handle, whatever it points to.)
      const auto *init = lambda->capture_init_begin();
      for (const clang::LambdaCapture &capture : lambda->captures()) {
        const clang::Expr *kept = *init++;
        if (!capture.capturesVariable() ||
            capture.getCapturedVar() != &variable)
          every &= kept == nullptr ||
                   cellUses(*kept, variable, above, statements, found);
      }
      every &= cellUses(*lambda->getBody(), variable, above, statements, found);
    } else {
      const auto *loop = llvm::dyn_cast<clang::CXXForRangeStmt>(&statement);
      for (const clang::Stmt *child : statement.children())
        every &=
            child == nullptr ||
            // (Made from the range, which is a child too.)
            (loop != nullptr &&
             (child == loop->getCond() || child == loop->getInc() ||
              child == loop->getBeginStmt() || child == loop->getEndStmt() ||
              child == loop->getLoopVarStmt())) ||
            cellUses(*child, variable, above, statements, found);
    }
    above.pop_back();
    return every;
  }

  [[nodiscard]] bool cellUse(
      const clang::DeclRefExpr &use, llvm::ArrayRef<const clang::Stmt *> above,
      llvm::DenseMap<const clang::Stmt *, bool> &statements, CellUse found) {
    if (use.getLocation().isMacroID())
      return false;
    // `log->` and `*log`, then what is done with it.
    const auto next = [&above]() -> const clang::Stmt * {
      while (!above.empty()) {
        const clang::Stmt *up = above.back();
        above = above.drop_back();
        if (!llvm::isa<clang::ParenExpr>(up))
          return up;
      }
      return nullptr;
    };
    const auto reads = [](const clang::Stmt *up) {
      const auto *cast = llvm::dyn_cast_or_null<clang::ImplicitCastExpr>(up);
      if (cast != nullptr)
        return cast->getCastKind() == clang::CK_LValueToRValue ||
               cast->getType().isConstQualified() ||
               (cast->getType()->isPointerType() &&
                cast->getType()->getPointeeType().isConstQualified());
      const auto *member = llvm::dyn_cast_or_null<clang::MemberExpr>(up);
      const auto *method =
          member == nullptr
              ? nullptr
              : llvm::dyn_cast<clang::CXXMethodDecl>(member->getMemberDecl());
      return method != nullptr && method->isConst();
    };
    const clang::Stmt *up = next();
    while (llvm::isa_and_nonnull<clang::ImplicitCastExpr>(up))
      up = next();
    const auto *op = llvm::dyn_cast_or_null<clang::CXXOperatorCallExpr>(up);
    if (op == nullptr || (op->getOperator() != clang::OO_Arrow &&
                          op->getOperator() != clang::OO_Star))
      return false;
    const clang::QualType shares = subject(use.getType());
    up = next();
    bool writes = !reads(up);
    if (const auto *member = llvm::dyn_cast_or_null<clang::MemberExpr>(up);
        member != nullptr && writes) {
      const auto *method =
          llvm::dyn_cast<clang::CXXMethodDecl>(member->getMemberDecl());
      up = next();
      // (`log->back()`, read: its `const` twin does.)
      writes = method == nullptr ? !reads(up)
                                 : !kinds.accessor(*method) || !reads(next());
    }
    // The whole expression: the cell is in use until its end.
    const clang::Expr *whole = op;
    const clang::Stmt *owner = nullptr;
    for (const clang::Stmt *each = up; each != nullptr; each = next()) {
      const auto *expression = llvm::dyn_cast<clang::Expr>(each);
      if (expression == nullptr || llvm::isa<clang::LambdaExpr>(each)) {
        owner = each;
        break;
      }
      whole = expression;
    }
    if (owner == nullptr)
      return false;
    // (Any number may read it at once, or one may write.)
    if (const auto [other, first] = statements.try_emplace(whole, writes);
        !first && (writes || other->second))
      return false;
    if (const auto *loop =
            llvm::dyn_cast_or_null<clang::CXXForRangeStmt>(next());
        loop != nullptr && loop->getRangeStmt() == owner) {
      const clang::QualType each = loop->getLoopVariable()->getType();
      if (loop->getInit() != nullptr || !ast.getLangOpts().CPlusPlus20 ||
          loop->getBeginLoc().isMacroID() || shares.isConstQualified() ||
          (each->isReferenceType() ? !each->getPointeeType().isConstQualified()
                                   : !copies(each)))
        return false;
      found(use, false, loop);
      return true;
    }
    if (const auto *declares = llvm::dyn_cast<clang::DeclStmt>(owner);
        declares != nullptr &&
        (!declares->isSingleDecl() ||
         !llvm::isa<clang::VarDecl>(declares->getSingleDecl()) ||
         !copies(
             llvm::cast<clang::VarDecl>(declares->getSingleDecl())->getType())))
      return false;
    if (llvm::isa<clang::ReturnStmt>(owner) &&
        (whole->isGLValue() || !copies(whole->getType())))
      return false;
    if (shares.isConstQualified())
      return false;
    found(use, writes, nullptr);
    return true;
  }

  /// A value that points to nothing: a number, or a class of the library
  /// that owns what it holds.
  [[nodiscard]] bool copies(clang::QualType type) {
    if (type->isReferenceType() || type->isPointerType())
      return false;
    return !type->isRecordType() || !kinds.tracked(type);
  }

  void owners(const Value &objects, clang::SourceLocation at,
              const std::string &what, const clang::NamedDecl *by,
              const clang::Expr *expression, clang::QualType type) {
    if (objects.reference && globalBase(expression)) {
      // RFC 0046 §4: a global of shareable type is used in place.
      // One that is not `thread_local` is `thread-share` where it is
      // declared, unless it is shareable.
      const clang::VarDecl *global = globalOf(expression);
      if (kinds.threadRules && global != nullptr &&
          (kinds.shareable(global->getType()) ||
           global->getTLSKind() == clang::VarDecl::TLS_None))
        return;
      error(at, rule::OwnerPath,
            what + " is a global, which every function can reach, and " +
                called(by) + " may change what it owns",
            at,
            "move the 'thread_local' into a local, change the local and move "
            "it back ('auto local = std::move(global); ...; global = "
            "std::move(local);'), or pass the object as a parameter "
            "instead");
      return;
    }
    // RFC 0047 §5.2 (W): through a pointer kept in memory or a shared
    // pointer, only an aliased object is changed, or a library one that
    // holds no storage that changes type in place.
    const bool shared = !objects.reference &&
                        (objects.shared || throughShared(objects, expression));
    if (objects.reference || shared) {
      const clang::QualType object = reached(expression);
      const clang::CXXRecordDecl *record = object->getAsCXXRecordDecl();
      // A shareable class (one that locks its members) is changed only
      // under its lock, which a borrow of its members does not outlive.
      if (record != nullptr &&
          (CxxKinds::aliased(record) || kinds.shareable(object) ||
           inLocked(expression) ||
           (isLibrary(*record) &&
            !kinds.switchesAny(object, /*strings=*/true))))
        return;
      // What others share says for itself when it is changed (RFC 0060); a
      // class other objects keep plain pointers to may be aliased, if it
      // owns nothing that changes type in place.
      const bool aliasable = !shared && kinds.aliasable(record);
      if (aliasable)
        kinds.want(at, {.kind = Want::Kind::Aliased,
                        .declaration = record,
                        .expression = nullptr,
                        .keeper = nullptr,
                        .subjects = {}});
      // (Not by a library's own name for it: `value_type`.)
      const auto *alias = type->getAs<clang::TypedefType>();
      const std::string changed =
          (alias != nullptr && isLibrary(*alias->getDecl())
               ? type.getCanonicalType()
               : type)
              .getUnqualifiedType()
              .getAsString(ast.getPrintingPolicy());
      std::string advice = shared ? moveInstead(object) : std::string();
      if (shared && advice.empty())
        advice = sharedNote(expression, changed, by, at);
      else if (!shared)
        advice =
            (aliasable ? "declare '" + record->getNameAsString() +
                             "' WEAVEC_ALIASED if its objects are changed "
                             "through pointers other objects keep; or own "
                       : std::string("hold it by a 'std::shared_ptr' and put "
                                     "what changes in a 'weavec::cell<...>' "
                                     "(weavec/cell.h); or own ")) +
            "it, keep its key and look it up in what owns it, take it as "
            "a parameter, or make the member a reference";
      error(at, rule::OwnerPath,
            what +
                (shared ? " is reached through a 'std::shared_ptr', and "
                        : " is reached through a pointer kept in memory, "
                          "and ") +
                called(by) + " may change what it owns",
            at, advice);
      return;
    }
    // Amendment 19: what a reference member names is not `*this`'s, and a
    // member no borrow can point into (a mutex) may be changed.
    if (!readOnlyThis || !kinds.lends(type))
      return;
    // RFC 0046, amendment 40: nor can one point into an object that locks its
    // members, past the lock.
    if (kinds.threadRules && llvm::isa_and_nonnull<clang::CXXMethodDecl>(by) &&
        (kinds.shareable(type.getUnqualifiedType()) || inLocked(expression)))
      return;
    if (llvm::any_of(objects.loans,
                     [](const Loan &loan) {
                       return loan.root.kind == RootKind::This &&
                              !loan.root.beyond;
                     }) &&
        !constPaths.contains(ast.getSourceManager().getExpansionLineNumber(at)))
      error(at, rule::OwnerPath,
            what + " is changed in a member function that is 'const' or "
                   "has a 'const' overload, which only gives access",
            at,
            "change it in a member function that is not 'const' and has no "
            "'const' twin");
  }
  /// RFC 0046 §6: the place is, or is a member of, a member that is itself
  /// shareable (an object that locks its members): what reaches it, however
  /// it is shared, changes it under its lock.
  [[nodiscard]] bool inLocked(const clang::Expr *expression) {
    const clang::Expr *e = expression->IgnoreParenImpCasts();
    while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
      if (kinds.shareable(e->getType()))
        return true;
      if (member->isArrow())
        break;
      e = member->getBase()->IgnoreParenImpCasts();
    }
    return false;
  }

  /// RFC 0047 §5.2 (W): whether `expression` (or the borrow it names) is
  /// reached through a `std::shared_ptr`.
  [[nodiscard]] bool throughShared(const Value &objects,
                                   const clang::Expr *expression) {
    const auto sharedType = [](clang::QualType type) {
      return CxxKinds::shared(type.getNonReferenceType()->getAsCXXRecordDecl());
    };
    // Into what the handle points to (depth 1 and more), not the handle.
    if (llvm::any_of(objects.loans, [&](const Loan &loan) {
          const clang::VarDecl *variable = loan.root.variable();
          return loan.depth >= 1 &&
                 ((variable != nullptr && sharedType(variable->getType()) &&
                   !freshShared(*variable)) ||
                  (loan.root.field != nullptr &&
                   sharedType(loan.root.field->getType())));
        }))
      return true;
    for (const clang::Expr *e = expression; e != nullptr;) {
      e = e->IgnoreParenImpCasts();
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
        e = member->getBase();
      } else if (const auto *op = llvm::dyn_cast<clang::CXXOperatorCallExpr>(e);
                 op != nullptr && op->getNumArgs() >= 1 &&
                 (op->getOperator() == clang::OO_Arrow ||
                  op->getOperator() == clang::OO_Star)) {
        // (The operator may be a base's: libstdc++'s
        // `__shared_ptr_access`.)
        if (sharedType(op->getArg(0)->IgnoreParenImpCasts()->getType()))
          return !freshShared(op->getArg(0));
        e = op->getArg(0);
      } else if (const auto *call = llvm::dyn_cast<clang::CXXMemberCallExpr>(e);
                 call != nullptr &&
                 call->getImplicitObjectArgument() != nullptr) {
        return sharedType(call->getImplicitObjectArgument()->getType()) &&
               !freshShared(call->getImplicitObjectArgument());
      } else {
        return false;
      }
    }
    return false;
  }

  /// RFC 0047 §5.2 (W): a local handle no other handle shares: made by a
  /// library function the table calls `fresh` (`std::make_shared`), and
  /// otherwise only dereferenced or moved; the object is the function's
  /// until it is published.
  [[nodiscard]] bool freshShared(const clang::Expr *expression) {
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(expression->IgnoreParenImpCasts());
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    return variable != nullptr && freshShared(*variable);
  }
  [[nodiscard]] bool freshShared(const clang::VarDecl &variable) {
    const auto known = fresh.find(&variable);
    if (known != fresh.end())
      return known->second;
    bool only =
        ownLocal(variable) && !llvm::isa<clang::ParmVarDecl>(variable) &&
        !variable.getType()->isReferenceType() && variable.getInit() != nullptr;
    if (only) {
      const auto *call =
          llvm::dyn_cast<clang::CallExpr>(variable.getInit()->IgnoreImplicit());
      const clang::FunctionDecl *callee =
          call == nullptr ? nullptr : call->getDirectCallee();
      only = callee != nullptr && isLibrary(*callee) &&
             core::LibrarySpec::shipped().functionIs(
                 CxxKinds::qualifiedName(*callee), "fresh");
    }
    const auto visit = [&](const clang::Stmt *statement, const clang::Stmt *up,
                           const auto &self) -> void {
      if (statement == nullptr || !only)
        return;
      // (Returned, it is published as the function ends.)
      if (const auto *ret = llvm::dyn_cast<clang::ReturnStmt>(statement);
          ret != nullptr && ret->getRetValue() != nullptr &&
          movedName(ret->getRetValue()->IgnoreImplicit()) == &variable)
        return;
      if (const auto *use = llvm::dyn_cast<clang::DeclRefExpr>(statement);
          use != nullptr && use->getDecl() == &variable) {
        const auto *operation =
            llvm::dyn_cast_or_null<clang::CXXOperatorCallExpr>(up);
        const auto *moved = llvm::dyn_cast_or_null<clang::CallExpr>(up);
        only = (operation != nullptr &&
                (operation->getOperator() == clang::OO_Arrow ||
                 operation->getOperator() == clang::OO_Star)) ||
               (moved != nullptr && moved->isCallToStdMove());
      }
      for (const clang::Stmt *child : statement->children())
        self(child,
             llvm::isa<clang::ImplicitCastExpr, clang::ParenExpr>(statement)
                 ? up
                 : statement,
             self);
    };
    visit(&body, nullptr, visit);
    return fresh[&variable] = only;
  }
  llvm::DenseMap<const clang::VarDecl *, bool> fresh;

  /// RFC 0044 amendment 23: whether no other owner is seen of what the local
  /// shared pointer `variable` points to: it was not made from one that is
  /// kept elsewhere, nor given to anything that may keep a copy. What it
  /// points to ends with it then, as with a `std::unique_ptr`.
  [[nodiscard]] bool soleOwner(const clang::VarDecl &variable) const {
    if (!ownLocal(variable) || llvm::isa<clang::ParmVarDecl>(variable) ||
        !CxxKinds::shared(variable.getType()->getAsCXXRecordDecl()))
      return false;
    // (A copy: of a member, a parameter, another local.)
    const auto copies = [](const clang::Expr *value) {
      const auto *made = value == nullptr
                             ? nullptr
                             : llvm::dyn_cast<clang::CXXConstructExpr>(
                                   value->IgnoreImplicit());
      const clang::Expr *from =
          made != nullptr && made->getNumArgs() != 0 ? made->getArg(0) : value;
      if (from != nullptr)
        from = from->IgnoreParenImpCasts();
      return from != nullptr && from->isLValue() &&
             CxxKinds::shared(from->getType()->getAsCXXRecordDecl());
    };
    if (copies(variable.getInit()))
      return false;
    const auto onlyUsed = [&](const clang::Stmt *statement,
                              const clang::Stmt *up, const auto &self) -> bool {
      if (statement == nullptr)
        return true;
      if (const auto *use = llvm::dyn_cast<clang::DeclRefExpr>(statement);
          use != nullptr && use->getDecl() == &variable) {
        if (const auto *operation =
                llvm::dyn_cast_or_null<clang::CXXOperatorCallExpr>(up))
          return operation->getOperator() != clang::OO_Equal
                     ? isLibrary(*operation->getDirectCallee())
                     : operation->getArg(0)->IgnoreParenImpCasts() == use &&
                           !copies(operation->getArg(1));
        return llvm::isa_and_nonnull<clang::MemberExpr>(up);
      }
      return llvm::all_of(statement->children(), [&](const clang::Stmt *child) {
        return self(
            child,
            llvm::isa<clang::ImplicitCastExpr, clang::ParenExpr>(statement)
                ? up
                : statement,
            self);
      });
    };
    return onlyUsed(&body, nullptr, onlyUsed);
  }

  /// The object that `place`, an element of a container that holds it, or what
  /// an accessor of the program returns, is a part of; null if it may be
  /// elsewhere.
  [[nodiscard]] const clang::Expr *partOfObject(const clang::Expr *place) {
    if (const auto [container, index] = subscript(place); index != nullptr)
      return container->IgnoreParenImpCasts()->getType()->isPointerType() ||
                     kinds.view(container->IgnoreParenImpCasts()->getType()) ||
                     kinds.erased(container->IgnoreParenImpCasts()->getType())
                 ? nullptr
                 : container;
    const auto *call = llvm::dyn_cast<clang::CXXMemberCallExpr>(place);
    const clang::CXXMethodDecl *method =
        call == nullptr ? nullptr : call->getMethodDecl();
    const clang::FunctionDecl *definition = nullptr;
    const auto *block = method == nullptr ||
                                !method->getReturnType()->isReferenceType() ||
                                method->isVirtual() || isLibrary(*method)
                            ? nullptr
                            : llvm::dyn_cast_or_null<clang::CompoundStmt>(
                                  method->getBody(definition));
    const auto *returns =
        block == nullptr || block->size() != 1
            ? nullptr
            : llvm::dyn_cast<clang::ReturnStmt>(block->body_front());
    const clang::Expr *at =
        returns == nullptr ? nullptr : returns->getRetValue();
    // (A member, or an element of one, of `*this` itself.)
    while (at != nullptr) {
      at = at->IgnoreParenImpCasts();
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(at)) {
        if (member->getMemberDecl()->getType()->isReferenceType())
          return nullptr;
        if (member->isArrow())
          return llvm::isa<clang::CXXThisExpr>(
                     member->getBase()->IgnoreParenImpCasts())
                     ? call->getImplicitObjectArgument()
                     : nullptr;
        at = member->getBase();
        continue;
      }
      at = subscript(at).second != nullptr ? partOfObject(at) : nullptr;
    }
    return nullptr;
  }

  /// RFC 0047 §5.2 (W): the object such a change reaches: what the changed
  /// pointer points to, what is below the last dereference in it, or what
  /// a borrow names.
  [[nodiscard]] clang::QualType reached(const clang::Expr *expression) {
    const clang::Expr *e = expression->IgnoreParenImpCasts();
    if (e->getType()->isPointerType())
      return e->getType()->getPointeeType();
    for (unsigned depth = 0; depth < 16; ++depth) {
      // (`auto &items = room->items;` names the room's.)
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e))
        if (const clang::VarDecl *variable = variableOf(*named);
            variable != nullptr && variable->hasLocalStorage() &&
            !variable->isCXXForRangeDecl() &&
            variable->getType()->isReferenceType() && variable->hasInit()) {
          e = variable->getInit()->IgnoreParenImpCasts();
          continue;
        }
      // (`auto &link = before != nullptr ? before->next : first;`)
      if (const auto *either = llvm::dyn_cast<clang::ConditionalOperator>(e);
          either != nullptr && either->isGLValue()) {
        const clang::QualType one = reached(either->getTrueExpr());
        return clang::ASTContext::hasSameType(one,
                                              reached(either->getFalseExpr()))
                   ? one
                   : e->getType();
      }
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
        // (What a reference member names is no part of its object.)
        if (const auto *field =
                llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
            field != nullptr && field->getType()->isReferenceType())
          return e->getType();
        if (member->isArrow())
          return member->getBase()->getType()->getPointeeType();
        e = member->getBase()->IgnoreParenImpCasts();
        continue;
      }
      if (const auto *op = llvm::dyn_cast<clang::CXXOperatorCallExpr>(e);
          op != nullptr && (op->getOperator() == clang::OO_Arrow ||
                            op->getOperator() == clang::OO_Star))
        return op->getType()->isPointerType()
                   ? op->getType()->getPointeeType()
                   : op->getType().getNonReferenceType();
      if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
          unary != nullptr && unary->getOpcode() == clang::UO_Deref)
        return unary->getType();
      // (`node->more[0]`, `node->lines().add(line)`: what an object owns is
      // changed as its members are.)
      if (const clang::Expr *owner = partOfObject(e)) {
        if (owner->getType()->isPointerType())
          return owner->getType()->getPointeeType();
        e = owner->IgnoreParenImpCasts();
        continue;
      }
      break;
    }
    return e->getType().getNonReferenceType();
  }

  /// Amendment 114: whether the body of `seen`, which the unit has, only
  /// reads (`int fd() const { return fd_; }`): it assigns nothing, makes and
  /// ends no object of the program, and calls only what does the same, or
  /// `const` member functions of the library's classes that run no callable.
  [[nodiscard]] bool onlyLooks(const clang::FunctionDecl &seen,
                               unsigned depth = 0) {
    const clang::FunctionDecl *definition = nullptr;
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&seen);
    if (depth > 4 || !seen.hasBody(definition) || definition == nullptr ||
        (method != nullptr && method->isVirtual()) ||
        llvm::isa<clang::CXXConstructorDecl, clang::CXXDestructorDecl>(seen))
      return false;
    const auto [found, first] =
        looks.try_emplace(seen.getCanonicalDecl(), false);
    if (first) {
      const bool answer = looksAt(definition->getBody(), depth);
      looks[seen.getCanonicalDecl()] = answer;
      return answer;
    }
    return found->second;
  }
  [[nodiscard]] bool looksAt(const clang::Stmt *statement, unsigned depth) {
    if (statement == nullptr)
      return true;
    // (But for its own numbers and pointers.)
    const auto own = [](const clang::Expr *place) {
      const auto *named =
          llvm::dyn_cast<clang::DeclRefExpr>(place->IgnoreParens());
      const auto *variable =
          named == nullptr ? nullptr
                           : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
      return variable != nullptr && variable->hasLocalStorage() &&
             variable->getType()->isScalarType();
    };
    const auto plain = [](clang::QualType type) {
      return type->isScalarType() || type->isLValueReferenceType();
    };
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(statement);
        op != nullptr && op->isAssignmentOp() && !own(op->getLHS()))
      return false;
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(statement);
        op != nullptr && op->isIncrementDecrementOp() && !own(op->getSubExpr()))
      return false;
    if (const auto *declares = llvm::dyn_cast<clang::DeclStmt>(statement);
        declares != nullptr &&
        !llvm::all_of(declares->decls(), [&](const clang::Decl *each) {
          const auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
          return variable != nullptr && variable->hasLocalStorage() &&
                 plain(variable->getType());
        }))
      return false;
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(statement)) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      const auto *method = llvm::dyn_cast_or_null<clang::CXXMethodDecl>(callee);
      if (callee == nullptr ||
          !(isLibrary(*callee)
                ? (method != nullptr && method->isConst() &&
                   !CxxKinds::anyCallable(
                       ast.getCanonicalTagType(method->getParent())) &&
                   !kinds.callsProgram(*method->getParent())) ||
                      comparesValues(*callee)
                : onlyLooks(*callee, depth + 1)))
        return false;
    } else if (const auto *made =
                   llvm::dyn_cast<clang::CXXConstructExpr>(statement)) {
      // (A copy of a view.)
      const clang::CXXRecordDecl *record = made->getConstructor()->getParent();
      if (!isLibrary(*record) || !record->hasTrivialDestructor() ||
          CxxKinds::hasCallOperator(record) || kinds.callsProgram(*record))
        return false;
    } else if (!llvm::isa<clang::CompoundStmt, clang::ReturnStmt, clang::IfStmt,
                          clang::MemberExpr, clang::DeclRefExpr,
                          clang::DeclStmt, clang::WhileStmt, clang::ForStmt,
                          clang::DoStmt, clang::BreakStmt, clang::ContinueStmt,
                          clang::NullStmt, clang::SubstNonTypeTemplateParmExpr,
                          clang::CXXRewrittenBinaryOperator,
                          clang::MaterializeTemporaryExpr,
                          clang::ExprWithCleanups, clang::CXXThisExpr,
                          clang::CastExpr, clang::ParenExpr,
                          clang::BinaryOperator, clang::UnaryOperator,
                          clang::ConditionalOperator, clang::IntegerLiteral,
                          clang::FloatingLiteral, clang::CharacterLiteral,
                          clang::StringLiteral, clang::CXXBoolLiteralExpr,
                          clang::CXXNullPtrLiteralExpr,
                          clang::ArraySubscriptExpr, clang::ConstantExpr>(
                   statement)) {
      return false;
    }
    return llvm::all_of(statement->children(), [&](const clang::Stmt *child) {
      return looksAt(child, depth);
    });
  }
  /// An operator of the library (`text != name`) that is given values and
  /// objects that are `const`, none of a class of the program.
  [[nodiscard]] bool comparesValues(const clang::FunctionDecl &callee) {
    return callee.isOverloadedOperator() &&
           !llvm::isa<clang::CXXMethodDecl>(callee) &&
           llvm::all_of(callee.parameters(),
                        [&](const clang::ParmVarDecl *each) {
                          const clang::QualType type = each->getType();
                          return (!CxxKinds::pointerLike(type) ||
                                  type->getPointeeType().isConstQualified()) &&
                                 !CxxKinds::anyCallable(type) &&
                                 !kinds.runsProgram(type);
                        });
  }
  llvm::DenseMap<const clang::FunctionDecl *, bool> looks;

  /// RFC 0047 §5.2 (S): a call that may reach a string the function does
  /// not own ends every writable borrow of its characters: one of the
  /// program's functions, or a change through a pointer kept in memory or
  /// a shared pointer.
  void endCharacters(Flow &flow, const Call &call, bool aliasing) {
    if (call.callee != nullptr && !aliasing &&
        (isLibrary(*call.callee) || onlyLooks(*call.callee)))
      return;
    for (auto &[variable, borrow] : flow.borrows) {
      if (borrow.end.why != End::Why::None || !writesCharacters(*variable))
        continue;
      const auto *hit = llvm::find_if(borrow.loans, [&](const Loan &loan) {
        if (localRoot(loan.root))
          return false;
        if (loan.root.field != nullptr)
          return CxxKinds::holdsString(loan.root.field->getType());
        const clang::VarDecl *base = loan.root.variable();
        if (base == nullptr)
          return false;
        const clang::QualType type = base->getType().getNonReferenceType();
        return CxxKinds::holdsString(
            type->isPointerType() ? type->getPointeeType() : type);
      });
      if (hit == borrow.loans.end())
        continue;
      borrow.end = {.why = End::Why::Characters,
                    .at = call.at,
                    .root = hit->root,
                    .by = call.callee};
    }
  }

  /// A local through which characters can be written: a pointer or a
  /// reference to characters that are not `const`, or a span of them.
  [[nodiscard]] static bool writesCharacters(const clang::VarDecl &variable) {
    clang::QualType type = variable.getType();
    if (type->isPointerType() || type->isReferenceType()) {
      type = type->getPointeeType();
    } else if (const clang::CXXRecordDecl *span = type->getAsCXXRecordDecl();
               span != nullptr && span->hasDefinition() && isLibrary(*span) &&
               core::LibrarySpec::shipped()
                   .countOf(CxxKinds::qualifiedName(*span), "data")
                   .has_value()) {
      // (What its `data` gives: a `std::string_view` writes nothing.)
      const auto data =
          llvm::find_if(span->getDefinition()->methods(),
                        [](const clang::CXXMethodDecl *method) {
                          return method->getIdentifier() != nullptr &&
                                 method->getName() == "data" &&
                                 method->getReturnType()->isPointerType();
                        });
      if (data == span->getDefinition()->method_end())
        return false;
      type = data->getReturnType()->getPointeeType();
    } else {
      return false;
    }
    return type->isAnyCharacterType() && !type.isConstQualified();
  }

  /// RFC 0046 (D4): the lines where a write through a `const` path was
  /// reported, which the rule above does not report again.
  std::set<unsigned> constPaths;

  [[nodiscard]] static std::string spell(const clang::Expr *expression,
                                         const clang::ASTContext &ast) {
    expression = expression->IgnoreParenImpCasts();
    std::string text = sourceOf(*expression, ast);
    if (text.size() > 40)
      text = text.substr(0, 37) + "...";
    return "'" + text + "'";
  }

  /// The same without the quotes and `this->`, for a note's code.
  [[nodiscard]] std::string bare(const clang::Expr *expression) const {
    const std::string text = spell(expression, ast);
    llvm::StringRef code = llvm::StringRef(text).drop_front().drop_back();
    code.consume_front("this->");
    return code.str();
  }

  /// `expression` printed from the AST; as the program writes it, on one
  /// line, when that would show the arguments of the library's templates
  /// (`std::span<remove_reference_t<...`), which differ between libraries.
  [[nodiscard]] static std::string sourceOf(const clang::Expr &expression,
                                            const clang::ASTContext &ast) {
    std::string text;
    llvm::raw_string_ostream out(text);
    expression.printPretty(out, nullptr, ast.getPrintingPolicy());
    // (`operator*` of a class is printed with a space.)
    if (llvm::StringRef(text).starts_with("* "))
      text.erase(1, 1);
    for (std::size_t at = 0; (at = text.find("(* ", at)) != std::string::npos;)
      text.erase(at + 2, 1);
    // (A lambda's body is printed on lines of its own; an error is one.)
    const auto line = [](llvm::StringRef lines) {
      llvm::SmallVector<llvm::StringRef, 8> words;
      llvm::SplitString(lines, words);
      return llvm::join(words, " ");
    };
    if (llvm::StringRef(text).contains('\n'))
      text = line(text);
    const clang::SourceRange range = expression.getSourceRange();
    if (!llvm::StringRef(text).contains('<') || range.isInvalid() ||
        !range.getBegin().isFileID() || !range.getEnd().isFileID())
      return text;
    const llvm::StringRef source = clang::Lexer::getSourceText(
        clang::CharSourceRange::getTokenRange(range), ast.getSourceManager(),
        ast.getLangOpts());
    if (source.empty() || source.contains("//") || source.contains("/*"))
      return text;
    return line(source);
  }

  /// RFC 0045 §7: a pointer into storage that changes type in place is not
  /// kept where the rules stop following it, unless what it points to is
  /// `const` and holds no pointer.
  bool switchingStore(const Value &source, clang::SourceLocation at,
                      const std::string &where, clang::QualType pointee) {
    if (pointee.isNull() ||
        (pointee.isConstQualified() && !kinds.holdsPointer(pointee)))
      return false;
    for (const Loan &loan : source.loans) {
      clang::QualType type;
      if (loan.root.kind == RootKind::Guard)
        continue;
      if (loan.root.field != nullptr)
        type = loan.root.field->getType();
      else if (const clang::VarDecl *variable = loan.root.variable())
        type = variable->getType();
      else if (loan.root.kind == RootKind::Temp)
        type = static_cast<const clang::Expr *>(loan.root.base)->getType();
      else if (const auto *method =
                   llvm::dyn_cast<clang::CXXMethodDecl>(&function))
        type = method->getFunctionObjectParameterType();
      // (A pointer to the object itself is no pointer into its storage.)
      if (type.isNull() || loan.root.beyond ||
          clang::ASTContext::hasSameUnqualifiedType(type.getNonReferenceType(),
                                                    pointee) ||
          !kinds.switchesFor(type, pointee))
        continue;
      error(at, rule::Escape,
            "a pointer into " + nameOf(loan.root) +
                ", whose contents change type, is stored in " + where,
            at,
            "keep the index or the key and look the value up when it is "
            "used; 'weavec explain escape' shows the forms");
      return true;
    }
    return false;
  }

  [[nodiscard]] static bool threadLocal(const clang::VarDecl &variable) {
    return variable.getTLSKind() != clang::VarDecl::TLS_None;
  }

  /// RFC 0046 amendment 26: a function of the program may return an object
  /// of the thread's own only as a reference or a pointer of this type,
  /// which can be to nothing else that callers do not see: no global is
  /// changed that is not safe to share.
  [[nodiscard]] bool threadsOwn(clang::QualType type) {
    return kinds.threadRules && CxxKinds::pointerLike(type) &&
           !type->getPointeeType().isConstQualified() &&
           !type->getPointeeType()->isVoidType() &&
           !(type->getPointeeType()->isRecordType() &&
             CxxKinds::opaque(*type->getPointeeType()->getAsCXXRecordDecl())) &&
           !kinds.shareable(type->getPointeeType());
  }

  /// A borrow of a `thread_local`, or of what a function returned that may
  /// be one: gone when the thread ends.
  [[nodiscard]] bool ofThread(const Loan &loan) const {
    if (!kinds.threadRules || loan.root.kind != RootKind::Global)
      return false;
    return loan.root.base == nullptr
               ? loan.root.perThread
               : threadLocal(
                     *static_cast<const clang::VarDecl *>(loan.root.base));
  }

  [[nodiscard]] static std::string threadsName(const Loan &loan) {
    return loan.root.base == nullptr
               ? std::string("what may be a 'thread_local'")
               : "'" +
                     static_cast<const clang::VarDecl *>(loan.root.base)
                         ->getNameAsString() +
                     "', which is thread_local,";
  }

  /// RFC 0046 amendment 26: a borrow of a `thread_local` leaves the function
  /// only as `threadsOwn` says, from a function whose result callers see to
  /// point into nothing they gave it.
  [[nodiscard]] bool returnsThreads(const Value &value, clang::QualType type,
                                    clang::SourceLocation at) {
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
    const bool plain =
        (method == nullptr || method->isStatic() ||
         (method->getParent()->isLambda() &&
          method->getParent()->capture_size() == 0)) &&
        llvm::none_of(function.parameters(),
                      [&](const clang::ParmVarDecl *each) {
                        return CxxKinds::pointerLike(each->getType()) ||
                               kinds.tracked(each->getType());
                      });
    const auto *found = llvm::find_if(value.loans, [&](const Loan &loan) {
      return ofThread(loan) && (!plain || loan.depth != 0 || !threadsOwn(type));
    });
    if (found == value.loans.end())
      return false;
    error(at, rule::Escape,
          "a borrow of " + threadsName(*found) + " is returned, and " +
              (plain ? "its type " + typeName(type) + " does not show it"
                     : "callers read it as a borrow of what they pass"),
          at,
          plain ? "return a copy; or a reference that is not 'const' to the "
                  "whole object, which callers keep no longer than the "
                  "thread runs"
                : "return a copy; or return it from a function that takes "
                  "no reference and is no member function");
    return true;
  }

  /// RFC 0046 amendment 26: what a `thread_local` is made to point into
  /// lives as long as the program. (`thread-share` asks more of any other
  /// global.)
  void heldByStatic(const Flow &flow, const clang::VarDecl &variable) {
    const clang::QualType type = variable.getType();
    if (!kinds.tracked(type) || variable.getInit() == nullptr ||
        (kinds.threadRules && !threadLocal(variable)))
      return;
    const Value value = held(flow, type, variable.getInit());
    for (const Loan &loan : value.loans) {
      const bool global = loan.root.kind == RootKind::Global;
      // (A default member initializer that names another member.)
      if (loan.root.kind == RootKind::This)
        continue;
      if (global && !ofThread(loan) &&
          (loan.root.base == nullptr || loan.depth == 0))
        continue;
      error(variable.getLocation(), rule::Escape,
            "'" + variable.getNameAsString() + "' would keep a borrow of " +
                nameOf(loan.root) +
                (global ? ", which may change or end before it"
                        : ", which ends before it"),
            variable.getLocation(),
            "keep a copy that owns its data ('std::string', a container)");
      return;
    }
  }

  /// An object of `type` may hold a reference to one of `record`, or a
  /// pointer. (What a lambda does with the object it is given a call for, its
  /// own rule says.)
  [[nodiscard]] bool refersTo(clang::QualType type,
                              const clang::CXXRecordDecl &record) {
    llvm::SmallVector<clang::QualType, 4> named;
    return !type.isNull() && kinds.pointees(type, named) &&
           llvm::any_of(named, [&](clang::QualType pointee) {
             const clang::CXXRecordDecl *of = pointee->getAsCXXRecordDecl();
             return of != nullptr &&
                    (of->getCanonicalDecl() == record.getCanonicalDecl() ||
                     (record.hasDefinition() && of->hasDefinition() &&
                      record.isDerivedFrom(of)));
           });
  }

  /// A container whose elements, of a class the program wrote, a call makes
  /// from what it is given (`nodes.emplace_back(this)`).
  [[nodiscard]] static bool makesOfProgram(clang::QualType type) {
    const auto *made =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type->getAsCXXRecordDecl());
    return made != nullptr && isLibrary(*made) &&
           llvm::any_of(CxxKinds::typeArguments(*made),
                        [](clang::QualType argument) {
                          const auto *record = argument->getAsCXXRecordDecl();
                          return record != nullptr && !isLibrary(*record);
                        });
  }

  /// Amendment 100: `into`, a member of this function's object, hides that it
  /// keeps a view of type `given`: one that erases what it holds, in a class
  /// that nothing else says borrows (or a callable, which `keepsSomewhere`
  /// says keeps none).
  [[nodiscard]] bool hidesKept(clang::QualType into, clang::QualType given) {
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&enclosing());
    if (method == nullptr || into.isNull() || given->isReferenceType() ||
        !kinds.pureView(given) || kinds.erased(given) || kinds.view(into))
      return false;
    const clang::QualType object = ast.getCanonicalTagType(method->getParent());
    // Amendment 126: or a polymorphic object, whose class it hides.
    if (!kinds.holdsErased(into))
      return onlyPolymorphic(into) && !kinds.view(object);
    return !kinds.tracked(object) || (CxxKinds::anyCallable(into) &&
                                      !kinds.keepsSomewhere(object, given));
  }

  /// Amendment 119: this function is a constructor, and its caller cannot tell
  /// from the class (`madeKeeps`) or the parameter that the object it makes
  /// borrows what `parameter`, a reference, names.
  [[nodiscard]] bool hidesGiven(const clang::ParmVarDecl &parameter) {
    const auto *made = llvm::dyn_cast<clang::CXXConstructorDecl>(&function);
    if (made == nullptr || !made->isUserProvided() || keeps(&parameter) ||
        parameter.hasAttr<clang::LifetimeBoundAttr>())
      return false;
    // (One that is marked says what the object borrows.)
    return llvm::any_of(made->parameters(),
                        [](const clang::ParmVarDecl *each) {
                          return each->hasAttr<clang::LifetimeBoundAttr>();
                        }) ||
           !kinds.mayBorrow(made->getParent(),
                            parameter.getType()->getPointeeType());
  }

  /// The class of an object, `*this` or a parameter's, that is changed through
  /// `target` and hides that it holds borrows; null for none.
  [[nodiscard]] const clang::CXXRecordDecl *hidesIn(const Value &target) {
    for (const Loan &loan : target.loans) {
      const clang::CXXRecordDecl *record = nullptr;
      if (loan.root.kind == RootKind::This) {
        if (const auto *method =
                llvm::dyn_cast<clang::CXXMethodDecl>(&enclosing()))
          record = method->getParent();
      } else if (const auto *parameter =
                     llvm::dyn_cast_or_null<clang::ParmVarDecl>(
                         loan.root.variable());
                 parameter != nullptr && ownLocal(*parameter) &&
                 CxxKinds::pointerLike(parameter->getType())) {
        record = parameter->getType()->getPointeeType()->getAsCXXRecordDecl();
      }
      if (kinds.hidesBorrows(record))
        return record->getDefinition();
    }
    return nullptr;
  }

  /// §7: a view stored where it outlives the function's locals, or in the
  /// object it points into. `into`: the type of what it is stored in.
  /// `pointer`: it is stored as a plain pointer, which the rule of kept
  /// addresses reads (RFC 0048 §4).
  /// `by`: a call of it may store the view, by the types of what it is given.
  void storedOutside(const Value &target, const Value &source,
                     clang::SourceLocation at, const std::string &where,
                     bool viewTarget, clang::QualType into,
                     const std::string &fix = {}, bool pointer = false,
                     const clang::FunctionDecl *by = nullptr) {
    noteStored(source, at, &target);
    // (Nothing in the line says that anything is stored.)
    const std::string why =
        by == nullptr || by->hasBody() || isLibrary(*by) || !by->getDeclName()
            ? ""
            : "'" + by->getNameAsString() +
                  "' may store it, by the types of what it is given, and its "
                  "body is not in this file: ";
    // RFC 0045, amendment 22: a pointer in a struct (`t = Text{&*name}`) is
    // kept as a plain one is.
    if (!viewTarget && !pointer &&
        (writtenAs == nullptr || !target.loans.empty()))
      if (llvm::SmallVector<clang::QualType, 4> named;
          kinds.pointees(into, named)) {
        Value within = source;
        llvm::erase_if(within.loans,
                       [](const Loan &loan) { return loan.depth == 0; });
        if (llvm::any_of(named, [&](clang::QualType pointee) {
              return switchingStore(within, at, where, pointee);
            }))
          return;
      }
    const bool toThis = llvm::any_of(target.loans, [](const Loan &loan) {
      return loan.root.kind == RootKind::This;
    });
    // RFC 0053 §5, amendment 82: the object itself, in a member of its own
    // that has a reference to it: what it does through that ends borrows of
    // the object's parts that no function sees end. (A thread's is RFC 0046's
    // to say; a class other objects keep pointers to owns nothing such a
    // borrow points into, RFC 0047.)
    if (viewTarget && !pointer && toThis && !kinds.holdsThread(into) &&
        !CxxKinds::future(into) &&
        llvm::any_of(source.loans, [&](const Loan &loan) {
          return loan.root.kind == RootKind::This && !loan.root.beyond &&
                 loan.root.field == nullptr && loan.depth == 0;
        }))
      if (const auto *method =
              llvm::dyn_cast<clang::CXXMethodDecl>(&enclosing());
          method != nullptr && !CxxKinds::aliased(method->getParent()) &&
          refersTo(into, *method->getParent())) {
        error(at, rule::Escape,
              where + " would hold a reference to the object it is a part of",
              at,
              "give the object to the call that uses it, as an argument ('" +
                  method->getParent()->getNameAsString() +
                  " &'), not to what the object keeps");
        return;
      }
    // RFC 0053 §5: what another parameter refers to (an out parameter).
    const auto intoParameter = [&](const clang::ParmVarDecl *parameter) {
      return llvm::any_of(target.loans, [&](const Loan &loan) {
        const auto *into =
            llvm::dyn_cast_or_null<clang::ParmVarDecl>(loan.root.variable());
        return into != nullptr && into != parameter &&
               CxxKinds::pointerLike(into->getType());
      });
    };
    for (const Loan &loan : source.loans) {
      if (loan.root.kind == RootKind::Guard) {
        if (besideList(loan, target, into))
          continue;
        error(at, rule::Escape,
              "a borrow of a locked member is stored in " + where +
                  ", which outlives the lock " + nameOf(loan.root),
              at, why + "store a copy: values leave a lock by copy or by move");
        return;
      }
      // Amendment 50: a list that no one says the lock guards.
      if (const auto *under = llvm::find_if(target.loans,
                                            [&](const Loan &place) {
                                              return place.root.kind ==
                                                         RootKind::Guard &&
                                                     keepsPositions(place.root);
                                            });
          under != target.loans.end() && loan.root.field != under->root.field &&
          llvm::none_of(source.loans, [](const Loan &each) {
            return each.root.kind == RootKind::Guard;
          })) {
        error(at, rule::ThreadShare,
              where + " would keep an iterator into a list that the lock " +
                  nameOf(under->root) + " does not guard",
              at,
              "store in it only iterators taken, under the same lock, from a "
              "list that is a member of the class");
        return;
      }
      if (ofThread(loan)) {
        error(at, rule::Escape,
              "a borrow of " + threadsName(loan) + " is stored in " + where +
                  ", which may outlive the thread or see it change",
              at, why + "store a copy that owns its data");
        return;
      }
      if (localRoot(loan.root)) {
        error(at, rule::Escape,
              "a borrow of " + nameOf(loan.root) + " is stored in " + where +
                  ", which outlives it",
              at,
              why + (!fix.empty()
                         ? fix
                         : "store a copy that owns its data, or take " +
                               nameOf(loan.root) +
                               " as a parameter so that the caller "
                               "keeps it"));
        return;
      }
      const auto *parameter =
          llvm::dyn_cast_or_null<clang::ParmVarDecl>(loan.root.variable());
      // §7, received: a callable handed in a type that hides what it
      // captured may hold borrows of the caller's locals.
      if (keepsReceived(loan, at, where))
        return;
      // Amendment 100: a view given, in what hides what it holds: no caller
      // sees that the object keeps it. (A constructor may be run by a function
      // of the library, `std::make_unique`, whose parameters say nothing.)
      // Amendment 116: the function says that it keeps nothing of its object.
      if (const auto *method =
              llvm::dyn_cast<clang::CXXMethodDecl>(&enclosing());
          method != nullptr && loan.root.kind == RootKind::This &&
          !loan.root.beyond && intoParameter(nullptr) &&
          CxxKinds::lendsObject(*method)) {
        error(at, rule::Escape,
              where + " would keep a borrow of " +
                  (loan.root.field == nullptr ? "this object"
                                              : nameOf(loan.root)) +
                  ", and '" + method->getNameAsString() +
                  "' says that it keeps none (WEAVEC_BORROWED)",
              at,
              "store a copy that owns its data; or leave WEAVEC_BORROWED out "
              "after the parameter list, so that callers see that the object "
              "is borrowed");
        return;
      }
      if (const bool made = llvm::isa<clang::CXXConstructorDecl>(&function);
          parameter != nullptr && toThis && ownLocal(*parameter) &&
          hidesKept(into, parameter->getType()) &&
          !(made ? onlyPolymorphic(into) &&
                       parameter->hasAttr<clang::LifetimeBoundAttr>()
                 : keeps(parameter))) {
        std::string say = "declare the parameter WEAVEC_ESCAPES, so that "
                          "callers see that what they pass is kept";
        if (made)
          say = onlyPolymorphic(into)
                    ? "declare the parameter WEAVEC_LIFETIMEBOUND (after its "
                      "name), so that callers see that the object borrows what "
                      "they pass"
                    : "keep the view in a member of its own, which the type of "
                      "the object shows";
        error(at, rule::Escape,
              where + " would keep a borrow of the parameter " +
                  nameOf(loan.root) + ", which its type does not show",
              at, "store a copy that owns its data, or " + say);
        return;
      }
      // Amendment 126: the same for what another parameter refers to: the
      // caller holds what is marked, and nothing else.
      if (parameter != nullptr && ownLocal(*parameter) && !into.isNull() &&
          onlyPolymorphic(into) && intoParameter(parameter) &&
          !parameter->getType()->isReferenceType() &&
          kinds.pureView(parameter->getType()) &&
          !leadsToObjects(parameter->getType()) && !keeps(parameter)) {
        error(at, rule::Escape,
              where + " would keep a borrow of the parameter " +
                  nameOf(loan.root) + ", which its type does not show",
              at,
              "store a copy that owns its data, or declare the parameter "
              "WEAVEC_ESCAPES, so that callers see that what they pass is "
              "kept");
        return;
      }
      // Amendment 113: a class whose parts another file defines.
      if (const clang::CXXRecordDecl *hides = hidesIn(target);
          hides != nullptr && parameter != nullptr && ownLocal(*parameter) &&
          !keeps(parameter) &&
          parameter->getType().getNonReferenceType()->getAsCXXRecordDecl() !=
              hides) {
        if (emit)
          kinds.want(at, {.kind = Want::Kind::Escapes,
                          .declaration = parameter,
                          .expression = nullptr,
                          .keeper = nullptr,
                          .subjects = {}});
        error(at, rule::Escape,
              where + " would keep a borrow of the parameter " +
                  nameOf(loan.root) + ", and a file that uses '" +
                  hides->getNameAsString() + "' does not see what it holds",
              at,
              "declare the parameter WEAVEC_ESCAPES, so that callers see that "
              "what they pass is kept; or store a copy that owns its data");
        return;
      }
      // What a function gives a lambda, no caller sees kept in a member of
      // the object the lambda captured.
      if (viewTarget && toThis && writtenAs != nullptr &&
          parameter != nullptr && ownLocal(*parameter)) {
        error(at, rule::Escape,
              where + " would keep a borrow of the parameter " +
                  nameOf(loan.root) + ", which is lent for the call only",
              at,
              "store a copy that owns its data, or an index; or let the "
              "lambda return it and store it outside");
        return;
      }
      // In the function's own view member, any parameter it borrowed; in
      // what another object keeps, one that could be a temporary.
      const bool lent =
          parameter != nullptr && parameter->getType()->isReferenceType();
      if (lent && toThis && !loan.root.beyond &&
          (viewTarget || (!into.isNull() && onlyPolymorphic(into))) &&
          ownLocal(*parameter) && hidesGiven(*parameter)) {
        error(at, rule::Escape,
              where + " would keep a borrow of the parameter " +
                  nameOf(loan.root) +
                  ", which the type of the object does not show",
              at,
              "declare the parameter WEAVEC_LIFETIMEBOUND (after its name), so "
              "that callers see that the object borrows what they pass; or "
              "keep the reference in a member of its own");
        return;
      }
      if (viewTarget && lent && !loan.root.beyond && ownLocal(*parameter) &&
          intoParameter(parameter) &&
          !hasAnnotation(annotationsOf(parameter->getType(), ast),
                         EscapesAnnotation)) {
        error(at, rule::Escape,
              where + " would keep a borrow of the parameter " +
                  nameOf(loan.root) + ", which is lent for the call only",
              at,
              "declare the parameter WEAVEC_ESCAPES (after its '&'), so that "
              "callers see that what they pass is kept; or return the view");
        return;
      }
      if (viewTarget && lent && !loan.root.beyond &&
          (toThis ||
           parameter->getType()->getPointeeType().isConstQualified()) &&
          ownLocal(*parameter) &&
          !hasAnnotation(annotationsOf(parameter->getType(), ast),
                         EscapesAnnotation) &&
          !llvm::isa<clang::CXXConstructorDecl>(&function)) {
        error(at, rule::Escape,
              where + " would keep a borrow of the parameter " +
                  nameOf(loan.root) + ", which is lent for the call only",
              at,
              "take a view of what is kept (a 'std::string_view', a "
              "'std::span', a pointer), so that callers see it; declare the "
              "parameter WEAVEC_ESCAPES (after its '&'); or bind it in the "
              "constructor");
        return;
      }
      // (What a constructor puts in its object is the object's borrow, which
      // the caller follows.)
      if (!viewTarget && !pointer &&
          (parameter == nullptr || !toThis ||
           !llvm::isa<clang::CXXConstructorDecl>(&function)) &&
          keptInside(loan, parameter, target, into, at, where))
        return;
    }
  }

  /// RFC 0046, amendment 50: `loan`, an iterator of a list or a tree that a
  /// lock guards, is stored in `target`, a member that the same lock guards and
  /// that keeps only such iterators (of `type`): it stays with its element, and
  /// is used under the lock.
  [[nodiscard]] bool besideList(const Loan &loan, const Value &target,
                                clang::QualType type) {
    if (loan.root.field == nullptr || loan.depth != 1 || loan.root.beyond ||
        target.reference)
      return false;
    // (The place is of the object, and of what the guard gives.)
    const auto *under = llvm::find_if(target.loans, [&](const Loan &into) {
      return into.root.kind == RootKind::Guard && !into.root.beyond &&
             into.root.base == loan.root.base && into.root.field != nullptr &&
             into.root.field != loan.root.field;
    });
    if (under == target.loans.end() ||
        !llvm::all_of(target.loans, [&](const Loan &into) {
          return into.root.field == under->root.field && !into.root.beyond;
        }))
      return false;
    CxxKinds::Iterators iterators;
    kinds.listPositions(loan.root.field->getType(), iterators);
    return !iterators.empty() && kinds.keepsOnly(type, iterators);
  }

  /// Amendment 50: `field`, a list, has a member beside it that keeps its
  /// iterators.
  [[nodiscard]] bool positionsKept(const clang::FieldDecl &field,
                                   const LockedClass &info) {
    CxxKinds::Iterators iterators;
    kinds.listPositions(field.getType(), iterators);
    return !iterators.empty() &&
           llvm::any_of(info.locked, [&](const clang::FieldDecl *beside) {
             return beside != &field &&
                    !kinds.sendableMember(beside->getType());
           });
  }

  /// The elements of the list `member` names may go to another list alive
  /// where it is used so: it is moved, given to a function that may change
  /// it, or called to exchange its elements or to take one out.
  [[nodiscard]] bool mayGiveElements(const clang::MemberExpr &member) {
    if (constUse(&member))
      return false;
    const clang::Stmt *child = &member;
    const clang::Stmt *up = parents.getParent(child);
    while (llvm::isa_and_nonnull<clang::ParenExpr, clang::ImplicitCastExpr>(up))
      up = parents.getParent(child = up);
    if (const auto *access = llvm::dyn_cast_or_null<clang::MemberExpr>(up)) {
      const auto *called =
          llvm::dyn_cast<clang::CXXMethodDecl>(access->getMemberDecl());
      if (called == nullptr)
        return true;
      const clang::CXXRecordDecl *list = called->getParent();
      // (`swap(other)`; `extract(it)`, whose result owns the element.)
      return (called->getNumParams() == 1 &&
              called->getParamDecl(0)->getType()->isLValueReferenceType() &&
              !called->getParamDecl(0)
                   ->getType()
                   ->getPointeeType()
                   .isConstQualified() &&
              called->getParamDecl(0)
                      ->getType()
                      ->getPointeeType()
                      ->getAsCXXRecordDecl() == list) ||
             (called->getReturnType()->isRecordType() &&
              kinds.holdsOwners(called->getReturnType()));
    }
    if (const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(up)) {
      const auto *op = llvm::dyn_cast<clang::CXXOperatorCallExpr>(call);
      if (op != nullptr && op->getNumArgs() > 0 && op->getArg(0) == child &&
          llvm::isa_and_nonnull<clang::CXXMethodDecl>(op->getDirectCallee()))
        return false;
      // (`items_.splice(items_.begin(), items_, it)`.)
      const auto *own = llvm::dyn_cast<clang::CXXMemberCallExpr>(call);
      const auto *on =
          own == nullptr
              ? nullptr
              : llvm::dyn_cast_or_null<clang::MemberExpr>(
                    own->getImplicitObjectArgument()->IgnoreParenImpCasts());
      return on == nullptr || on->getMemberDecl() != member.getMemberDecl() ||
             lockedObject(on->getBase()) != lockedObject(member.getBase());
    }
    // (The range of a loop.)
    const auto *declared = llvm::dyn_cast_or_null<clang::DeclStmt>(up);
    return declared == nullptr || !declared->isSingleDecl() ||
           !llvm::cast<clang::NamedDecl>(declared->getSingleDecl())
                ->isImplicit();
  }

  /// §7, RFC 0053 amendment 59: a view stored in the object it points into,
  /// which leaves it behind when it is moved or returned. (An iterator of a
  /// list or a tree is in an element's own block, which goes along; one the
  /// object keeps when the element is released is a reference, RFC 0058.)
  /// `type` is the type of what the view is stored in. (A local that points
  /// into itself holds the borrow, which ends where the local changes or
  /// moves, and is not returned.)
  bool pointsIntoItself(const Value &target, const Value &source,
                        clang::QualType type, clang::SourceLocation at,
                        const std::string &where) {
    for (const Loan &loan : source.loans) {
      // (Nor does a callable the object keeps in a member of its own, where no
      // copy or move of the object takes it.)
      if (loan.root.beyond || staysInOwn(target, loan) ||
          (localRoot(loan.root) &&
           !llvm::isa_and_nonnull<clang::ParmVarDecl>(loan.root.variable())) ||
          (loan.root.field == nullptr && loan.depth == 0) ||
          llvm::none_of(target.loans, [&](const Loan &into) {
            return into.root.kind == loan.root.kind &&
                   into.root.base == loan.root.base && !into.root.beyond;
          }))
        continue;
      if (loan.depth == 1) {
        CxxKinds::Iterators iterators;
        if (loan.root.field != nullptr)
          kinds.nodeIterators(loan.root.field->getType(), iterators);
        else if (const clang::VarDecl *variable = loan.root.variable())
          kinds.nodeIterators(variable->getType().getNonReferenceType(),
                              iterators);
        else if (loan.root.kind == RootKind::This && thisClass() != nullptr)
          // (`last_ = find(name)`: of whichever of its members it is.)
          kinds.nodeIterators(ast.getCanonicalTagType(thisClass()), iterators);
        if (!iterators.empty() && kinds.keepsOnly(type, iterators))
          continue;
      }
      const clang::FieldDecl *keeper = keeperIn(target);
      std::string why;
      if (keeper != nullptr && !source.shared && staysWith(*keeper, loan, why))
        continue;
      if (!emit)
        return true;
      const bool pins = why == OnlyCopies;
      if (pins || why == NothingHelps)
        why.clear();
      error(at, rule::Escape,
            where + " would point into " + nameOf(loan.root) +
                ", a part of the same object",
            at,
            pins ? kinds.pin(*thisClass(), at, /*inside=*/true)
                 : besideNote(loan, type, where) +
                       (why.empty() ? why : "; or, to keep the view, " + why));
      return true;
    }
    return false;
  }

  /// Amendment 86: the local that `made`, an initializer or what is returned,
  /// moves part by part: `Table result = std::move(table);`, `return table;`.
  [[nodiscard]] const clang::VarDecl *movedWhole(const clang::Expr *made) {
    const auto *construct =
        llvm::dyn_cast_or_null<clang::CXXConstructExpr>(strip(made));
    const clang::VarDecl *variable =
        construct != nullptr &&
                construct->getConstructor()->isMoveConstructor() &&
                kinds.movesParts(construct->getType())
            ? movedName(construct)
            : nullptr;
    return variable != nullptr && !variable->getType()->isReferenceType() &&
                   clang::ASTContext::hasSameUnqualifiedType(
                       variable->getType(), construct->getType())
               ? variable->getCanonicalDecl()
               : nullptr;
  }

  /// `loan` is an iterator that `object`, of `type`, holds into one of its own
  /// lists or trees: it stays good when the object is moved.
  [[nodiscard]] bool goesAlong(const Loan &loan, const clang::VarDecl &object,
                               clang::QualType type) {
    if (loan.root.variable() != &object || loan.root.beyond || loan.depth != 1)
      return false;
    CxxKinds::Iterators iterators;
    kinds.nodeIterators(loan.root.field != nullptr ? loan.root.field->getType()
                                                   : object.getType(),
                        iterators);
    return !iterators.empty() && kinds.keepsOnly(type, iterators);
  }

  /// The one member of the object that `target` is, or is in.
  [[nodiscard]] static const clang::FieldDecl *keeperIn(const Value &target) {
    const clang::FieldDecl *keeper =
        target.loans.empty() ? nullptr : target.loans.front().root.field;
    return llvm::all_of(
               target.loans,
               [&](const Loan &loan) { return loan.root.field == keeper; })
               ? keeper
               : nullptr;
  }

  /// RFC 0053, amendment 84: a view at `loan`, in a member of `*this`, that
  /// `keeper`, another member, keeps is good as long as the object is: nothing
  /// copies or moves the object, no function of the class changes what the
  /// view points into while `keeper` holds one, and none lets a view out of
  /// `keeper`, or lets others change the member. `why`: what would have to be
  /// different, if that is one thing the program can do, or `OnlyCopies`, or
  /// `NothingHelps`.
  [[nodiscard]] bool staysWith(const clang::FieldDecl &keeper, const Loan &loan,
                               std::string &why) {
    why = NothingHelps;
    const clang::FieldDecl *owner = loan.root.field;
    const clang::CXXRecordDecl *record = thisClass();
    if (!emit || writtenAs != nullptr || record == nullptr ||
        owner == nullptr || owner == &keeper ||
        loan.root.kind != RootKind::This || loan.root.except != nullptr ||
        owner->getParent() != keeper.getParent() ||
        record->getCanonicalDecl() !=
            llvm::cast<clang::CXXRecordDecl>(owner->getParent())
                ->getCanonicalDecl())
      return false;
    if (kinds.callees == nullptr)
      kinds.callees = std::make_shared<CalleeFacts>();
    const auto key = std::make_tuple(&keeper, owner, loan.depth,
                                     static_cast<unsigned>(loan.apart));
    if (const auto found = kinds.callees->kept.find(key);
        found != kinds.callees->kept.end()) {
      why = found->second.second;
      return found->second.first;
    }
    const bool copied = !CxxKinds::pinned(record);
    if (copied && !CxxKinds::mayPin(*record))
      why = "let nothing copy or move a '" + record->getNameAsString() +
            "' ('" + CxxKinds::deletedCopies(*record) + "')";
    else
      why = whyNot(*record, keeper, *owner, loan);
    const bool stays = !copied && why.empty();
    if (copied && why.empty())
      why = OnlyCopies;
    kinds.callees->kept[key] = {stays, why};
    return stays;
  }
  static constexpr llvm::StringLiteral NothingHelps = "-";
  static constexpr llvm::StringLiteral OnlyCopies = "+";

  /// What of the class keeps `staysWith` from being true; empty if nothing.
  [[nodiscard]] std::string whyNot(const clang::CXXRecordDecl &record,
                                   const clang::FieldDecl &keeper,
                                   const clang::FieldDecl &owner,
                                   const Loan &loan) {
    const std::string kept = "'" + keeper.getNameAsString() + "'";
    const std::string owns = "'" + owner.getNameAsString() + "'";
    if (!kinds.plainViews(keeper.getType()) ||
        !kinds.endsPlainly(keeper.getType()) || keeper.isMutable() ||
        owner.isMutable() || kinds.mutableOwners(owner.getType()) ||
        CxxKinds::aliased(&record) || kinds.lockedClass(record).lock != nullptr)
      return NothingHelps.str();
    // (Another member through which a function could change the owner.)
    for (const clang::FieldDecl *field : record.fields())
      if (field != &owner && field != &keeper &&
          kinds.tracked(field->getType()) &&
          kinds.writesThrough(field->getType()) &&
          (field->getType()->getAsCXXRecordDecl() == nullptr ||
           kinds.mayBorrow(field->getType()->getAsCXXRecordDecl(),
                           owner.getType())))
        return NothingHelps.str();
    if (keeper.getFieldIndex() < owner.getFieldIndex() &&
        keeper.hasInClassInitializer() &&
        !makesEmpty(keeper.getInClassInitializer()))
      return "declare " + owns + " before " + kept;
    if (owner.getAccess() != clang::AS_private ||
        keeper.getAccess() != clang::AS_private)
      return "make " + owns + " and " + kept + " private";
    if (record.hasFriends())
      return "let the class have no friends";
    std::string why;
    for (const clang::Decl *declared : record.decls())
      if (why = whyNotBy(declared, record, keeper, owner, loan); !why.empty())
        return why;
    return {};
  }

  /// `whyNot`, for what `declared`, a member of the class, does.
  [[nodiscard]] std::string whyNotBy(const clang::Decl *declared,
                                     const clang::CXXRecordDecl &record,
                                     const clang::FieldDecl &keeper,
                                     const clang::FieldDecl &owner,
                                     const Loan &loan) {
    const std::string kept = "'" + keeper.getNameAsString() + "'";
    const std::string owns = "'" + owner.getNameAsString() + "'";
    const auto *generic = llvm::dyn_cast<clang::FunctionTemplateDecl>(declared);
    if (generic != nullptr)
      declared = generic->getTemplatedDecl();
    if (const auto *nested = llvm::dyn_cast<clang::CXXRecordDecl>(declared);
        nested != nullptr && !nested->isImplicit() &&
        mentions(*nested, keeper, owner))
      return "let no class in '" + record.getNameAsString() + "' use " + owns +
             " or " + kept;
    const auto *written = llvm::dyn_cast<clang::FunctionDecl>(declared);
    if (written == nullptr || written->isImplicit() || written->isDeleted() ||
        written->isDefaulted() || written->isPureVirtual())
      return {};
    const std::string name = called(written);
    const clang::FunctionDecl *defined = nullptr;
    const clang::Stmt *text = written->getBody(defined);
    if (generic != nullptr || text == nullptr) {
      // (Another unit may make another function of a template.)
      const clang::FunctionDecl *pattern =
          generic != nullptr ? written
                             : written->getTemplateInstantiationPattern();
      if (pattern == nullptr || pattern->getBody(defined) == nullptr)
        return "define " + name +
               " in this file, where its body shows "
               "that it does not change " +
               owns;
      if (mentions(*defined, keeper, owner))
        return "use " + owns + " and " + kept + " in no template: " + name;
      return {};
    }
    if (reachesOthers(*defined, record, keeper, owner))
      return "use " + owns + " and " + kept + " of no other object, as in " +
             name;
    const std::optional<MemberFacts> facts = factsOf(*defined);
    if (!facts.has_value())
      return NothingHelps.str();
    for (const MemberFacts::Change &change : facts->changes)
      if (!change.byOwn && loan.root.overlaps(change.object.root) &&
          (change.object.root.field != nullptr || !lasting(loan)) &&
          change.ends != Ends::Iterators &&
          ended(loan, change.object, change.ends) &&
          !llvm::is_contained(change.empty, &keeper))
        return (llvm::Twine("empty ") + kept + " before " + name + " changes " +
                owns)
            .str();
    if (facts->hides)
      return NothingHelps.str();
    const auto parts = [&](const Loan &out) {
      // (The address of the object is nobody's way to a private member.)
      return (out.root.field == nullptr || out.root.field == &owner ||
              out.root.field == &keeper) &&
             (out.root.beyond || out.root.field != nullptr || out.depth != 0);
    };
    const auto isOwner = [&](const Loan &out) {
      return !out.root.beyond && out.root.field == &owner;
    };
    for (const Loan &out : facts->leaves) {
      if (!parts(out))
        continue;
      return "let " + name + " store no view of " +
             (isOwner(out) ? owns : kept) + " outside the object";
    }
    // (A caller reads from the type of a view that is returned that it
    // may point into the object, whose own functions keep it good.)
    const clang::QualType result = defined->getReturnType();
    const bool writes = kinds.writesThrough(result) ||
                        (CxxKinds::pointerLike(result) &&
                         !result->getPointeeType().isConstQualified());
    for (const Loan &out : facts->given) {
      if (!parts(out))
        continue;
      if (isOwner(out) && writes)
        return (llvm::Twine("let ") + name + " give out no way to change " +
                owns)
            .str();
      if (!isOwner(out) &&
          !(kinds.plainViews(result) && seenBorrowed(result, record)))
        return (llvm::Twine("let ") + name + " return no part of " + kept)
            .str();
    }
    return {};
  }

  /// Whether a caller that reads a result of `type` by its type (`result`)
  /// has it point into an object of `record`.
  [[nodiscard]] bool seenBorrowed(clang::QualType type,
                                  const clang::CXXRecordDecl &record) {
    const clang::QualType object = ast.getCanonicalTagType(&record);
    if (CxxKinds::pointerLike(type))
      return kinds.reaches(object, type->getPointeeType());
    const clang::CXXRecordDecl *made = type->getAsCXXRecordDecl();
    return made != nullptr && kinds.mayBorrow(made, object);
  }

  /// The body of `declared` names one of the two members, or a member of that
  /// name of an object whose class is not known.
  [[nodiscard]] static bool mentions(const clang::Decl &declared,
                                     const clang::FieldDecl &one,
                                     const clang::FieldDecl &other) {
    return named(declared, one, other,
                 [](const clang::Expr *) { return true; });
  }

  /// The function `defined` names one of the two members of an object that is
  /// not `*this`, or takes one's address as a member of any.
  [[nodiscard]] static bool reachesOthers(const clang::FunctionDecl &defined,
                                          const clang::CXXRecordDecl &record,
                                          const clang::FieldDecl &one,
                                          const clang::FieldDecl &other) {
    return named(defined, one, other, [&](const clang::Expr *base) {
      return base == nullptr ||
             !llvm::isa<clang::CXXThisExpr>(base->IgnoreParenImpCasts()) ||
             base->getType()->getPointeeType()->getAsCXXRecordDecl() ==
                 nullptr ||
             base->getType()
                     ->getPointeeType()
                     ->getAsCXXRecordDecl()
                     ->getCanonicalDecl() != record.getCanonicalDecl();
    });
  }

  // NOLINTBEGIN(bugprone-derived-method-shadowing-base-method): the visitor
  // calls the most derived.
  /// Some use of one of the two members in `declared` is `wanted`, asked with
  /// what it is a member of (null: none, or not seen).
  [[nodiscard]] static bool
  named(const clang::Decl &declared, const clang::FieldDecl &one,
        const clang::FieldDecl &other,
        llvm::function_ref<bool(const clang::Expr *)> wanted) {
    struct Finder : clang::RecursiveASTVisitor<Finder> {
      const clang::FieldDecl &one;
      const clang::FieldDecl &other;
      llvm::function_ref<bool(const clang::Expr *)> wanted;
      bool found = false;
      Finder(const clang::FieldDecl &one, const clang::FieldDecl &other,
             llvm::function_ref<bool(const clang::Expr *)> wanted)
          : one(one), other(other), wanted(wanted) {}
      [[nodiscard]] static bool shouldVisitTemplateInstantiations() {
        return true;
      }
      [[nodiscard]] static bool shouldVisitImplicitCode() { return true; }
      [[nodiscard]] bool is(clang::DeclarationName name) const {
        return name == one.getDeclName() || name == other.getDeclName();
      }
      bool VisitMemberExpr(clang::MemberExpr *member) {
        if (llvm::isa<clang::FieldDecl>(member->getMemberDecl()) &&
            is(member->getMemberDecl()->getDeclName()))
          found |= wanted(member->getBase());
        return !found;
      }
      bool VisitDeclRefExpr(clang::DeclRefExpr *reference) {
        if (llvm::isa<clang::FieldDecl>(reference->getDecl()) &&
            is(reference->getDecl()->getDeclName()))
          found |= wanted(nullptr);
        return !found;
      }
      bool VisitCXXDependentScopeMemberExpr(
          clang::CXXDependentScopeMemberExpr *member) {
        if (is(member->getMember()))
          found |= wanted(nullptr);
        return !found;
      }
      // (Every member of an object of the class.)
      bool VisitDecompositionDecl(clang::DecompositionDecl *bound) {
        const clang::CXXRecordDecl *record =
            bound->getType().getNonReferenceType()->getAsCXXRecordDecl();
        if (record != nullptr &&
            record->getCanonicalDecl() ==
                llvm::cast<clang::CXXRecordDecl>(one.getParent())
                    ->getCanonicalDecl())
          found |= wanted(nullptr);
        return !found;
      }
    };
    Finder finder(one, other, wanted);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    finder.TraverseDecl(const_cast<clang::Decl *>(&declared));
    return finder.found;
  }
  // NOLINTEND(bugprone-derived-method-shadowing-base-method)

  /// RFC 0048, amendment 21: a struct, or a container, with a pointer into
  /// the bytes of what a parameter or `this` refers to is stored in `where`,
  /// which outlives the call: its address is kept (RFC 0048 §4 finds one
  /// that is stored as a pointer). In a lambda, what it stores in a variable
  /// it captured by reference, or in what its caller gives it, is followed
  /// where it is called (RFC 0053, amendments 23 and 39); what it stores
  /// through `this`, or through a pointer it captured, is kept.
  bool keptInside(const Loan &loan, const clang::ParmVarDecl *parameter,
                  const Value &target, clang::QualType into,
                  clang::SourceLocation at, const std::string &where) {
    if (loan.root.beyond || staysInOwn(target, loan) ||
        kinds.keptAt.contains(kinds.lineOf(at)))
      return false;
    if (writtenAs != nullptr &&
        (target.loans.empty() ||
         llvm::any_of(target.loans, [&](const Loan &each) {
           const clang::VarDecl *variable = each.root.variable();
           return variable != nullptr &&
                  (ownLocal(*variable) ||
                   !variable->getType()->isPointerType());
         })))
      return false;
    const clang::FunctionDecl &keeping = enclosing();
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&keeping);
    clang::QualType type;
    if (loan.root.kind == RootKind::This && method != nullptr &&
        !keepsObject(*method))
      type = ast.getCanonicalTagType(method->getParent());
    else if (parameter != nullptr &&
             (ownLocal(*parameter) || writtenAs != nullptr) &&
             !keeps(parameter) && !keeping.isMain() &&
             (parameter->getType()->isReferenceType() ||
              parameter->getType()->isPointerType()))
      type = parameter->getType()->getPointeeType();
    else
      return false;
    if (CxxKinds::aliased(type->getAsCXXRecordDecl()) ||
        !kinds.ownBytes(loan.root.field != nullptr ? loan.root.field->getType()
                                                   : type,
                        loan.depth, into))
      return false;
    if (emit)
      kinds.want(
          at, {.kind = Want::Kind::Escapes,
               .declaration = parameter != nullptr
                                  ? static_cast<const clang::Decl *>(parameter)
                                  : &keeping,
               .expression = nullptr,
               .keeper = nullptr,
               .subjects = {}});
    error(at, rule::Escape,
          (parameter != nullptr
               ? "the address of '" + parameter->getNameAsString() + "'"
               : std::string("'this'")) +
              " is kept by " + where + ", and '" + keeping.getNameAsString() +
              "' only borrows it",
          at,
          parameter != nullptr
              ? "declare the parameter WEAVEC_ESCAPES (after its '*' or '&') "
                "if '" +
                    keeping.getNameAsString() +
                    "' keeps it; a caller's local then lives in typed memory"
              : "write WEAVEC_ESCAPES after the parameter list of '" +
                    keeping.getNameAsString() + "'");
    return true;
  }

  /// The function, or the one the lambda is written in.
  [[nodiscard]] const clang::FunctionDecl &enclosing() const {
    const clang::FunctionDecl *found = &function;
    while (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(found)) {
      const clang::DeclContext *outer = method->getParent()->isLambda()
                                            ? method->getParent()->getParent()
                                            : nullptr;
      while (outer != nullptr && !llvm::isa<clang::FunctionDecl>(outer))
        outer = outer->getParent();
      if (outer == nullptr)
        break;
      found = llvm::cast<clang::FunctionDecl>(outer);
    }
    return *found;
  }

  /// A member function that says it keeps its object, or of a class whose
  /// objects others keep.
  [[nodiscard]] bool keepsObject(const clang::CXXMethodDecl &method) const {
    return (CxxKinds::aliased(method.getParent()) &&
            !CxxKinds::lendsObject(method)) ||
           hasAnnotation(annotationsOf(method.getType(), ast),
                         EscapesAnnotation);
  }

  /// RFC 0049, amendment 26: what an object keeps in `where`, of `type`, in
  /// place of a view of its own part `part`: the note.
  [[nodiscard]] std::string besideNote(const Loan &loan, clang::QualType type,
                                       llvm::StringRef where) {
    const Root &part = loan.root;
    const std::string why =
        CxxKinds::pinned(thisClass())
            ? "a change of the object may release what the view is of: "
            : "an object that points into itself breaks when it is moved: ";
    where.consume_front("'");
    where.consume_front("this->");
    const std::string kept =
        "'" + where.str() + (where.ends_with("'") ? "" : "'");
    const clang::VarDecl *variable = part.variable();
    if (!type.isNull() && CxxKinds::anyCallable(type))
      return why + "capture by value what the callable needs, or give it the "
                   "object as a parameter";
    if (part.field == nullptr && variable == nullptr)
      return why + "keep an index, or a start and a size, in " + kept +
             " in place of the view";
    const std::string name = part.field != nullptr
                                 ? part.field->getNameAsString()
                                 : variable->getNameAsString();
    const clang::QualType owner =
        part.field != nullptr ? part.field->getType() : variable->getType();
    const clang::CXXRecordDecl *record =
        owner.getNonReferenceType()->getAsCXXRecordDecl();
    const std::string library =
        record == nullptr ? std::string() : CxxKinds::qualifiedName(*record);
    if (core::LibrarySpec::shipped().classMember(library, "strings", "c_str"))
      return why + "keep in " + kept +
             " where the text is ('std::size_t at, size;') and make the view "
             "when it is asked for ('std::string_view(" +
             name + ").substr(at, size)'), or keep a 'std::string', a copy";
    // (In the text of an element: `index[names.back()]`.)
    if (loan.depth >= 2 && CxxKinds::holdsString(owner))
      return why + "keep in " + kept +
             " a copy that owns its text ('std::string'), or the index or the "
             "key of the element of '" +
             name + "'";
    if (core::LibrarySpec::shipped().countOf(library, "data") ||
        owner->isArrayType()) {
      const bool one =
          !type.isNull() &&
          (type->isPointerType() || type->isReferenceType() ||
           iterator(type).has_value() || CxxKinds::pointerLike(type));
      return why +
             (one ? "keep an index in " + kept + ", and take '" + name +
                        "[index]' when it is asked for"
                  : "keep in " + kept +
                        " a start and a size, and make the view when it is "
                        "asked for ('std::span(" +
                        name + ").subspan(start, size)')");
    }
    // (An element with a block of its own: RFC 0053, amendment 59.)
    if (CxxKinds::Iterators iterators;
        kinds.nodeIterators(owner.getNonReferenceType(), iterators),
        !iterators.empty())
      return why + "keep an iterator of '" + name + "' in " + kept +
             ", whose element goes along, or a key to look up when it is "
             "asked for";
    return why + "keep a key in " + kept + ", and look it up in '" + name +
           "' when it is asked for, or keep a copy";
  }

  /// A lambda stores a borrow in a variable it captured, which is there
  /// after the call.
  void intoCapture(const clang::VarDecl &into, const Value &source,
                   clang::SourceLocation at) {
    if (!ownLocal(into))
      storedOutside({}, source, at, "'" + into.getNameAsString() + "'",
                    /*viewTarget=*/false, into.getType());
  }

  /// Whether a place is a global or a part of one.
  [[nodiscard]] static bool globalBase(const clang::Expr *expression) {
    while (expression != nullptr) {
      expression = expression->IgnoreParenImpCasts();
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(expression);
          member != nullptr && !member->isArrow())
        expression = member->getBase();
      else
        break;
    }
    return expression != nullptr && global(expression);
  }

  [[nodiscard]] static const clang::VarDecl *
  globalOf(const clang::Expr *expression) {
    while (expression != nullptr) {
      expression = expression->IgnoreParenImpCasts();
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(expression);
          member != nullptr && !member->isArrow())
        expression = member->getBase();
      else
        break;
    }
    const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(expression);
    return named == nullptr ? nullptr
                            : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
  }

  [[nodiscard]] static bool global(const clang::Expr *expression) {
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(expression->IgnoreParenImpCasts());
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    return variable != nullptr && !variable->hasLocalStorage();
  }

  [[nodiscard]] bool outside(const Value &objects) {
    return objects.reference ||
           llvm::any_of(objects.loans, [this](const Loan &loan) {
             return !localRoot(loan.root);
           });
  }

  /// RFC 0052 §5.1: what a lambda's body may change of the enclosing
  /// function's objects.
  struct Changes {
    llvm::SmallPtrSet<const clang::VarDecl *, 4> variables;
    /// Amendment 107: of a variable that is a struct of references, the ones
    /// it is changed through; null for all of it.
    std::map<const clang::VarDecl *,
             llvm::SmallPtrSet<const clang::FieldDecl *, 2>>
        through;
    void add(const clang::VarDecl *variable,
             const clang::FieldDecl *member = nullptr) {
      variables.insert(variable);
      through[variable].insert(member);
    }
    /// Members of `*this`, or all of it.
    llvm::SmallPtrSet<const clang::FieldDecl *, 4> members;
    bool self = false;
    /// All of it but the members whose callables may capture it, one of which
    /// the body calls (RFC 0053, amendment 83).
    bool others = false;
    /// What may change all of it: a function whose body the unit does not
    /// have.
    const clang::FunctionDecl *by = nullptr;
    /// The lambdas whose bodies were read.
    llvm::SmallPtrSet<const clang::LambdaExpr *, 4> read;
  };

  /// What the bodies of `lambda` change.
  void lambdaChanges(const clang::LambdaExpr &lambda, Changes &changed,
                     unsigned depth = 0) {
    if (changed.read.insert(&lambda).second)
      for (const clang::Stmt *instance : bodiesOf(lambda))
        lambdaChanges(instance, changed, depth);
  }

  /// RFC 0052 §5.1: what a lambda's body may change: what it changes,
  /// passes on to be changed, or writes through (a view, a reference or a
  /// pointer it captured, §4), and what a lambda it calls or passes on may
  /// change.
  void lambdaChanges(const clang::Stmt *statement, Changes &changed,
                     unsigned depth = 0) {
    if (statement == nullptr || depth > 8)
      return;
    if (const auto *expression = llvm::dyn_cast<clang::Expr>(statement);
        expression != nullptr &&
        llvm::isa<clang::CallExpr, clang::CXXConstructExpr>(expression)) {
      const Call call = describe(*expression);
      if (call.object != nullptr &&
          ((changing(call) && kinds.holdsOwners(objectType(call))) ||
           writesThroughObject(call) || runsOwn(call)) &&
          !noteFacts(call, changed)) {
        const bool before = changed.self;
        noteChanged(call.object, changed);
        if (changed.self && !before)
          changed.by = call.callee;
      }
      noteCalled(call, changed);
      const auto *plain = llvm::dyn_cast<clang::CallExpr>(expression);
      // (`std::as_const`; what `std::move` is given may be moved from.)
      const bool passes = plain != nullptr && passesThrough(*plain) &&
                          plain->getType().isConstQualified();
      for (const Call::Argument &argument : call.arguments) {
        if (passes)
          break;
        if (changedBy(call, argument) != Change::Nothing ||
            (!llvm::isa<clang::CXXConstructExpr>(expression) &&
             (call.callee == nullptr || !isLibrary(*call.callee)) &&
             writable(argument.expression->getType())))
          noteChanged(argument.expression, changed);
        for (const clang::LambdaExpr *inner : lambdasOf(argument.expression))
          lambdaChanges(*inner, changed, depth + 1);
        for (const clang::LambdaExpr *inner : keptIn(argument.expression))
          lambdaChanges(*inner, changed, depth + 1);
      }
      if (call.method != nullptr && call.object != nullptr &&
          call.method->getOverloadedOperator() == clang::OO_Call) {
        for (const clang::LambdaExpr *inner : lambdasOf(call.object))
          lambdaChanges(*inner, changed, depth + 1);
        for (const clang::LambdaExpr *inner : keptIn(call.object))
          lambdaChanges(*inner, changed, depth + 1);
      }
    }
    // (A local pointer or view that is given another place to name.)
    if (const auto *assignment =
            llvm::dyn_cast<clang::BinaryOperator>(statement);
        assignment != nullptr && assignment->getOpcode() == clang::BO_Assign &&
        writableTarget(assignment->getLHS()->getType()))
      noteChanged(assignment->getRHS(), changed);
    for (const clang::Stmt *child : statement->children())
      lambdaChanges(child, changed, depth);
  }

  /// RFC 0053, amendment 51: the members a member function called on `this`
  /// changes, where its body says (`evaluate(*operand)`, in a visitor that
  /// `evaluate` passes).
  [[nodiscard]] bool noteFacts(const Call &call, Changes &changed) {
    const clang::Expr *object = strip(call.object)->IgnoreParenImpCasts();
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(object);
        unary != nullptr && unary->getOpcode() == clang::UO_Deref)
      object = unary->getSubExpr()->IgnoreParenImpCasts();
    if (!llvm::isa<clang::CXXThisExpr>(object))
      return false;
    const std::optional<MemberFacts> facts = factsOf(call);
    // (A polymorphic object a member owns refers to no object that keeps
    // callables of its own: amendment 82, and `escape`.)
    const bool keeps = !kinds.ownCallables(*call.method->getParent()).empty();
    if (!facts.has_value() || (facts->runs && !keeps) ||
        llvm::any_of(facts->changes, [](const MemberFacts::Change &change) {
          return change.object.root.field == nullptr &&
                 change.object.root.except == nullptr;
        }))
      return false;
    changed.others |= facts->runs;
    for (const MemberFacts::Change &change : facts->changes)
      if (change.object.root.field != nullptr)
        changed.members.insert(change.object.root.field);
      else
        changed.others = true;
    return true;
  }

  //===--------------------------------------------------------------------===//
  // RFC 0053, amendment 83: callables kept in their own object
  //===--------------------------------------------------------------------===//

  /// The class of `*this`, also in a lambda that captured it.
  [[nodiscard]] const clang::CXXRecordDecl *thisClass() const {
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
    const clang::DeclContext *at =
        method == nullptr ? nullptr : method->getParent();
    while (at != nullptr) {
      const auto *record = llvm::dyn_cast<clang::CXXRecordDecl>(at);
      if (record != nullptr && !record->isLambda())
        return record;
      if (const auto *outer = llvm::dyn_cast<clang::CXXMethodDecl>(at))
        at = outer->getParent();
      else if (record != nullptr || !llvm::isa<clang::FunctionDecl>(at))
        at = at->getParent();
      else
        return nullptr;
    }
    return nullptr;
  }

  /// The objects that the callables in `objects` may have captured: the one
  /// whose member keeps them, but for its members that keep callables; or, of
  /// one in which such an object may be, that.
  [[nodiscard]] Value keepersOf(const Value &objects) {
    Value keepers;
    for (Loan loan : objects.loans) {
      if (loan.root.kind == RootKind::Guard)
        continue;
      if (loan.root.except != nullptr) {
        keepers.add(loan);
        continue;
      }
      const clang::CXXRecordDecl *owner =
          loan.root.field == nullptr ? nullptr
                                     : llvm::dyn_cast<clang::CXXRecordDecl>(
                                           loan.root.field->getParent());
      if (owner != nullptr && kinds.ownCallable(*loan.root.field)) {
        loan.root = loan.root.whole();
        loan.root.field = nullptr;
        loan.root.except = &kinds.ownCallables(*owner);
        keepers.add({.root = loan.root, .depth = 0});
        continue;
      }
      clang::QualType type;
      if (const clang::CXXRecordDecl *self =
              loan.root.kind == RootKind::This && loan.root.field == nullptr
                  ? thisClass()
                  : nullptr)
        type = ast.getCanonicalTagType(self);
      else
        type = rootType(loan.root);
      if (type.isNull())
        continue;
      if (loan.root.beyond
              ? kinds.leadsToCallers(type)
              : kinds.ownsCallables(
                    type->isPointerType() ? type->getPointeeType() : type))
        keepers.add(
            {.root = loan.root.whole(),
             .depth = loan.root.beyond || type->isPointerType()
                          ? 0
                          : std::min(loan.depth, kinds.callersDepth(type))});
    }
    return keepers;
  }

  /// With what the views in the objects that kept callables captured point to.
  [[nodiscard]] static Value reachedByOwn(Value value) {
    const Loans loans = value.loans;
    for (const Loan &loan : loans)
      if (loan.root.except != nullptr) {
        Root views = loan.root;
        views.except = nullptr;
        views.beyond = true;
        value.add({.root = views, .depth = 0});
      }
    return value;
  }

  /// A `const` member function of an object that keeps callables that may
  /// have captured it: one of them may run, and change the rest of it.
  [[nodiscard]] bool runsOwn(const Call &call) {
    return call.object != nullptr && call.method != nullptr &&
           call.method->isConst() && !call.method->isStatic() &&
           !isLibrary(*call.method) && kinds.ownsCallables(objectType(call));
  }

  /// Some callable in `type` is run by what is given an object of it. (Not
  /// the type of a callable itself, which `runs` follows.)
  [[nodiscard]] bool carriesCallables(clang::QualType type) {
    type = type.getNonReferenceType();
    if (type->isPointerType())
      type = type->getPointeeType();
    return !CxxKinds::anyCallable(type) &&
           (kinds.holdsErased(type) || viewsCallables(type));
  }

  /// Whether a call of `function` may call a callable that is in an object it
  /// is given, or in its own.
  [[nodiscard]] bool callsHeld(const clang::FunctionDecl &called) {
    if (isLibrary(called) || called.isDefaulted() || called.isImplicit())
      return false;
    const clang::FunctionDecl *definition = nullptr;
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&called);
    if (!called.hasBody(definition) ||
        (method != nullptr && method->isVirtual()))
      return true;
    if (kinds.callees == nullptr)
      kinds.callees = std::make_shared<CalleeFacts>();
    const auto [found, inserted] =
        kinds.callees->calls.try_emplace(definition->getCanonicalDecl(), false);
    if (!inserted)
      return found->second;
    const bool calls = callsHeld(definition->getBody());
    // (One that calls itself says no more than its first look.)
    return kinds.callees->calls[definition->getCanonicalDecl()] = calls;
  }
  [[nodiscard]] bool callsHeld(const clang::Stmt *statement) {
    if (statement == nullptr)
      return false;
    if (const auto *lambda = llvm::dyn_cast<clang::LambdaExpr>(statement))
      return llvm::any_of(bodiesOf(*lambda), [&](const clang::Stmt *instance) {
        return callsHeld(instance);
      });
    if (llvm::isa<clang::CallExpr, clang::CXXConstructExpr>(statement)) {
      const Call call = describe(*llvm::cast<clang::Expr>(statement));
      if (call.object != nullptr && call.method != nullptr &&
          call.method->getOverloadedOperator() == clang::OO_Call &&
          kinds.erased(objectType(call)))
        return true;
      if (mayCallHeld(call) &&
          ((call.object != nullptr && carriesCallables(objectType(call))) ||
           llvm::any_of(call.arguments, [&](const Call::Argument &argument) {
             return carriesCallables(argument.expression->getType());
           })))
        return true;
    }
    return llvm::any_of(statement->children(), [&](const clang::Stmt *child) {
      return callsHeld(child);
    });
  }

  /// A library object of `type`, a range adaptor or an iterator of one, calls
  /// a function of the program that may call a callable in the element it is
  /// given (`commands | std::views::transform([](auto &c) { … })`).
  [[nodiscard]] bool callsElements(clang::QualType type, unsigned depth = 0) {
    const clang::CXXRecordDecl *record =
        type.getNonReferenceType()->getAsCXXRecordDecl();
    if (record == nullptr || depth > 8)
      return false;
    if (!isLibrary(*record)) {
      record = record->getDefinition();
      if (record == nullptr || !CxxKinds::hasCallOperator(record))
        return false;
      return llvm::any_of(record->decls(), [&](const clang::Decl *declared) {
        const auto calls = [&](const clang::FunctionDecl *run) {
          return run->getOverloadedOperator() == clang::OO_Call &&
                 callsHeld(*run);
        };
        if (const auto *generic =
                llvm::dyn_cast<clang::FunctionTemplateDecl>(declared))
          return llvm::any_of(generic->specializations(), calls);
        const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(declared);
        return method != nullptr && calls(method);
      });
    }
    for (const clang::DeclContext *context = record; context != nullptr;
         context = context->getParent())
      if (const auto *made =
              llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(context);
          made != nullptr && llvm::any_of(CxxKinds::typeArguments(*made),
                                          [&](clang::QualType argument) {
                                            return callsElements(argument,
                                                                 depth + 1);
                                          }))
        return true;
    return false;
  }

  /// `call` may call a callable that is in an object it is given: a function
  /// of the program, or one of the library that calls what it is given with
  /// the elements (`std::ranges::for_each`).
  [[nodiscard]] bool mayCallHeld(const Call &call) {
    if (call.callee == nullptr)
      return true;
    if (!isLibrary(*call.callee))
      return callsHeld(*call.callee);
    return llvm::any_of(call.arguments, [&](const Call::Argument &argument) {
      const clang::QualType given =
          argument.expression->getType().getNonReferenceType();
      if (given->isFunctionPointerType() || given->isFunctionType())
        return true;
      if (!CxxKinds::anyCallable(given) || keeps(argument.parameter))
        return false;
      const clang::CXXRecordDecl *record = given->getAsCXXRecordDecl();
      const clang::LambdaExpr *lambda = lambdaOf(argument.expression);
      return lambda == nullptr ? record == nullptr || !isLibrary(*record)
                               : llvm::any_of(bodiesOf(*lambda),
                                              [&](const clang::Stmt *instance) {
                                                return callsHeld(instance);
                                              });
    });
  }

  /// What the callables in `given`, an object or a view of some, reach.
  [[nodiscard]] Value reachedIn(const Flow &flow, const clang::Expr *given) {
    if (!carriesCallables(given->getType()))
      return {};
    Value held;
    if (given->getType()->isPointerType()) {
      const Value objects = pointee(flow, given);
      held = viewOf(flow, objects);
      held.add(keepersOf(objects));
    } else {
      held = lentCallables(flow, given);
    }
    held.through.clear();
    return deepen(flow, reachedByOwn(std::move(held)));
  }

  /// What a lambda's body changes by a call that runs callables objects keep.
  void noteCalled(const Call &call, Changes &changed) {
    const clang::CXXRecordDecl *self = thisClass();
    const bool keeps =
        self != nullptr && kinds.ownsCallables(ast.getCanonicalTagType(self));
    const auto note = [&](const clang::Expr *given) {
      changed.others |= keeps;
      Changes named;
      noteChanged(given, named);
      for (const clang::VarDecl *variable : named.variables)
        if (kinds.leadsToCallers(variable->getType()))
          changed.add(variable);
    };
    if (call.object != nullptr && call.method != nullptr &&
        call.method->getOverloadedOperator() == clang::OO_Call &&
        kinds.erased(objectType(call)))
      note(call.object);
    if (!mayCallHeld(call))
      return;
    if (call.object != nullptr && carriesCallables(objectType(call)))
      note(call.object);
    for (const Call::Argument &argument : call.arguments)
      if (carriesCallables(argument.expression->getType()))
        note(argument.expression);
  }

  /// The members of the object that may keep callables that capture it, or
  /// that could if its class were pinned (`couldPin`).
  [[nodiscard]] const CxxKinds::OwnFields &
  ownFields(const clang::CXXRecordDecl &self) {
    return ifPinned != nullptr ? *ifPinned : kinds.ownCallables(self);
  }
  const CxxKinds::OwnFields *ifPinned = nullptr;

  /// `given`, a lambda that captures `this`, would be kept if nothing could
  /// copy the object it is kept in, and nothing does.
  [[nodiscard]] bool couldPin(const clang::Expr *given) {
    const clang::CXXRecordDecl *self = thisClass();
    if (self == nullptr)
      return false;
    const CxxKinds::OwnFields own = kinds.wouldOwn(*self);
    ifPinned = &own;
    const bool could = !own.empty() && ownSink(given) != nullptr;
    ifPinned = nullptr;
    return could;
  }

  /// The member of `*this`, one that may keep callables that capture it, that
  /// `place` is, or is in.
  [[nodiscard]] const clang::FieldDecl *ownPlace(const clang::Expr *place) {
    Changes named;
    noteChanged(place, named);
    const clang::CXXRecordDecl *self = thisClass();
    if (self == nullptr || named.self || named.others ||
        !named.variables.empty() || named.members.empty())
      return nullptr;
    const CxxKinds::OwnFields &own = ownFields(*self);
    return llvm::all_of(named.members,
                        [&](const clang::FieldDecl *member) {
                          return own.contains(member);
                        })
               ? *named.members.begin()
               : nullptr;
  }

  /// Where `given`, a callable or a value made from some, is kept, if that is
  /// a member of `*this` that may keep callables that capture it: assigned to
  /// it, inserted or made in it, or given to a member function that keeps its
  /// parameter there. `in` has the parents of `given`, in a body or an
  /// initializer of `of`.
  [[nodiscard]] const clang::FieldDecl *ownSink(const clang::Expr *given,
                                                const clang::ParentMap &in,
                                                const clang::FunctionDecl &of,
                                                unsigned depth = 0) {
    const clang::CXXRecordDecl *self = thisClass();
    if (self == nullptr || depth > 4 || ownFields(*self).empty())
      return nullptr;
    const clang::Stmt *at = given;
    while (const clang::Stmt *up = in.getParent(at)) {
      if (llvm::isa<clang::ImplicitCastExpr, clang::CXXFunctionalCastExpr,
                    clang::ExprWithCleanups, clang::MaterializeTemporaryExpr,
                    clang::CXXBindTemporaryExpr, clang::ParenExpr,
                    clang::InitListExpr, clang::CXXParenListInitExpr,
                    clang::CXXStdInitializerListExpr>(up)) {
        at = up;
        continue;
      }
      if (const auto *choice =
              llvm::dyn_cast<clang::AbstractConditionalOperator>(up)) {
        if (at == choice->getCond())
          return nullptr;
        at = up;
        continue;
      }
      if (const auto *made = llvm::dyn_cast<clang::CXXConstructExpr>(up)) {
        if (!kinds.holdsErased(made->getType()))
          return nullptr;
        at = up;
        continue;
      }
      if (llvm::isa<clang::DeclStmt>(up) && &of == &function)
        return filledLocal(declaredBy(llvm::cast<clang::Expr>(at)));
      const auto *plain = llvm::dyn_cast<clang::CallExpr>(up);
      if (plain == nullptr)
        return nullptr;
      if (passesThrough(*plain)) {
        at = up;
        continue;
      }
      const Call call = describe(*plain);
      const auto *const argument =
          llvm::find_if(call.arguments, [&](const Call::Argument &each) {
            const clang::Expr *expression = each.expression;
            return expression == at ||
                   strip(expression) == strip(llvm::cast<clang::Expr>(at));
          });
      if (argument == call.arguments.end() || call.callee == nullptr)
        return nullptr;
      if (standardFunction(call, "makes") &&
          kinds.tableOfCallables(plain->getType())) {
        at = up;
        continue;
      }
      if (call.object == nullptr || call.method == nullptr)
        return nullptr;
      if (isLibrary(*call.method) || call.method->isDefaulted()) {
        if (!changing(call))
          return nullptr;
        if (const clang::FieldDecl *place = ownPlace(call.object))
          return place;
        return &of == &function ? filledLocal(localWith(call.object)) : nullptr;
      }
      return ownParameter(call, *argument, depth);
    }
    if (const auto *constructor =
            llvm::dyn_cast<clang::CXXConstructorDecl>(&of))
      for (const clang::CXXCtorInitializer *each : constructor->inits())
        if (each->getInit() == at ||
            (each->getInit() != nullptr && strip(each->getInit()) == at))
          return each->getMember() != nullptr &&
                         ownFields(*self).contains(each->getMember())
                     ? each->getMember()
                     : nullptr;
    return nullptr;
  }

  /// The same, of a local that is made only to be moved, or copied, there:
  /// `Command c; c.run = [this] { … }; commands_.push_back(std::move(c));`.
  [[nodiscard]] const clang::FieldDecl *
  filledLocal(const clang::VarDecl *local) {
    if (local == nullptr || !local->hasLocalStorage() ||
        llvm::isa<clang::ParmVarDecl>(local) ||
        local->getType()->isReferenceType() ||
        !fillingLocals.insert(local).second)
      return nullptr;
    const clang::FieldDecl *kept = nullptr;
    const auto uses = [&](const clang::Stmt *statement,
                          const auto &self) -> bool {
      if (statement == nullptr)
        return true;
      if (const auto *lambda = llvm::dyn_cast<clang::LambdaExpr>(statement))
        return llvm::none_of(lambda->captures(),
                             [&](const clang::LambdaCapture &capture) {
                               return capture.capturesVariable() &&
                                      capture.getCapturedVar() == local;
                             });
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement);
          named != nullptr && variableOf(*named) == local) {
        // (A member of it that keeps no callable, or that is assigned.)
        const clang::Stmt *up = parents.getParentIgnoreParens(named);
        if (const auto *member = llvm::dyn_cast_or_null<clang::MemberExpr>(up);
            member != nullptr &&
            llvm::isa<clang::FieldDecl>(member->getMemberDecl()))
          return !kinds.holdsErased(member->getType()) || assignedTo(*member);
        if (assignedTo(*named))
          return true;
        const clang::FieldDecl *sink = ownSink(named);
        if (sink != nullptr)
          kept = sink;
        return sink != nullptr;
      }
      return llvm::all_of(statement->children(), [&](const clang::Stmt *child) {
        return self(child, self);
      });
    };
    const bool only = uses(&body, uses);
    fillingLocals.erase(local);
    return only ? kept : nullptr;
  }
  /// The locals `filledLocal` is asking about.
  llvm::SmallPtrSet<const clang::VarDecl *, 2> fillingLocals;

  /// The local whose object, or an element or a member of it, is `place`.
  [[nodiscard]] static const clang::VarDecl *
  localWith(const clang::Expr *place) {
    while (const auto *element = llvm::dyn_cast<clang::CXXOperatorCallExpr>(
               strip(place)->IgnoreParenImpCasts())) {
      if (element->getOperator() != clang::OO_Subscript)
        return nullptr;
      place = element->getArg(0);
    }
    return memberOrLocal(place);
  }

  /// `place` is the object of a call of the library that gives it a value or
  /// adds one, and is used for no more (`c.run = f`, `table["x"] = f`).
  [[nodiscard]] bool assignedTo(const clang::Expr &place) {
    const clang::Stmt *up = parents.getParentIgnoreParens(&place);
    if (const auto *member = llvm::dyn_cast_or_null<clang::MemberExpr>(up))
      up = parents.getParentIgnoreParens(member);
    const auto *plain = llvm::dyn_cast_or_null<clang::CallExpr>(up);
    if (plain == nullptr)
      return false;
    const Call call = describe(*plain);
    if (call.object == nullptr || call.method == nullptr ||
        strip(call.object)->IgnoreParenImpCasts() != &place ||
        !(isLibrary(*call.method) || call.method->isDefaulted()))
      return false;
    if (call.method->getOverloadedOperator() == clang::OO_Subscript)
      return assignedTo(*plain);
    return changing(call);
  }

  /// The same, of what a member function called on `this` does with its
  /// parameter, as its body says: keeps it there, or calls it.
  [[nodiscard]] const clang::FieldDecl *
  ownParameter(const Call &call, const Call::Argument &argument,
               unsigned depth) {
    const clang::FunctionDecl *definition = nullptr;
    if (!llvm::isa<clang::CXXThisExpr>(
            strip(call.object)->IgnoreParenImpCasts()) ||
        call.method->isVirtual() || argument.parameter == nullptr ||
        !call.method->hasBody(definition) ||
        thisClass()->getCanonicalDecl() !=
            call.method->getParent()->getCanonicalDecl() ||
        argument.parameter->getFunctionScopeIndex() >=
            definition->getNumParams())
      return nullptr;
    const clang::ParmVarDecl *parameter =
        definition->getParamDecl(argument.parameter->getFunctionScopeIndex());
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    clang::ParentMap in(const_cast<clang::Stmt *>(definition->getBody()));
    const clang::FieldDecl *kept = nullptr;
    const auto uses = [&](const clang::Stmt *statement,
                          const auto &self) -> bool {
      if (statement == nullptr)
        return true;
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement);
          named != nullptr && named->getDecl() == parameter) {
        const clang::FieldDecl *sink =
            ownSink(named, in, *definition, depth + 1);
        if (sink != nullptr)
          kept = sink;
        return sink != nullptr || onlyCalled(*named, in);
      }
      if (const auto *lambda = llvm::dyn_cast<clang::LambdaExpr>(statement))
        for (const clang::LambdaCapture &capture : lambda->captures())
          if (capture.capturesVariable() &&
              capture.getCapturedVar() == parameter)
            return false;
      return llvm::all_of(statement->children(), [&](const clang::Stmt *child) {
        return self(child, self);
      });
    };
    return uses(definition->getBody(), uses) ? kept : nullptr;
  }

  /// `named`, a callable, is called, or tested, where it stands.
  [[nodiscard]] static bool onlyCalled(const clang::DeclRefExpr &named,
                                       const clang::ParentMap &in) {
    const clang::Stmt *up = in.getParentIgnoreParens(&named);
    while (llvm::isa_and_nonnull<clang::ImplicitCastExpr>(up))
      up = in.getParentIgnoreParens(up);
    if (const auto *member = llvm::dyn_cast_or_null<clang::MemberExpr>(up))
      return llvm::isa<clang::CXXConversionDecl>(member->getMemberDecl());
    const auto *call = llvm::dyn_cast_or_null<clang::CXXOperatorCallExpr>(up);
    return call != nullptr && call->getOperator() == clang::OO_Call &&
           call->getArg(0)->IgnoreParenImpCasts() == &named;
  }

  /// `given`, of the function, is kept in such a member.
  [[nodiscard]] const clang::FieldDecl *ownSink(const clang::Expr *given) {
    return given == nullptr ? nullptr : ownSink(given, parents, function);
  }

  /// What to do about a kept callable that changes the whole object through a
  /// call of `callee`.
  [[nodiscard]] static std::string
  changesByCall(const clang::FunctionDecl &callee) {
    if (callee.hasBody())
      return "a kept callable that captures 'this' changes only the members "
             "that keep no callables; call one that changes no others";
    return "define " + called(&callee) +
           " in this unit, so that its body shows that it changes no member "
           "that keeps callables; or let the callable take the object as an "
           "argument";
  }

  /// `lambda`, which captured `this` and is kept in the member `kept` of the
  /// object, may change such a member, with which it would end while it runs.
  /// True for an error.
  bool changesOwn(const clang::LambdaExpr &lambda,
                  const clang::FieldDecl &kept) {
    const clang::CXXRecordDecl *self = thisClass();
    if (self == nullptr ||
        llvm::none_of(lambda.captures(), [](const clang::LambdaCapture &each) {
          return each.getCaptureKind() == clang::LCK_This;
        }))
      return false;
    Changes changed;
    for (const clang::Stmt *instance : bodiesOf(lambda))
      lambdaChanges(instance, changed);
    const CxxKinds::OwnFields &own = kinds.ownCallables(*self);
    const auto member =
        llvm::find_if(changed.members, [&](const clang::FieldDecl *each) {
          return own.contains(each);
        });
    if (!changed.self && member == changed.members.end())
      return false;
    const bool whole = member == changed.members.end();
    error(lambda.getBeginLoc(), rule::Escape,
          "the lambda is kept in '" + kept.getNameAsString() +
              "' of the object it captures, and may change " +
              (whole ? "'" + kept.getNameAsString() + "'"
                     : "'" + (*member)->getNameAsString() + "'") +
              (whole && changed.by != nullptr ? " through " + called(changed.by)
                                              : std::string()) +
              " while it runs",
          lambda.getBeginLoc(),
          whole && changed.by != nullptr
              ? changesByCall(*changed.by)
              : "a callable that is destroyed while it runs reads what it "
                "captured after that: set a member the owner of the callables "
                "looks at after the call, and change them there");
    return true;
  }

  /// `loan`, of a callable in a member of an object that it may have captured,
  /// is of the object that `into`, where a copy of the callable goes, names
  /// another such member of.
  [[nodiscard]] static bool staysInOwn(const Value &into, const Loan &loan) {
    return loan.root.except != nullptr && loan.depth == 0 &&
           !into.loans.empty() &&
           llvm::all_of(into.loans, [&](const Loan &place) {
             return place.root.kind == loan.root.kind &&
                    place.root.base == loan.root.base &&
                    place.root.beyond == loan.root.beyond &&
                    (place.root.kind != RootKind::Global ||
                     place.root.base != nullptr) &&
                    (place.root.except == loan.root.except ||
                     loan.root.leaves(place.root));
           });
  }

  /// What the callables in `given`, `lent`, may keep of the object that keeps
  /// `given` in its own member: the object. True for an error.
  bool settleOwn(const Flow &flow, const clang::Expr *given, Value &lent) {
    const auto isOwn = [](const Loan &loan) {
      return loan.root.kind == RootKind::This && !loan.root.beyond &&
             loan.root.field == nullptr && loan.depth == 0;
    };
    if (llvm::none_of(lent.loans, isOwn))
      return false;
    const clang::FieldDecl *kept = ownSink(given);
    if (kept == nullptr)
      return false;
    llvm::SmallVector<const clang::LambdaExpr *, 2> lambdas;
    // (A local made from a lambda the function no longer sees.)
    bool unseen = false;
    const auto collect = [&](const clang::Stmt *statement,
                             const auto &self) -> void {
      if (statement == nullptr)
        return;
      if (const auto *lambda = llvm::dyn_cast<clang::LambdaExpr>(statement)) {
        lambdas.push_back(lambda);
        return;
      }
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement)) {
        if (const clang::LambdaExpr *lambda = lambdaOf(named)) {
          lambdas.push_back(lambda);
          return;
        }
        const clang::VarDecl *variable = variableOf(*named);
        const auto found =
            variable == nullptr
                ? flow.borrows.end()
                : flow.borrows.find(variable->getCanonicalDecl());
        unseen |= found != flow.borrows.end() &&
                  filledLocal(variable) == nullptr &&
                  llvm::any_of(found->second.loans, [&](const Loan &loan) {
                    return isOwn(loan) && loan.root.except == nullptr;
                  });
      }
      for (const clang::Stmt *child : statement->children())
        self(child, self);
    };
    collect(given, collect);
    for (const clang::LambdaExpr *lambda : lambdas)
      if (changesOwn(*lambda, *kept))
        return true;
    llvm::erase_if(lent.loans, [&](const Loan &loan) {
      return isOwn(loan) && (loan.root.except != nullptr || !unseen);
    });
    return false;
  }

  /// A pointer to what owns something and may be changed.
  [[nodiscard]] bool writableTarget(clang::QualType type) {
    return type->isPointerType() &&
           !type->getPointeeType().isConstQualified() &&
           kinds.holdsOwners(type->getPointeeType());
  }

  /// `member` is a reference that the struct `variable` names, a parameter
  /// taken by reference, is made of: `context.files`.
  [[nodiscard]] static bool referenceOf(const clang::VarDecl &variable,
                                        const clang::FieldDecl *member) {
    if (member == nullptr || !member->getType()->isReferenceType() ||
        !llvm::isa<clang::ParmVarDecl>(variable) ||
        variable.getType()->isPointerType())
      return false;
    const clang::CXXRecordDecl *record = recordOf(variable.getType());
    return record != nullptr && llvm::is_contained(record->fields(), member);
  }

  /// What the reference `member` of the struct `variable` names.
  [[nodiscard]] static Loan partOf(const clang::VarDecl &variable,
                                   const clang::FieldDecl *member) {
    return {.root = {.kind = RootKind::Var,
                     .base = variable.getCanonicalDecl(),
                     .field = member,
                     .beyond = true},
            .depth = 0};
  }

  /// The captures a place in a lambda's body is part of, or reached
  /// through: `v`, `v.member`, `*p`, `span[0]`, `std::get<0>(v)`; or the
  /// member of `*this` (all of it, through `this` itself). A reference, a
  /// pointer or a view that is a local of the body names what it was made
  /// from (`auto &d = v; d.clear();`), and a call what its object holds, or
  /// what it is given.
  void noteChanged(const clang::Expr *expression, Changes &changed,
                   const clang::FieldDecl *member = nullptr,
                   unsigned depth = 0) {
    for (unsigned step = 0; expression != nullptr && step < 32; ++step) {
      expression = strip(expression)->IgnoreParenImpCasts();
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(expression)) {
        const clang::VarDecl *variable = variableOf(*named);
        if (variable == nullptr)
          return;
        const bool captured = named->refersToEnclosingVariableOrCapture();
        if (captured)
          changed.add(variable->getCanonicalDecl(),
                      referenceOf(*variable, member) ? member : nullptr);
        // (What the body declares, or captures with an initializer. A copy of
        // a container of views is another container.)
        const clang::QualType type = typeOf(*variable);
        const bool views = type->isReferenceType() || type->isPointerType() ||
                           type->isArrayType() ||
                           (kinds.tracked(type) && !kinds.holdsOwners(type));
        if (!views || !variable->hasLocalStorage() ||
            (captured && !variable->isInitCapture() &&
             variable->getDeclContext()->getNonTransparentContext() ==
                 &function))
          return;
        expression = variable->getInit();
        continue;
      }
      if (llvm::isa<clang::CXXThisExpr>(expression)) {
        if (member != nullptr)
          changed.members.insert(member);
        else
          changed.self = true;
        return;
      }
      if (const auto *access = llvm::dyn_cast<clang::MemberExpr>(expression)) {
        member = llvm::dyn_cast<clang::FieldDecl>(access->getMemberDecl());
        expression = access->getBase();
        continue;
      }
      if (const auto *unary =
              llvm::dyn_cast<clang::UnaryOperator>(expression)) {
        // (`(*this).member`, `(&place)->member`.)
        if (unary->getOpcode() != clang::UO_Deref &&
            unary->getOpcode() != clang::UO_AddrOf)
          member = nullptr;
        expression = unary->getSubExpr();
        continue;
      }
      if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(expression)) {
        expression = cast->getSubExpr();
        continue;
      }
      if (const auto *temporary =
              llvm::dyn_cast<clang::MaterializeTemporaryExpr>(expression)) {
        expression = temporary->getSubExpr();
        continue;
      }
      if (const auto *choice =
              llvm::dyn_cast<clang::AbstractConditionalOperator>(expression)) {
        if (depth < 8)
          noteChanged(choice->getTrueExpr(), changed, member, depth + 1);
        expression = choice->getFalseExpr();
        continue;
      }
      member = nullptr;
      if (const auto *subscript =
              llvm::dyn_cast<clang::ArraySubscriptExpr>(expression)) {
        expression = subscript->getBase();
        continue;
      }
      if (const auto *binary =
              llvm::dyn_cast<clang::BinaryOperator>(expression)) {
        // (`p + 1`, `n + p`, `(a, b)`.)
        if (depth < 8)
          noteChanged(binary->getLHS(), changed, nullptr, depth + 1);
        expression = binary->getRHS();
        continue;
      }
      if (depth >= 8)
        return;
      if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(expression)) {
        for (const clang::Expr *part : list->inits())
          if (names(part))
            noteChanged(part, changed, nullptr, depth + 1);
        return;
      }
      if (!llvm::isa<clang::CallExpr, clang::CXXConstructExpr>(expression))
        return;
      const Call call = describe(*expression);
      if (call.object != nullptr && call.functionObject == nullptr) {
        if (const clang::LambdaExpr *inner = lambdaOf(call.object)) {
          for (const clang::Stmt *instance : bodiesOf(*inner))
            eachReturned(instance, [&](const clang::Expr &returned) {
              noteChanged(&returned, changed, nullptr, depth + 1);
            });
          return;
        }
        // What the member function's body returns a part of (amendment 51).
        if (const std::optional<Value> part = partOf(call); part.has_value()) {
          for (const Loan &loan : part->loans)
            changed.members.insert(loan.root.field);
          return;
        }
        noteChanged(call.object, changed, nullptr, depth + 1);
        if (call.method != nullptr && isLibrary(*call.method))
          return;
      }
      // (What a function of the library returns to be changed is nothing that
      // it was given as `const`: `out << name << '\n'`.)
      const auto lentConst = [&](const Call::Argument &argument) {
        return call.callee != nullptr && isLibrary(*call.callee) &&
               call.callee->getReturnType()->isLValueReferenceType() &&
               !call.callee->getReturnType()
                    ->getPointeeType()
                    .isConstQualified() &&
               argument.parameter != nullptr &&
               argument.parameter->getType()->isReferenceType() &&
               argument.parameter->getType()
                   ->getPointeeType()
                   .isConstQualified() &&
               !kinds.tracked(argument.expression->getType());
      };
      for (const Call::Argument &argument : call.arguments)
        if (names(argument.expression) && !lentConst(argument))
          noteChanged(argument.expression, changed, nullptr, depth + 1);
      return;
    }
  }

  /// A type whose objects may name another: what one is made from is changed
  /// through it.
  [[nodiscard]] bool mayBorrowFrom(clang::QualType type) {
    return type->isReferenceType() || type->isPointerType() ||
           type->isArrayType() || kinds.tracked(type);
  }
  [[nodiscard]] bool names(const clang::Expr *expression) {
    return expression->isGLValue() || mayBorrowFrom(expression->getType());
  }

  /// `use` for each expression the `return`s of a body give, but not those of
  /// the lambdas in it.
  template <typename Use>
  static void eachReturned(const clang::Stmt *body, const Use &use) {
    if (body == nullptr || llvm::isa<clang::LambdaExpr>(body))
      return;
    if (const auto *returns = llvm::dyn_cast<clang::ReturnStmt>(body);
        returns != nullptr && returns->getRetValue() != nullptr)
      use(*returns->getRetValue());
    for (const clang::Stmt *child : body->children())
      eachReturned(child, use);
  }

  /// The members of `*this` that hold what a member function called on `this`
  /// returns, if its body says.
  [[nodiscard]] std::optional<Value> partOf(const Call &call) {
    if (!llvm::isa<clang::CXXThisExpr>(
            strip(call.object)->IgnoreParenImpCasts()))
      return std::nullopt;
    std::optional<MemberFacts> facts = factsOf(call);
    if (!facts.has_value() || !facts->returns.has_value() ||
        facts->returns->loans.empty() ||
        llvm::any_of(facts->returns->loans, [](const Loan &loan) {
          return loan.root.field == nullptr;
        }))
      return std::nullopt;
    return std::move(facts->returns);
  }

  /// RFC 0052 §5.1: the bodies a lambda's calls run: every instance of a
  /// generic lambda's call operator (its pattern, when it has none).
  [[nodiscard]] static llvm::SmallVector<const clang::Stmt *, 2>
  bodiesOf(const clang::LambdaExpr &lambda) {
    llvm::SmallVector<const clang::Stmt *, 2> bodies;
    if (const clang::FunctionTemplateDecl *generic =
            lambda.getDependentCallOperator())
      for (const clang::FunctionDecl *instance : generic->specializations())
        if (instance->hasBody())
          bodies.push_back(instance->getBody());
    if (bodies.empty())
      bodies.push_back(lambda.getBody());
    return bodies;
  }

  /// The parents of the statements in the instances of the generic lambdas
  /// written in `statement`, whose uses are read as the pattern's are not.
  void mapInstances(const clang::Stmt *statement, unsigned depth = 0) {
    if (statement == nullptr || depth > 4)
      return;
    if (const auto *lambda = llvm::dyn_cast<clang::LambdaExpr>(statement);
        lambda != nullptr && lambda->isGenericLambda()) {
      for (const clang::Stmt *instance : bodiesOf(*lambda))
        if (instance != lambda->getBody()) {
          // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
          parents.addStmt(const_cast<clang::Stmt *>(instance));
          mapInstances(instance, depth + 1);
        }
      return;
    }
    for (const clang::Stmt *child : statement->children())
      mapInstances(child, depth);
  }

  /// RFC 0053 §6 (D5): a type the flow follows only because it is, or
  /// holds, a polymorphic class.
  [[nodiscard]] bool onlyPolymorphic(clang::QualType type) {
    type = type.getNonReferenceType();
    if (type->isPointerType())
      type = type->getPointeeType();
    return kinds.polymorphicHolder(type) && !kinds.view(type) &&
           !kinds.erased(type) && !kinds.borrowing(type->getAsCXXRecordDecl());
  }

  /// RFC 0053 §6 (D5): the loans the flow knows a local (or what a pointer
  /// or reference local names) holds: none by default.
  [[nodiscard]] Value known(const Flow &flow, const clang::Expr *expression) {
    Value objects = expression->getType()->isPointerType()
                        ? pointee(flow, expression)
                        : object(flow, expression);
    Value value;
    for (const Loan &loan : objects.loans)
      if (const clang::VarDecl *variable = loan.root.variable())
        if (const auto found = flow.borrows.find(variable);
            found != flow.borrows.end() &&
            !typeOf(*variable)->isReferenceType() &&
            !typeOf(*variable)->isPointerType()) {
          // (What is changed through it leaves it as good, as a call on it
          // does.)
          value.through.push_back(variable);
          for (const Loan &inner : found->second.loans)
            if (!inner.root.beyond)
              value.add(inner);
        }
    return value;
  }

  /// Amendment 126: `type`, a pointer or a view, leads to holders of
  /// polymorphic objects and to nothing else (`std::span<const NodePtr>`).
  [[nodiscard]] bool leadsToHolders(clang::QualType type) {
    type = type.getNonReferenceType();
    llvm::SmallVector<clang::QualType, 4> named;
    if (type->isPointerType())
      named.push_back(type->getPointeeType());
    else if (const clang::ArrayType *array = ast.getAsArrayType(type))
      named.push_back(array->getElementType());
    else if (!kinds.pureView(type) || !kinds.pointees(type, named))
      return false;
    return !named.empty() && llvm::all_of(named, [&](clang::QualType each) {
      return onlyPolymorphic(each);
    });
  }

  /// Amendment 126: what the polymorphic objects that `expression` is, owns or
  /// leads to were made from, as far as the function knows. A copy of one has
  /// that, and nothing of the place it was copied from.
  [[nodiscard]] Value heldFrom(const Flow &flow,
                               const clang::Expr *expression) {
    const clang::QualType type = expression->getType();
    Value objects;
    if (type->isPointerType())
      objects = pointee(flow, expression);
    else if (expression->isGLValue() &&
             (type->isArrayType() || onlyPolymorphic(type)))
      objects = object(flow, expression);
    else
      objects = points(flow, expression);
    Value value;
    if (!type->isPointerType() && !expression->isGLValue() &&
        onlyPolymorphic(type))
      value = objects;
    for (const Loan &loan : objects.loans) {
      if (const Value within = heldByTemporary(flow, loan.root);
          !within.loans.empty())
        value.add(within);
      const clang::VarDecl *variable = loan.root.variable();
      if (variable == nullptr || loan.root.beyond ||
          typeOf(*variable)->isReferenceType() ||
          !onlyPolymorphic(ast.getBaseElementType(typeOf(*variable))))
        continue;
      if (const auto found = flow.borrows.find(variable);
          found != flow.borrows.end())
        for (const Loan &inner : found->second.loans)
          if (!inner.root.beyond)
            value.add(inner);
    }
    return value;
  }

  /// Amendment 106: a borrow of this type leads to a polymorphic object, whose
  /// functions may change what it was made from whatever its `const`.
  [[nodiscard]] bool leadsToObjects(clang::QualType type) {
    llvm::SmallVector<clang::QualType, 4> named;
    if (type->isReferenceType())
      named.push_back(type->getPointeeType());
    else if (!kinds.pointees(type, named))
      return false;
    return llvm::any_of(named, [&](clang::QualType pointee) {
      const clang::CXXRecordDecl *of = pointee->getAsCXXRecordDecl();
      return (of != nullptr && of->hasDefinition() && of->isPolymorphic() &&
              !isLibrary(*of)) ||
             kinds.polymorphicHolder(pointee);
    });
  }

  /// Amendment 106: a view of this type changes nothing by itself, and leads
  /// to a polymorphic object (`struct Context { const Source &cells; }`).
  [[nodiscard]] bool runsNamed(clang::QualType type) {
    type = type.getNonReferenceType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    return record != nullptr && !record->isLambda() && !kinds.erased(type) &&
           kinds.tracked(type) && !kinds.writesThrough(type) &&
           leadsToObjects(type);
  }

  /// Amendment 106: what the polymorphic objects that `view`, for which
  /// `runsNamed` holds, leads to were made from. Nothing for an object the
  /// flow does not know (§6: none by default).
  [[nodiscard]] Value namedObjects(const Flow &flow, const clang::Expr *view) {
    Value value;
    if (!runsNamed(view->getType()))
      return value;
    llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
    Value named = points(flow, view);
    for (std::size_t at = 0; at < named.loans.size(); ++at) {
      const clang::VarDecl *variable = named.loans[at].root.variable();
      if (variable == nullptr || named.loans[at].root.beyond ||
          typeOf(*variable)->isReferenceType() ||
          typeOf(*variable)->isPointerType() || !seen.insert(variable).second)
        continue;
      const auto found = flow.borrows.find(variable);
      if (found == flow.borrows.end())
        continue;
      const clang::QualType type = typeOf(*variable);
      const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
      const bool object = (record != nullptr && record->hasDefinition() &&
                           record->isPolymorphic()) ||
                          kinds.polymorphicHolder(type);
      // (Another view of the kind, `Context{outer}`, leads where it does.)
      if (!object && !runsNamed(type))
        continue;
      const Loans inner = found->second.loans;
      for (const Loan &loan : inner)
        if (!loan.root.beyond)
          (object ? value : named).add(loan);
    }
    return value;
  }

  /// Amendment 106: `call` may call a polymorphic object that a view it is
  /// given, or called on, leads to: a function of the program, but one whose
  /// body the unit has and which calls none.
  [[nodiscard]] bool mayRunNamed(const Call &call) {
    if (call.callee == nullptr || isLibrary(*call.callee) ||
        llvm::isa<clang::CXXConstructorDecl, clang::CXXDestructorDecl>(
            call.callee) ||
        ((call.object == nullptr || !runsNamed(call.object->getType())) &&
         llvm::none_of(call.arguments, [&](const Call::Argument &argument) {
           return runsNamed(argument.expression->getType());
         })))
      return false;
    return !leavesGiven(call);
  }

  /// A view as RFC 0044 has it, or what erases its contents: not a class
  /// that borrows only through raw pointer members (RFC 0052 §6).
  [[nodiscard]] bool viewOrErased(clang::QualType type) {
    return kinds.view(type.getNonReferenceType()) || kinds.erased(type);
  }

  /// A struct of the program whose borrows are plain pointers, or a class of
  /// the library that has copies of what it is made of them
  /// (`std::optional<Edge *>`): each is a reference (RFC 0058).
  [[nodiscard]] bool ofPointers(clang::QualType type, unsigned depth = 0) {
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || depth > 4 || kinds.erased(type))
      return false;
    if (!isLibrary(*record))
      return !viewOrErased(type) && !onlyPolymorphic(type);
    const auto *made =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
    return made != nullptr && !kinds.pureView(type) &&
           llvm::all_of(
               CxxKinds::typeArguments(*made), [&](clang::QualType of) {
                 return of->isPointerType()
                            ? !of->isFunctionPointerType()
                            : !kinds.tracked(of) || ofPointers(of, depth + 1);
               });
  }

  /// A struct of the program each borrow of which is a plain pointer, of its
  /// own or in a container, that no annotation says is into another object: a
  /// copy of one from memory is a load of each.
  [[nodiscard]] bool loadsPointers(clang::QualType type, unsigned depth = 0) {
    if (type->isPointerType())
      return !type->isFunctionPointerType() &&
             !hasAnnotation(annotationsOf(type, ast), BorrowedAnnotation);
    if (!type->isReferenceType() && !kinds.tracked(type))
      return true;
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition() || record->isUnion() ||
        record->isLambda() || depth > 6 || !ofPointers(type))
      return false;
    if (isLibrary(*record)) {
      const auto *made =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      return depth > 0 && made != nullptr &&
             llvm::all_of(CxxKinds::typeArguments(*made),
                          [&](clang::QualType of) {
                            return loadsPointers(of, depth + 1);
                          });
    }
    record = record->getDefinition();
    return llvm::all_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return loadsPointers(base.getType(), depth + 1);
                        }) &&
           llvm::all_of(record->fields(), [&](const clang::FieldDecl *field) {
             return loadsPointers(field->getType(), depth + 1);
           });
  }

  /// RFC 0052 §4.1: a view of this type, given to a call, may change what
  /// it points to: a view (or a class of the program that holds one) that
  /// writes through. A callable is not read here: what a lambda changes
  /// is read from its body (§5.1), and one the function cannot see is
  /// believed (§5.2).
  [[nodiscard]] bool writable(clang::QualType type) {
    type = type.getNonReferenceType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    return record != nullptr && !record->isLambda() && !onlyLambdas(record) &&
           !kinds.erased(type) && kinds.tracked(type) &&
           kinds.writesThrough(type);
  }

  /// RFC 0052 §4.1: a member function of the program's own view class may
  /// change what the view points to, whatever its `const`.
  [[nodiscard]] bool writesThroughObject(const Call &call) {
    return call.object != nullptr && call.method != nullptr &&
           !call.method->isStatic() && !isLibrary(*call.method) &&
           !llvm::isa<clang::CXXConstructorDecl, clang::CXXDestructorDecl>(
               call.method) &&
           call.method->getOverloadedOperator() != clang::OO_Call &&
           writable(objectType(call));
  }

  /// Amendment 57: a member function, whose body the unit has, of a class
  /// with polymorphic objects in it, that calls and destroys none of them
  /// (`void add(NodePtr n) { nodes_.push_back(std::move(n)); }`).
  [[nodiscard]] bool leavesHeld(const Call &call) {
    if (call.object == nullptr || !onlyPolymorphic(objectType(call)) ||
        !CxxKinds::polymorphicParent(objectType(call)->getAsCXXRecordDecl()))
      return false;
    const std::optional<MemberFacts> facts = factsOf(call);
    return facts.has_value() && !facts->runs;
  }

  /// Amendment 62: a member function, whose body the unit has, that changes
  /// nothing its object's views point to (what its parameters do, the
  /// arguments lead to).
  [[nodiscard]] bool leavesPointees(const Call &call) {
    const std::optional<MemberFacts> facts = factsOf(call);
    return facts.has_value() && !facts->runs && !facts->changesHeld;
  }

  /// The same, of a function that is given polymorphic objects.
  [[nodiscard]] bool leavesGiven(const Call &call) {
    if (call.callee == nullptr || isLibrary(*call.callee))
      return false;
    const std::optional<MemberFacts> facts =
        llvm::isa<clang::CXXMethodDecl>(call.callee) && call.method != nullptr
            ? factsOf(call)
            : factsOf(*call.callee);
    return facts.has_value() && !facts->runs;
  }

  /// Amendment 62: a constructor of the program, called in `call` or by the
  /// library's function that makes an object from its arguments
  /// (`std::make_unique`, `emplace_back`), may change what a view it is given
  /// points to, or call or destroy a polymorphic object it is given. (Most
  /// only keep them.)
  [[nodiscard]] bool constructorChanges(const Call &call, bool constructs) {
    if (call.callee == nullptr ||
        llvm::none_of(call.arguments, [&](const Call::Argument &argument) {
          return writable(argument.expression->getType());
        }))
      return false;
    const auto changes = [&](const clang::CXXConstructorDecl *constructor) {
      if (const clang::InheritedConstructor from =
              constructor->getInheritedConstructor())
        constructor = from.getConstructor();
      if (!constructor->isUserProvided() || isLibrary(*constructor))
        return false;
      const std::optional<MemberFacts> facts = factsOf(*constructor);
      return !facts.has_value() || facts->runs || facts->changesGiven;
    };
    if (constructs)
      return changes(llvm::cast<clang::CXXConstructorDecl>(call.callee));
    const clang::CXXRecordDecl *made = nullptr;
    if (standardFunction(call, "makes")) {
      made = call.callee->getReturnType()->getAsCXXRecordDecl();
    } else if (call.object != nullptr && call.method != nullptr &&
               CxxKinds::memberIs(*call.method, objectType(call), "makes")) {
      made = objectType(call)->getAsCXXRecordDecl();
    }
    const auto *holder =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(made);
    if (holder == nullptr || CxxKinds::typeArguments(*holder).empty())
      return false;
    // (`std::map<K, V>`: `emplace` and `try_emplace` make a V, of all but the
    // key.)
    return llvm::any_of(
        CxxKinds::typeArguments(*holder), [&](clang::QualType type) {
          const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
          if (record == nullptr || !record->hasDefinition() ||
              isLibrary(*record))
            return false;
          return llvm::any_of(
              record->getDefinition()->ctors(),
              [&](const clang::CXXConstructorDecl *constructor) {
                return constructor->getMinRequiredArguments() <=
                           call.arguments.size() &&
                       (constructor->isVariadic() ||
                        call.arguments.size() <=
                            constructor->getNumParams() + 1) &&
                       !constructor->isCopyOrMoveConstructor() &&
                       changes(constructor);
              });
        });
  }

  /// Amendment 63: `call` gives a member of the object a constructor makes
  /// its first object: an owning pointer that is null until then, so that the
  /// assignment releases nothing. A statement of the constructor's body
  /// itself, before which nothing names the member, or gives `this` away.
  [[nodiscard]] bool firstAssigned(const Call &call) const {
    const auto *constructor =
        llvm::dyn_cast<clang::CXXConstructorDecl>(&function);
    if (constructor == nullptr || call.object == nullptr ||
        call.method == nullptr ||
        call.method->getOverloadedOperator() != clang::OO_Equal)
      return false;
    const auto *target =
        llvm::dyn_cast<clang::MemberExpr>(call.object->IgnoreParenImpCasts());
    const auto *field =
        target == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::FieldDecl>(target->getMemberDecl());
    if (field == nullptr ||
        !llvm::isa<clang::CXXThisExpr>(
            target->getBase()->IgnoreParenImpCasts()) ||
        field->getParent()->getCanonicalDecl() !=
            constructor->getParent()->getCanonicalDecl() ||
        !CxxKinds::tableIs(field->getType(), "apart"))
      return false;
    const auto touches = [&](const clang::Stmt *statement,
                             const auto &self) -> bool {
      if (statement == nullptr)
        return false;
      if (llvm::isa<clang::CXXThisExpr>(statement))
        return true;
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(statement);
          member != nullptr && llvm::isa<clang::CXXThisExpr>(
                                   member->getBase()->IgnoreParenImpCasts()))
        return !llvm::isa<clang::FieldDecl>(member->getMemberDecl()) ||
               member->getMemberDecl() == field;
      if (const auto *byDefault =
              llvm::dyn_cast<clang::CXXDefaultInitExpr>(statement))
        return self(byDefault->getExpr(), self);
      return llvm::any_of(statement->children(), [&](const clang::Stmt *child) {
        return self(child, self);
      });
    };
    bool empty = false;
    for (const clang::CXXCtorInitializer *each : constructor->inits()) {
      const clang::Expr *value = each->getInit();
      if (touches(value, touches))
        return false;
      if (each->getMember() != field)
        continue;
      if (const auto *byDefault =
              llvm::dyn_cast<clang::CXXDefaultInitExpr>(value))
        value = byDefault->getExpr();
      const auto *made =
          llvm::dyn_cast<clang::CXXConstructExpr>(value->IgnoreImplicit());
      empty = made != nullptr && (made->getNumArgs() == 0 ||
                                  llvm::isa<clang::CXXNullPtrLiteralExpr>(
                                      made->getArg(0)->IgnoreParenImpCasts()));
    }
    const auto *written = llvm::dyn_cast<clang::CompoundStmt>(&body);
    if (!empty || written == nullptr)
      return false;
    for (const clang::Stmt *statement : written->body()) {
      const auto *expression = llvm::dyn_cast<clang::Expr>(statement);
      if (const auto *assignment =
              llvm::dyn_cast_or_null<clang::CXXOperatorCallExpr>(
                  expression == nullptr ? nullptr : strip(expression));
          assignment != nullptr &&
          assignment->getOperator() == clang::OO_Equal &&
          assignment->getArg(0)->IgnoreParenImpCasts() == target)
        return !touches(assignment->getArg(1), touches);
      if (touches(statement, touches))
        return false;
    }
    return false;
  }

  /// `call` may call a function of a polymorphic object, or destroy one.
  [[nodiscard]] bool runsHeld(const Call &call) {
    const auto held = [&](clang::QualType type) {
      return onlyPolymorphic(type) && writable(type);
    };
    if (leavesHeld(call) || firstAssigned(call))
      return false;
    const bool library = call.callee != nullptr && isLibrary(*call.callee);
    if (call.object != nullptr && held(objectType(call)) &&
        (!library || (changing(call) &&
                      llvm::none_of(std::array{"adds", "rehashes", "moves"},
                                    [&](llvm::StringRef clause) {
                                      return CxxKinds::memberIs(
                                          *call.method, pointerType(call),
                                          clause);
                                    }))))
      return true;
    return (!library || call.object == nullptr) && !leavesGiven(call) &&
           llvm::any_of(call.arguments, [&](const Call::Argument &argument) {
             return held(argument.expression->getType()) &&
                    (!library || changedBy(call, argument) != Change::Nothing);
           });
  }

  /// What a local callable was given (amendment 85).
  struct Given {
    llvm::SmallVector<const clang::LambdaExpr *, 1> lambdas;
    /// It holds one of the lambdas, or nothing: every other use of it in the
    /// function that declares it leaves what it holds.
    bool settled = false;
  };
  std::map<const clang::VarDecl *, Given> givenTo;

  /// `expression` names `variable`.
  [[nodiscard]] static bool isNamed(const clang::Expr *expression,
                                    const clang::VarDecl &variable) {
    const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(
        expression == nullptr ? nullptr : expression->IgnoreParenImpCasts());
    const clang::VarDecl *of = named == nullptr ? nullptr : variableOf(*named);
    return of != nullptr &&
           of->getCanonicalDecl() == variable.getCanonicalDecl();
  }

  /// Every use of `variable`, whose type erases a callable, in `statement`
  /// calls it, reads it, captures it, or (not `inside` a lambda, which may run
  /// at any time) assigns a lambda to it, noted in `given`.
  [[nodiscard]] bool settles(const clang::Stmt *statement,
                             const clang::VarDecl &variable, Given &given,
                             bool inside) {
    if (statement == nullptr)
      return true;
    const auto rest = [&](unsigned from) {
      unsigned at = 0;
      return llvm::all_of(statement->children(), [&](const clang::Stmt *child) {
        return at++ < from || settles(child, variable, given, inside);
      });
    };
    if (const auto *call =
            llvm::dyn_cast<clang::CXXOperatorCallExpr>(statement);
        call != nullptr && isNamed(call->getArg(0), variable)) {
      if (call->getOperator() == clang::OO_Call)
        // (The operator, then the object.)
        return rest(2);
      if (call->getOperator() == clang::OO_Equal && !inside) {
        const clang::Expr *value = call->getArg(1);
        if (value->getType()->isNullPtrType())
          return true;
        const clang::LambdaExpr *lambda = lambdaOf(value);
        if (lambda == nullptr)
          return false;
        if (!llvm::is_contained(given.lambdas, lambda))
          given.lambdas.push_back(lambda);
        return rest(2);
      }
      return false;
    }
    if (const auto *lambda = llvm::dyn_cast<clang::LambdaExpr>(statement))
      return llvm::all_of(lambda->capture_inits(),
                          [&](const clang::Expr *init) {
                            return isNamed(init, variable) ||
                                   settles(init, variable, given, inside);
                          }) &&
             llvm::all_of(bodiesOf(*lambda), [&](const clang::Stmt *instance) {
               return settles(instance, variable, given, /*inside=*/true);
             });
    if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(statement);
        cast != nullptr && cast->getType().isConstQualified() &&
        isNamed(cast->getSubExpr(), variable))
      return true;
    if (const auto *expression = llvm::dyn_cast<clang::Expr>(statement);
        expression != nullptr && llvm::isa<clang::DeclRefExpr>(expression))
      // (A copy that a lambda captured is `const` in its body.)
      return !isNamed(expression, variable) ||
             expression->getType().isConstQualified();
    return rest(0);
  }

  /// Amendment 85: the lambdas `variable`, a local whose type erases a
  /// callable, may hold where it is used.
  [[nodiscard]] const Given &givenOf(const clang::VarDecl &variable) {
    const auto [found, first] =
        givenTo.try_emplace(variable.getCanonicalDecl());
    // (One that is asked for while it is computed is not settled.)
    if (!first)
      return found->second;
    const clang::DeclContext *context = variable.getDeclContext();
    while (context != nullptr && !llvm::isa<clang::FunctionDecl>(context))
      context = context->getParent();
    const auto *declaring =
        llvm::dyn_cast_or_null<clang::FunctionDecl>(context);
    if (declaring == nullptr || !declaring->hasBody() ||
        !variable.hasLocalStorage() || llvm::isa<clang::ParmVarDecl>(variable))
      return found->second;
    Given given;
    bool known = true;
    if (const clang::Expr *init = strip(variable.getInit());
        init != nullptr && !makesNothing(init)) {
      const clang::LambdaExpr *lambda = lambdaOf(init);
      known = lambda != nullptr;
      if (known)
        given.lambdas.push_back(lambda);
    }
    given.settled = settles(declaring->getBody(), variable, given,
                            /*inside=*/false) &&
                    known;
    return givenTo[variable.getCanonicalDecl()] = std::move(given);
  }

  /// `init` makes an erased callable that holds nothing: `{}`, `nullptr`.
  [[nodiscard]] static bool makesNothing(const clang::Expr *init) {
    while (const auto *construct =
               llvm::dyn_cast_or_null<clang::CXXConstructExpr>(init)) {
      if (construct->getNumArgs() == 0)
        return true;
      if (construct->getNumArgs() != 1)
        return false;
      init = strip(construct->getArg(0)->IgnoreImplicit());
    }
    return init != nullptr && init->getType()->isNullPtrType();
  }

  /// The type of a local erases one callable: `std::function<void()>`.
  [[nodiscard]] bool erasesOne(clang::QualType type) {
    return kinds.erased(type) && CxxKinds::anyCallable(type);
  }

  /// The lambda `expression` is, or is made from.
  [[nodiscard]] const clang::LambdaExpr *
  lambdaOf(const clang::Expr *expression) {
    expression = strip(expression);
    // (`std::shared_ptr<int> state = state;` is made from itself.)
    llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
    while (expression != nullptr) {
      if (const auto *lambda = llvm::dyn_cast<clang::LambdaExpr>(expression))
        return lambda;
      if (const auto *temporary =
              llvm::dyn_cast<clang::MaterializeTemporaryExpr>(expression)) {
        expression = strip(temporary->getSubExpr());
      } else if (const auto *cast =
                     llvm::dyn_cast<clang::CastExpr>(expression)) {
        expression = strip(cast->getSubExpr());
      } else if (const auto *construct =
                     llvm::dyn_cast<clang::CXXConstructExpr>(expression);
                 construct != nullptr && construct->getNumArgs() == 1) {
        expression = strip(construct->getArg(0));
      } else if (const auto *named =
                     llvm::dyn_cast<clang::DeclRefExpr>(expression)) {
        const clang::VarDecl *variable = variableOf(*named);
        if (variable == nullptr || !variable->hasLocalStorage())
          return nullptr;
        // (The lambda whose body this is, given to itself: `self(self, n)`.)
        if (writtenAs != nullptr && llvm::isa<clang::ParmVarDecl>(variable) &&
            CxxKinds::anyLambda(variable->getType()) &&
            variable->getType().getNonReferenceType()->getAsCXXRecordDecl() ==
                writtenAs->getLambdaClass())
          return writtenAs;
        if (erasesOne(variable->getType()) &&
            !variable->getType()->isReferenceType()) {
          const Given &given = givenOf(*variable);
          return given.settled && given.lambdas.size() == 1
                     ? given.lambdas.front()
                     : nullptr;
        }
        expression = variable->hasInit() && seen.insert(variable).second
                         ? strip(variable->getInit())
                         : nullptr;
      } else {
        return nullptr;
      }
    }
    return nullptr;
  }
  /// Amendment 104: `loan` is a member, of `type`, of the object `change` is
  /// of, and owns nothing: it is where it was after the object has changed.
  [[nodiscard]] bool staysInside(clang::QualType type, const Loan &loan,
                                 const Loan &change) {
    return !type.isNull() && loan.root.field != nullptr &&
           change.root.field == nullptr && loan.root.kind == change.root.kind &&
           loan.depth == 0 && change.depth == 0 &&
           loan.root.beyond == change.root.beyond && !kinds.holdsOwners(type) &&
           !kinds.tracked(type);
  }

  /// An object of the type `place` may own what a callee that has the object
  /// borrows, and a callable changes.
  [[nodiscard]] bool ownsBelow(clang::QualType place) const {
    place = place.getNonReferenceType();
    if (place->isPointerType())
      place = place->getPointeeType();
    return kinds.holdsOwners(place);
  }
  [[nodiscard]] static bool keepsPointers(clang::QualType held) {
    const clang::CXXRecordDecl *record = held->getAsCXXRecordDecl();
    return record != nullptr && record->hasDefinition() &&
           !CxxKinds::pointerClass(held) && !CxxKinds::anyCallable(held) &&
           !CxxKinds::apart(held) &&
           llvm::none_of(record->fields(), [](const clang::FieldDecl *field) {
             return field->getType()->isReferenceType();
           });
  }

  /// RFC 0053, amendment 131: `given` is `*this`, the object of `call`, and
  /// what `change` is of is named by a reference member that the body of the
  /// callee does not use: `list(names, [this](auto &n) { out_ << n; })`.
  /// Amendment 133: or `change` is of any member of the object `loan` is, as
  /// `parameter` (`place` is its type), that the body does not use:
  /// `node.each([&](auto &name) { node.lines.push_back(name); })`.
  [[nodiscard]] bool leavesNamed(const Call &call, const clang::Expr *given,
                                 const clang::ParmVarDecl *parameter,
                                 clang::QualType place, const Loan &loan,
                                 const Loan &change) {
    if (given == nullptr)
      return false;
    const auto leaves = [&](const clang::ParmVarDecl *as,
                            const clang::FieldDecl *field) {
      const bool before = std::exchange(alsoReads, true);
      const bool apart = leavesPart(call, as, field);
      alsoReads = before;
      return apart;
    };
    if (given == call.object &&
        llvm::isa<clang::CXXThisExpr>(given->IgnoreParenImpCasts()) &&
        change.root.kind == RootKind::This && change.root.field != nullptr &&
        change.root.field->getType()->isReferenceType() &&
        leaves(nullptr, change.root.field))
      return true;
    if (place.isNull() || loan.root.except != nullptr || loan.deeper ||
        change.deeper)
      return false;
    place = place.getNonReferenceType();
    if (place->isPointerType())
      place = place->getPointeeType();
    // (Or the object that a pointer owns, given as the pointer.)
    const bool pointer = CxxKinds::apart(place);
    if (pointer && !CxxKinds::shared(place->getAsCXXRecordDecl()))
      place = memberwise(place);
    if (place.isNull())
      return false;
    const clang::FieldDecl *part = nullptr;
    if (loan.depth == 0 && !pointer)
      part = loan.root.field == nullptr ? change.root.field : nullptr;
    else if (loan.root.part == nullptr &&
             change.root.level == loan.depth + (pointer ? 1U : 0U))
      part = change.root.part;
    const clang::CXXRecordDecl *whole = place->getAsCXXRecordDecl();
    const auto *owner =
        part == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::CXXRecordDecl>(part->getParent());
    return whole != nullptr && owner != nullptr && whole->hasDefinition() &&
           (whole->getCanonicalDecl() == owner->getCanonicalDecl() ||
            whole->isDerivedFrom(owner)) &&
           leaves(parameter, part);
  }

  /// RFC 0068, amendment 4: the body of the callee uses the `field` of what
  /// `parameter` refers to only where it calls `callable` with the object,
  /// whose own body is checked: `f(node); for (auto &kid : node.kids) ...`.
  [[nodiscard]] bool leavesCalled(const Call &call,
                                  const clang::ParmVarDecl *parameter,
                                  const clang::ParmVarDecl *callable,
                                  const clang::FieldDecl *field) {
    if (parameter == nullptr || callable == nullptr || field == nullptr)
      return false;
    calledWith = callable->getFunctionScopeIndex();
    const bool before = std::exchange(alsoReads, true);
    const bool leaves = leavesPart(call, parameter, field);
    alsoReads = before;
    calledWith.reset();
    return leaves;
  }
  /// The argument by which `call` passes on the parameter `callable`.
  [[nodiscard]] static std::optional<unsigned>
  passedAs(const clang::CallExpr &call, std::optional<unsigned> callable,
           const clang::ParmVarDecl *beside) {
    if (!callable.has_value() || beside == nullptr)
      return std::nullopt;
    for (const unsigned i : llvm::seq(call.getNumArgs())) {
      const clang::Expr *argument = call.getArg(i)->IgnoreParenImpCasts();
      if (const auto *copy = llvm::dyn_cast<clang::CXXConstructExpr>(argument);
          copy != nullptr && copy->getNumArgs() == 1 &&
          copy->getConstructor()->isCopyOrMoveConstructor())
        argument = copy->getArg(0)->IgnoreParenImpCasts();
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(argument);
      const auto *parameter =
          named == nullptr
              ? nullptr
              : llvm::dyn_cast<clang::ParmVarDecl>(named->getDecl());
      if (parameter != nullptr &&
          parameter->getDeclContext() == beside->getDeclContext() &&
          parameter->getFunctionScopeIndex() == *callable)
        return i;
    }
    return std::nullopt;
  }
  /// The parameter that `leavesPart` lets be called with the whole object.
  std::optional<unsigned> calledWith;

  /// RFC 0049, amendment 24: the parameter that takes the place of a
  /// callable's capture of the object `changer`, which `call` may change: the
  /// callback of an event loop is given the loop.
  [[nodiscard]] std::string givenObject(const Call &call,
                                        const clang::Expr &changer,
                                        const clang::Expr &callable) {
    clang::QualType type = changer.getType();
    if (type->isPointerType())
      type = type->getPointeeType();
    const std::string object = (type.isConstQualified() ? "const " : "") +
                               shownType(type.getUnqualifiedType(), ast) + " &";
    const bool member = &changer == call.object;
    const std::string runner =
        member ? typeName(type) + " calls it with '*this'"
               : called(call.callee) + " calls it with " + spell(&changer, ast);
    const bool self =
        llvm::isa<clang::CXXThisExpr>(changer.IgnoreParenImpCasts());
    std::string note = "give the callback a parameter '" + object +
                       "' in place of the capture" + (self ? " of 'this'" : "");
    // (`std::function<void(int)>` takes a `std::function<void(Loop &, int)>`.)
    for (const Call::Argument &argument : call.arguments) {
      const auto *erased =
          argument.expression != &callable || argument.parameter == nullptr
              ? nullptr
              : llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
                    argument.parameter->getType()
                        .getNonReferenceType()
                        ->getAsCXXRecordDecl());
      if (erased == nullptr || !isLibrary(*erased))
        continue;
      const llvm::SmallVector<clang::QualType, 4> named =
          CxxKinds::typeArguments(*erased);
      const auto *signature =
          named.empty() ? nullptr
                        : named.front()->getAs<clang::FunctionProtoType>();
      if (signature == nullptr)
        continue;
      std::string written =
          shownType(signature->getReturnType(), ast) + "(" + object;
      for (const clang::QualType parameter : signature->param_types())
        written += ", " + shownType(parameter, ast);
      note.append(": ").append(called(call.callee)).append(" takes a 'std::");
      note.append(erased->getNameAsString()).append("<").append(written);
      return note.append(")>', and ").append(runner);
    }
    note += ", and let ";
    note += called(call.callee) + " call it with " +
            (member ? "'*this'" : spell(&changer, ast));
    return note;
  }

  /// An iterator, and whether it steps by any number (`v.begin() + n`).
  [[nodiscard]] static std::optional<bool> iterator(clang::QualType type) {
    const clang::CXXRecordDecl *record =
        type.getNonReferenceType()->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition() ||
        !CxxKinds::pointerClass(type) || record->isLambda())
      return std::nullopt;
    const auto has = [&](clang::OverloadedOperatorKind kind) {
      const clang::DeclarationName name =
          record->getASTContext().DeclarationNames.getCXXOperatorName(kind);
      return !record->getDefinition()->lookup(name).empty() ||
             llvm::any_of(record->getDefinition()->bases(),
                          [&](const clang::CXXBaseSpecifier &base) {
                            const clang::CXXRecordDecl *from =
                                base.getType()->getAsCXXRecordDecl();
                            return from != nullptr &&
                                   !from->lookup(name).empty();
                          });
    };
    if (!has(clang::OO_Star) || !has(clang::OO_PlusPlus))
      return std::nullopt;
    return has(clang::OO_Subscript);
  }

  /// The key's type of the element of a map that `type`, an iterator, steps
  /// over: null for another's.
  [[nodiscard]] static clang::QualType keyOf(clang::QualType type) {
    const clang::CXXRecordDecl *record =
        type.getNonReferenceType()->getAsCXXRecordDecl();
    for (const clang::CXXMethodDecl *method :
         record->getDefinition()->methods())
      if (method->getOverloadedOperator() == clang::OO_Star) {
        const auto *element =
            llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
                method->getReturnType()
                    .getNonReferenceType()
                    ->getAsCXXRecordDecl());
        if (element == nullptr || !element->isInStdNamespace() ||
            element->getName() != "pair")
          return {};
        const clang::QualType key = CxxKinds::typeArguments(*element).front();
        return key.isConstQualified() ? key.getUnqualifiedType()
                                      : clang::QualType();
      }
    return {};
  }

  /// RFC 0049, amendment 24: what to write instead of a call given both an
  /// object it may change and `other`, which points into the object, or
  /// `holds` it.
  std::string apartNote(const Call &call, const clang::Expr &changer,
                        const clang::Expr &other, bool holds) {
    const clang::QualType given = other.getType();
    if (CxxKinds::anyCallable(given) || lambdaOf(&other) != nullptr)
      return givenObject(call, changer, other);
    // (As it is written, without the conversion to the parameter.)
    const clang::Expr &written = *other.IgnoreUnlessSpelledInSource();
    const std::string callee = called(call.callee);
    const std::string again = ", and let " + callee + " find it again";
    if (const std::optional<bool> steps = iterator(given)) {
      const bool named = llvm::isa<clang::DeclRefExpr>(written);
      if (const clang::QualType key = keyOf(given); !key.isNull())
        return "pass the element's key in place of the iterator" +
               (named ? " ('const " + shownType(key, ast) +
                            " key = " + bare(&written) + "->first;', a copy)"
                      : std::string(", a copy of it")) +
               again;
      if (*steps)
        return "pass the element's index in place of the iterator" + again;
      return "pass what the element is found by (a key, an index) in place of "
             "the iterator" +
             again + "; or change the object here, where the iterator is";
    }
    const clang::ParmVarDecl *parameter = nullptr;
    for (const Call::Argument &argument : call.arguments)
      if (argument.expression == &other)
        parameter = argument.parameter;
    // A copy does for what the callee only reads.
    if (const std::string copy = copyFor(parameter, written);
        !copy.empty() && !keeps(parameter)) {
      const std::string text = copy + "(" + bare(&written) + ")";
      Want wanted;
      wanted.kind = Want::Kind::Write;
      wanted.level = "likely";
      wanted.aspect = "argument";
      wanted.fact = "copy";
      const clang::SourceLocation end = clang::Lexer::getLocForEndOfToken(
          written.getEndLoc(), 0, ast.getSourceManager(), ast.getLangOpts());
      if (emit && end.isValid() && !written.getBeginLoc().isMacroID() &&
          !function.isTemplateInstantiation()) {
        wanted.insertions = {{written.getBeginLoc(), copy + "("}, {end, ")"}};
        wanted.description = "pass a copy, '" + text + "'";
        kinds.want(call.at, std::move(wanted));
      }
      return "pass a copy, '" + text + "': what " + callee +
             " changes may end what " + spell(&written, ast) + " refers to";
    }
    if (llvm::isa<clang::CXXThisExpr>(written) || parameter == nullptr)
      return "copy what the call needs into a local first, or pass only the "
             "object the callee changes" +
             linkedNote(given);
    if (holds)
      return "leave out " + spell(&changer, ast) + ", which " + callee +
             " reaches through " + spell(&written, ast) + "; or let " + callee +
             " take only the other members it uses, not all of " +
             spell(&written, ast);
    return "leave out " + spell(&written, ast) + again +
           " (by its key or its index, if it is an element); or let " + callee +
           " take only what it changes, not all of " + spell(&changer, ast) +
           linkedNote(given);
  }

  /// RFC 0068: what else there is for a class whose objects keep pointers to
  /// one another (`Node *parent`).
  [[nodiscard]] static std::string linkedNote(clang::QualType given) {
    given = given.getNonReferenceType();
    if (given->isPointerType())
      given = given->getPointeeType();
    const clang::CXXRecordDecl *record = given->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr || isLibrary(*record) || CxxKinds::aliased(record) ||
        llvm::none_of(record->fields(), [&](const clang::FieldDecl *field) {
          return field->getType()->isPointerType() &&
                 field->getType()->getPointeeType()->isRecordType() &&
                 CxxKinds::related(given, field->getType());
        }))
      return "";
    return "; or, as each '" + record->getNameAsString() +
           "' keeps a pointer to another, declare the class WEAVEC_ALIASED";
  }

  /// The type of a copy to pass to `parameter` in place of `other`, which it
  /// only reads, as written; empty if there is none.
  [[nodiscard]] std::string copyFor(const clang::ParmVarDecl *parameter,
                                    const clang::Expr &other) const {
    if (parameter == nullptr || parameter->getType()->isPointerType())
      return "";
    const clang::QualType type = parameter->getType();
    const clang::QualType given =
        other.getType().getNonReferenceType().getUnqualifiedType();
    const clang::QualType plain =
        type.getNonReferenceType().getUnqualifiedType();
    // (`std::string_view s`, for a std::string.)
    if (!type->isReferenceType() && kinds.view(type) && !kinds.tracked(given) &&
        !iterator(type).has_value() && copyable(given))
      return shownType(given, ast);
    if (!type->isReferenceType() ||
        !type->getPointeeType().isConstQualified() ||
        !clang::ASTContext::hasSameUnqualifiedType(plain, given) ||
        kinds.tracked(given) || !copyable(given))
      return "";
    return shownType(plain, ast);
  }

  /// The program can write a copy of an object of `type`.
  [[nodiscard]] static bool copyable(clang::QualType type) {
    llvm::SmallPtrSet<const clang::CXXRecordDecl *, 8> seen;
    return copyable(type, seen);
  }
  [[nodiscard]] static bool
  copyable(clang::QualType type,
           llvm::SmallPtrSetImpl<const clang::CXXRecordDecl *> &seen) {
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition() || record->isAbstract() ||
        record->isLambda())
      return false;
    record = record->getDefinition();
    // (A `struct Node` with a `std::vector<Node>`.)
    if (!seen.insert(record).second)
      return true;
    if (!record->needsImplicitCopyConstructor() &&
        llvm::none_of(
            record->ctors(), [](const clang::CXXConstructorDecl *each) {
              return each->isCopyConstructor() && !each->isDeleted() &&
                     each->getAccess() == clang::AS_public;
            }))
      return false;
    if (const auto *specialization =
            llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record))
      for (const clang::QualType argument :
           CxxKinds::typeArguments(*specialization))
        if (argument->isRecordType() && !copyable(argument, seen))
          return false;
    // (How the library keeps its elements says nothing: libc++'s containers.)
    if (isLibrary(*record))
      return true;
    return llvm::all_of(record->fields(), [&](const clang::FieldDecl *field) {
      return !field->getType()->isRecordType() ||
             copyable(field->getType(), seen);
    });
  }

  /// Whether the body of `function`, if the unit has it, never reaches
  /// `field` of the object `parameter` refers to (`*this` if null): it uses
  /// the object only to name other members, or to call member functions of
  /// which the same holds.
  [[nodiscard]] bool leavesPart(const clang::FunctionDecl *callee,
                                const clang::ParmVarDecl *parameter,
                                const clang::FieldDecl *field) {
    llvm::SmallPtrSet<const clang::Decl *, 8> seen;
    return leavesPart(callee, parameter, field, seen);
  }

  /// The same of the function a call runs: each of the lambdas a local callable
  /// was given (amendment 85).
  [[nodiscard]] bool leavesPart(const Call &call,
                                const clang::ParmVarDecl *parameter,
                                const clang::FieldDecl *field) {
    if (parameter == nullptr || call.object == nullptr ||
        call.method == nullptr ||
        call.method->getOverloadedOperator() != clang::OO_Call ||
        !erasesOne(objectType(call)))
      return leavesPart(call.callee, parameter, field);
    // (The erased callable takes the lambda's arguments in one pack.)
    const auto *const given =
        llvm::find_if(call.arguments, [&](const Call::Argument &argument) {
          return argument.parameter == parameter;
        });
    const auto index = static_cast<unsigned>(given - call.arguments.begin());
    const auto lambdas = lambdasOf(call.object);
    return !lambdas.empty() && given != call.arguments.end() &&
           llvm::all_of(lambdas, [&](const clang::LambdaExpr *lambda) {
             const clang::CXXMethodDecl *run = lambda->getCallOperator();
             return !lambda->isGenericLambda() && index < run->getNumParams() &&
                    leavesPart(run, run->getParamDecl(index), field);
           });
  }

  /// Amendment 66: a call given the whole object `mine` is in, of the type
  /// `place`, as `parameter` (its object if null) leaves alone the member
  /// that `theirs` points into: `lift.step(*this)`, in a loop over `lifts_`.
  [[nodiscard]] bool leavesMember(const Call &call,
                                  const clang::ParmVarDecl *parameter,
                                  clang::QualType place, const Loan &mine,
                                  const Loan &theirs) {
    if (place.isNull() || mine.root.field != nullptr || mine.depth != 0 ||
        mine.root.beyond || theirs.root.field == nullptr)
      return false;
    const auto *whole = place.getNonReferenceType()->getAsCXXRecordDecl();
    const auto *owner =
        llvm::dyn_cast<clang::CXXRecordDecl>(theirs.root.field->getParent());
    return whole != nullptr && owner != nullptr && whole->hasDefinition() &&
           (whole->getCanonicalDecl() == owner->getCanonicalDecl() ||
            whole->isDerivedFrom(owner)) &&
           leavesPart(call, parameter, theirs.root.field);
  }

  [[nodiscard]] bool
  leavesPart(const clang::FunctionDecl *callee,
             const clang::ParmVarDecl *parameter, const clang::FieldDecl *field,
             llvm::SmallPtrSetImpl<const clang::Decl *> &seen) {
    const clang::FunctionDecl *defined = nullptr;
    if (callee == nullptr || field == nullptr || !callee->hasBody(defined) ||
        isLibrary(*defined) ||
        llvm::isa<clang::CXXConstructorDecl, clang::CXXDestructorDecl>(
            defined) ||
        llvm::isa<clang::CoroutineBodyStmt>(defined->getBody()))
      return false;
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(defined);
    if (method != nullptr && method->isVirtual())
      return false;
    const clang::Decl *read = defined;
    if (parameter == nullptr) {
      if (method == nullptr || method->isStatic())
        return false;
    } else {
      if (parameter->getFunctionScopeIndex() >= defined->getNumParams())
        return false;
      parameter = defined->getParamDecl(parameter->getFunctionScopeIndex());
      read = parameter;
    }
    // (One that calls itself says no more than its first look.)
    if (!seen.insert(read).second)
      return true;
    if (seen.size() > 32)
      return false;
    return leavesPart(defined->getBody(), parameter, field, seen);
  }

  [[nodiscard]] bool
  leavesPart(const clang::Stmt *statement, const clang::ParmVarDecl *parameter,
             const clang::FieldDecl *field,
             llvm::SmallPtrSetImpl<const clang::Decl *> &seen) {
    if (statement == nullptr)
      return true;
    const auto whole = [&](const clang::Expr *expression) {
      expression = expression->IgnoreParenImpCasts();
      if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(expression);
          unary != nullptr && unary->getOpcode() == clang::UO_Deref)
        expression = unary->getSubExpr()->IgnoreParenImpCasts();
      if (parameter == nullptr)
        return llvm::isa<clang::CXXThisExpr>(expression);
      // (`node->names` of a `const std::unique_ptr<Node> &node`.)
      if (const auto *op =
              llvm::dyn_cast<clang::CXXOperatorCallExpr>(expression);
          alsoReads && op != nullptr && op->getNumArgs() == 1 &&
          (op->getOperator() == clang::OO_Arrow ||
           op->getOperator() == clang::OO_Star) &&
          CxxKinds::apart(op->getArg(0)->getType()))
        expression = op->getArg(0)->IgnoreParenImpCasts();
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(expression);
      return named != nullptr && named->getDecl() == parameter;
    };
    // (A read of the part leaves it as it is.)
    if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(statement);
        cast != nullptr &&
        (alsoReads ? cast->getCastKind() == clang::CK_LValueToRValue &&
                         cast->getType()->isArithmeticType()
                   : cast->getCastKind() == clang::CK_LValueToRValue ||
                         cast->getType().isConstQualified()))
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(
              cast->getSubExpr()->IgnoreParens());
          member != nullptr && whole(member->getBase()) &&
          member->getMemberDecl()->getCanonicalDecl() ==
              field->getCanonicalDecl())
        return true;
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(statement);
        member != nullptr && whole(member->getBase())) {
      if (const auto *method =
              llvm::dyn_cast<clang::CXXMethodDecl>(member->getMemberDecl())) {
        const std::optional<unsigned> outer = std::exchange(calledWith, {});
        const bool leaves =
            method->isStatic() || leavesPart(method, nullptr, field, seen);
        calledWith = outer;
        return leaves;
      }
      // (A callable that captured the object, in another of its members, may
      // reach this one: amendment 83.)
      const auto *named =
          llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
      return member->getMemberDecl()->getCanonicalDecl() !=
                 field->getCanonicalDecl() &&
             (named == nullptr || !kinds.ownCallable(*named) ||
              kinds.ownCallable(*field));
    }
    if (const auto *expression = llvm::dyn_cast<clang::Expr>(statement);
        expression != nullptr && whole(expression))
      return false;
    // (To the callable, by which `leavesCalled` asks.)
    if (const auto *call =
            llvm::dyn_cast<clang::CXXOperatorCallExpr>(statement);
        call != nullptr && calledWith.has_value() &&
        call->getOperator() == clang::OO_Call)
      if (const auto *run = llvm::dyn_cast<clang::DeclRefExpr>(
              call->getArg(0)->IgnoreParenImpCasts());
          run != nullptr && parameter != nullptr &&
          llvm::isa<clang::ParmVarDecl>(run->getDecl()) &&
          run->getDecl()->getDeclContext() == parameter->getDeclContext() &&
          llvm::cast<clang::ParmVarDecl>(run->getDecl())
                  ->getFunctionScopeIndex() == *calledWith)
        return llvm::all_of(llvm::drop_begin(call->arguments()),
                            [&](const clang::Expr *argument) {
                              return whole(argument) ||
                                     leavesPart(argument, parameter, field,
                                                seen);
                            });
    // (Given on as a whole: what the function it is given to does with it.)
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(statement);
        call != nullptr && !llvm::isa<clang::CXXOperatorCallExpr>(call) &&
        call->getDirectCallee() != nullptr) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      for (unsigned i = 0; i < call->getNumArgs(); ++i) {
        const clang::Expr *argument = call->getArg(i);
        if (!whole(argument)) {
          if (!leavesPart(argument, parameter, field, seen))
            return false;
          continue;
        }
        if (i >= callee->getNumParams() ||
            !callee->getParamDecl(i)->getType()->isReferenceType())
          return false;
        const std::optional<unsigned> outer = calledWith;
        calledWith = passedAs(*call, outer, parameter);
        const bool leaves =
            leavesPart(callee, callee->getParamDecl(i), field, seen);
        calledWith = outer;
        if (!leaves)
          return false;
      }
      return leavesPart(call->getCallee(), parameter, field, seen);
    }
    // (What a lambda captures is what its body names.)
    if (const auto *lambda = llvm::dyn_cast<clang::LambdaExpr>(statement)) {
      for (const auto &[capture, made] :
           llvm::zip(lambda->captures(), lambda->capture_inits()))
        if (capture.capturesVariable() &&
            capture.getCapturedVar()->isInitCapture() &&
            !leavesPart(made, parameter, field, seen))
          return false;
      return llvm::all_of(bodiesOf(*lambda), [&](const clang::Stmt *instance) {
        return leavesPart(instance, parameter, field, seen);
      });
    }
    return llvm::all_of(statement->children(), [&](const clang::Stmt *child) {
      return leavesPart(child, parameter, field, seen);
    });
  }

  /// A class that is only the lambdas it derives from: the `overloaded{...}`
  /// a `std::visit` is given.
  [[nodiscard]] static bool onlyLambdas(const clang::CXXRecordDecl *record) {
    return record != nullptr && record->hasDefinition() &&
           record->getNumBases() != 0 && record->field_empty() &&
           llvm::none_of(record->methods(),
                         [](const clang::CXXMethodDecl *method) {
                           return method->isUserProvided();
                         }) &&
           llvm::all_of(record->bases(),
                        [](const clang::CXXBaseSpecifier &base) {
                          return CxxKinds::anyLambda(base.getType());
                        });
  }

  /// The lambdas a call of `expression` runs: it is one, or an object of a
  /// class that is only lambdas, made here. None when it may run anything
  /// else.
  [[nodiscard]] llvm::SmallVector<const clang::LambdaExpr *, 4>
  lambdasOf(const clang::Expr *expression) {
    if (const clang::LambdaExpr *lambda = lambdaOf(expression))
      return {lambda};
    if (expression == nullptr)
      return {};
    // (One of several a local callable was given.)
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
            expression->IgnoreParenImpCasts()))
      if (const clang::VarDecl *variable = variableOf(*named);
          variable != nullptr && variable->hasLocalStorage() &&
          !variable->getType()->isReferenceType() &&
          erasesOne(variable->getType()))
        if (const Given &given = givenOf(*variable); given.settled)
          return {given.lambdas.begin(), given.lambdas.end()};
    // (A call of one of them is a call on a base of the object.)
    expression = expression->IgnoreParenImpCasts();
    if (!onlyLambdas(
            expression->getType().getNonReferenceType()->getAsCXXRecordDecl()))
      return {};
    for (unsigned step = 0; expression != nullptr && step < 16; ++step) {
      expression = strip(expression);
      if (const auto *temporary =
              llvm::dyn_cast_or_null<clang::MaterializeTemporaryExpr>(
                  expression)) {
        expression = temporary->getSubExpr();
      } else if (const auto *cast =
                     llvm::dyn_cast_or_null<clang::CastExpr>(expression)) {
        expression = cast->getSubExpr();
      } else if (const auto *construct =
                     llvm::dyn_cast_or_null<clang::CXXConstructExpr>(
                         expression);
                 construct != nullptr && construct->getNumArgs() == 1) {
        expression = construct->getArg(0);
      } else if (const auto *named =
                     llvm::dyn_cast_or_null<clang::DeclRefExpr>(expression)) {
        const clang::VarDecl *variable = variableOf(*named);
        expression = variable != nullptr && variable->hasLocalStorage()
                         ? variable->getInit()
                         : nullptr;
      } else {
        break;
      }
    }
    llvm::ArrayRef<const clang::Expr *> parts;
    if (const auto *list =
            llvm::dyn_cast_or_null<clang::InitListExpr>(expression))
      parts = list->inits();
    else if (const auto *made =
                 llvm::dyn_cast_or_null<clang::CXXParenListInitExpr>(
                     expression))
      parts = made->getInitExprs();
    llvm::SmallVector<const clang::LambdaExpr *, 4> lambdas;
    for (const clang::Expr *part : parts) {
      const clang::LambdaExpr *lambda = lambdaOf(part);
      if (lambda == nullptr)
        return {};
      lambdas.push_back(lambda);
    }
    return lambdas;
  }

  /// A callable, or a container of them, of the library puts the callable
  /// `argument` in itself, and does not call it: `tasks.push_back([&] { … })`.
  [[nodiscard]] bool keepsArgument(const Call &call,
                                   const Call::Argument &argument) {
    return call.object != nullptr && call.method != nullptr &&
           isLibrary(*call.method) && keepsCallables(objectType(call)) &&
           (CxxKinds::anyCallable(argument.expression->getType()) ||
            keepsCallables(argument.expression->getType())) &&
           keepsArguments(call);
  }

  /// `call`, of a member function of the library, puts what it is given in its
  /// object.
  [[nodiscard]] static bool keepsArguments(const Call &call) {
    const clang::CXXMethodDecl *method = call.method;
    return method->getOverloadedOperator() == clang::OO_Equal ||
           llvm::any_of(std::array{"takes", "adds", "makes", "rehashes"},
                        [&](llvm::StringRef clause) {
                          return CxxKinds::memberIs(*method, pointerType(call),
                                                    clause);
                        });
  }

  /// A function of the library that changes the callable it is given, and does
  /// not call it: `std::swap(f, g)`.
  [[nodiscard]] bool swapsArgument(const Call &call,
                                   const Call::Argument &argument) {
    if (call.callee == nullptr || !isStandard(*call.callee) ||
        argument.parameter == nullptr ||
        !keepsCallables(argument.expression->getType()))
      return false;
    const clang::FunctionDecl *pattern =
        call.callee->getTemplateInstantiationPattern();
    const unsigned index = argument.parameter->getFunctionScopeIndex();
    const clang::QualType written =
        pattern != nullptr && index < pattern->getNumParams()
            ? pattern->getParamDecl(index)->getType()
            : argument.parameter->getType();
    return written->isLValueReferenceType() &&
           !written->getPointeeType().isConstQualified();
  }

  /// Amendment 95: what a callee may end with a change of its object that the
  /// lambdas `callable` holds use when it calls them: where the views they
  /// captured point, by copy or by reference. An object that one names is
  /// looked into again. `changes` says what a member function changes, if its
  /// body does; else it is all of `target`. Nothing where `callable` holds what
  /// the function does not see.
  [[nodiscard]] std::optional<const Loan *>
  endsCaptured(const Flow &flow, const clang::Expr *callable,
               const Value &target, const std::optional<MemberFacts> &changes) {
    const auto lambdas = lambdasOf(callable);
    if (lambdas.empty())
      return std::nullopt;
    Value plain;
    Value iterators;
    for (const clang::LambdaExpr *lambda : lambdas) {
      const Value all = captured(flow, *lambda);
      plain.add(all);
      for (const clang::LambdaCapture &capture : lambda->captures()) {
        if (!capture.capturesVariable())
          continue;
        const auto *variable =
            llvm::dyn_cast<clang::VarDecl>(capture.getCapturedVar());
        if (variable == nullptr || !kinds.tracked(variable->getType()) ||
            variable->getType()->isReferenceType() ||
            onlyPolymorphic(variable->getType()))
          continue;
        const Value held = borrowOf(flow, *variable);
        plain.add(held);
        if (!plainReference(typeOf(*variable)))
          iterators.add(held);
      }
    }
    const auto ends = [&](const Value &objects,
                          const Value &used) -> const Loan * {
      for (const Loan &mine : objects.loans)
        for (const Loan &theirs : used.loans)
          if (mine.root.kind != RootKind::Guard && theirs.depth > mine.depth &&
              mine.root.overlaps(theirs.root) &&
              (mine.root.field != nullptr || !lasting(theirs)))
            return &mine;
      return nullptr;
    };
    if (!changes.has_value())
      return ends(target, plain);
    for (const MemberFacts::Change &change : changes->changes)
      if (change.ends != Ends::Nothing &&
          ends(placed(target, change.object),
               change.ends == Ends::Iterators ? iterators : plain) != nullptr)
        return ends(target, plain);
    return nullptr;
  }

  /// The type of the borrow that a parameter bound to `given` is.
  [[nodiscard]] clang::QualType borrowed(const clang::Expr *given) const {
    const clang::QualType type = given->getType();
    return given->isGLValue() ? ast.getLValueReferenceType(type) : type;
  }

  /// A borrow of this type names an object that owns something, itself or
  /// through what it refers to: a change of it can end what is found in it.
  /// (Two objects may write to one stream, or count in one integer.)
  [[nodiscard]] bool leadsToOwners(clang::QualType borrow) {
    llvm::SmallVector<clang::QualType, 4> named;
    if (!kinds.namedBy(borrow, named))
      return true;
    llvm::SmallPtrSet<const clang::Type *, 8> seen;
    for (std::size_t at = 0; at < named.size(); ++at) {
      const clang::QualType object = named[at].getNonReferenceType();
      if (!seen.insert(object.getCanonicalType().getTypePtr()).second)
        continue;
      if (kinds.lendsParts(object))
        return true;
      if (kinds.tracked(object) && !kinds.namedBy(object, named))
        return true;
    }
    return false;
  }

  /// Two places that are never one, nor one in the other, by how they are
  /// written: elements at different constant indexes, or at `i` and `i + 1`;
  /// different members of a class whose objects are in no other of it.
  [[nodiscard]] bool otherPlace(const clang::Expr &left,
                                const clang::Expr &right) {
    // (`items[i] = std::move(items[i - 1]);`)
    const auto written = [](const clang::Expr &place) {
      const clang::Expr *at = place.IgnoreParenImpCasts();
      const auto *call = llvm::dyn_cast<clang::CallExpr>(at);
      return call != nullptr && call->getNumArgs() == 1 && passesThrough(*call)
                 ? call->getArg(0)->IgnoreParenImpCasts()
                 : at;
    };
    const clang::Expr *one = written(left);
    const clang::Expr *two = written(right);
    if (const auto *field = llvm::dyn_cast<clang::MemberExpr>(one))
      if (const auto *second = llvm::dyn_cast<clang::MemberExpr>(two);
          second != nullptr &&
          llvm::isa<clang::FieldDecl>(field->getMemberDecl()) &&
          llvm::isa<clang::FieldDecl>(second->getMemberDecl())) {
        const auto *record = llvm::cast<clang::CXXRecordDecl>(
            field->getMemberDecl()->getDeclContext());
        if (record != second->getMemberDecl()->getDeclContext())
          return false;
        return field->getMemberDecl() == second->getMemberDecl()
                   ? otherPlace(*field->getBase(), *second->getBase())
                   : !kinds.ownsItsOwn(ast.getCanonicalTagType(record));
      }
    const auto [container, index] = subscript(one);
    const auto [other, at] = subscript(two);
    if (index == nullptr || at == nullptr ||
        spell(container, ast) != spell(other, ast) ||
        container->HasSideEffects(ast))
      return false;
    const auto offset = [&](const clang::Expr *from)
        -> std::pair<std::string, std::optional<llvm::APSInt>> {
      from = from->IgnoreParenImpCasts();
      if (const auto value = from->getIntegerConstantExpr(ast))
        return {"", value};
      if (from->HasSideEffects(ast))
        return {"", std::nullopt};
      if (const auto *sum = llvm::dyn_cast<clang::BinaryOperator>(from);
          sum != nullptr && sum->isAdditiveOp())
        if (auto by = sum->getRHS()->getIntegerConstantExpr(ast))
          return {spell(sum->getLHS()->IgnoreParenImpCasts(), ast),
                  sum->getOpcode() == clang::BO_Add ? *by : -*by};
      return {spell(from, ast), llvm::APSInt::get(0)};
    };
    const auto [base, by] = offset(index);
    const auto [second, step] = offset(at);
    return by.has_value() && step.has_value() && base == second &&
           !llvm::APSInt::isSameValue(*by, *step);
  }

  /// The container and the index of `v[i]` or `v.at(i)`; null for another
  /// expression.
  [[nodiscard]] static std::pair<const clang::Expr *, const clang::Expr *>
  subscript(const clang::Expr *expression) {
    if (const auto *array =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(expression))
      return {array->getBase(), array->getIdx()};
    if (const auto *call =
            llvm::dyn_cast<clang::CXXOperatorCallExpr>(expression);
        call != nullptr && call->getOperator() == clang::OO_Subscript &&
        call->getNumArgs() == 2)
      return {call->getArg(0), call->getArg(1)};
    if (const auto *call = llvm::dyn_cast<clang::CXXMemberCallExpr>(expression);
        call != nullptr && call->getNumArgs() == 1 &&
        call->getMethodDecl() != nullptr && isLibrary(*call->getMethodDecl()) &&
        call->getArg(0)->getType()->isIntegralOrEnumerationType() &&
        call->getMethodDecl()->getReturnType()->isLValueReferenceType())
      return {call->getImplicitObjectArgument(), call->getArg(0)};
    return {nullptr, nullptr};
  }

  /// The type of `given`, an argument of `call` or its object: the object's
  /// for one that is called through a pointer (`this`).
  [[nodiscard]] static clang::QualType placeType(const Call &call,
                                                 const clang::Expr &given) {
    const clang::QualType type = given.getType();
    return &given == call.object && type->isPointerType()
               ? type->getPointeeType()
               : type;
  }

  /// Amendment 109: what `call` may change through what `given`, an argument or
  /// its object, refers to. Nothing if the unit has the callee's body, and that
  /// changes nothing it is given; a constructor may keep it beside the rest.
  [[nodiscard]] Value changedThrough(const Flow &flow, const Call &call,
                                     const clang::Expr &given, bool member) {
    const clang::QualType type = placeType(call, given);
    if (CxxKinds::anyCallable(type) || !writable(type))
      return {};
    if (call.callee != nullptr &&
        !llvm::isa<clang::CXXConstructorDecl>(call.callee)) {
      const std::optional<MemberFacts> facts = member && call.method != nullptr
                                                   ? factsOf(call)
                                                   : factsOf(*call.callee);
      // (What it changes of its parameters, they lead to.)
      if (facts.has_value() && !facts->runs &&
          !(&given == call.object ? facts->changesHeld : facts->changesGiven))
        return {};
    }
    const auto written = [&](Value value) {
      llvm::erase_if(value.loans, [](const Loan &loan) { return loan.reads; });
      return deepen(flow, std::move(value));
    };
    if (&given != call.object)
      return written(onlyPolymorphic(type) && !given.isPRValue()
                         ? known(flow, &given)
                         : points(flow, &given));
    if (!writesThroughObject(call) || leavesHeld(call))
      return {};
    if (!llvm::isa<clang::CXXThisExpr>(given.IgnoreParenImpCasts()))
      return written(onlyPolymorphic(type)
                         ? known(flow, &given)
                         : viewOf(flow, objectOf(flow, call)));
    Value own;
    if (!onlyPolymorphic(type))
      own.add({.root = {.kind = RootKind::This, .beyond = true}, .depth = 0});
    return own;
  }

  /// The object that a temporary, given as `expression`, was converted from;
  /// itself if it was not; null if it is no temporary.
  [[nodiscard]] static const clang::Expr *
  madeFromOne(const clang::Expr &expression) {
    const clang::Expr *made = &expression;
    bool temporary = false;
    while (true) {
      made = made->IgnoreParens();
      if (llvm::isa<clang::ImplicitCastExpr, clang::CXXFunctionalCastExpr>(
              made)) {
        made = llvm::cast<clang::CastExpr>(made)->getSubExpr();
      } else if (const auto *kept =
                     llvm::dyn_cast<clang::MaterializeTemporaryExpr>(made)) {
        temporary = true;
        made = kept->getSubExpr();
      } else if (const auto *bound =
                     llvm::dyn_cast<clang::CXXBindTemporaryExpr>(made)) {
        made = bound->getSubExpr();
      } else if (const auto *built =
                     llvm::dyn_cast<clang::CXXConstructExpr>(made);
                 built != nullptr && built->getNumArgs() == 1 &&
                 isLibrary(*built->getConstructor())) {
        made = built->getArg(0);
      } else {
        return temporary && made->getType()->isRecordType() &&
                       !llvm::isa<clang::DeclRefExpr, clang::MemberExpr>(made)
                   ? made
                   : nullptr;
      }
    }
  }

  /// RFC 0043 §5's rule, and the callable a library function is given.
  /// True for an error.
  bool alias(const Flow &flow, const Call &call, const Value *target,
             bool objectChanges, bool starts,
             const std::optional<MemberFacts> &facts,
             const std::optional<Flow> &before) {
    struct Passed {
      Value value;
      bool changer;
      const clang::Expr *expression;
      /// A callable the callee keeps (§5.3 checks it) or a thread runs.
      bool kept = false;
      /// One kept in the object that is called, which it may capture.
      bool own = false;
      /// A callable whose call changes nothing but itself.
      bool apart = false;
      /// What the callables in an object passed by reference hold.
      Value held = {};
      /// The type of the object the loans designate; none where they are what
      /// a view or a callable passed by value holds.
      clang::QualType place;
      /// The parameter it is; none for the call's object.
      const clang::ParmVarDecl *parameter = nullptr;
    };
    llvm::SmallVector<Passed, 4> passed;
    const bool library = call.callee != nullptr && isLibrary(*call.callee);
    // (A call of the library's callable gives the program's what it is given.)
    const bool erased =
        call.object != nullptr && call.method != nullptr &&
        call.method->getOverloadedOperator() == clang::OO_Call &&
        erasesOne(objectType(call));
    if (target != nullptr && call.object != nullptr)
      passed.push_back({.value = *target,
                        .changer = objectChanges,
                        .expression = call.object,
                        .place = objectType(call)});
    for (const Call::Argument &argument : call.arguments) {
      const clang::Expr *expression = argument.expression;
      const clang::QualType given = expression->getType();
      const bool own = ownSink(expression) != nullptr;
      Value value;
      Value inside;
      clang::QualType place;
      if (argument.parameter != nullptr &&
          argument.parameter->getType()->isReferenceType() &&
          expression->isGLValue()) {
        value = kinds.pureView(given) ? points(flow, expression)
                                      : object(flow, expression);
        if (!kinds.pureView(given)) {
          place = given;
          if (CxxKinds::anyCallable(given))
            inside = points(flow, expression);
        }
      } else if (given->isPointerType() || kinds.tracked(given)) {
        value = points(flow, expression);
        if (given->isPointerType())
          place = given->getPointeeType();
      } else if (argument.parameter != nullptr && expression->isGLValue() &&
                 kinds.pureView(argument.parameter->getType())) {
        // (`std::invoke` converts a string to a view of it.)
        value = object(flow, expression).inside();
      }
      passed.push_back({.value = value,
                        .changer = changedBy(call, argument) != Change::Nothing,
                        .expression = expression,
                        .kept = starts || keeps(argument.parameter) || own ||
                                keepsArgument(call, argument) ||
                                swapsArgument(call, argument),
                        .own = own,
                        .apart = changesOnlyItself(argument),
                        .held = inside,
                        .place = place,
                        .parameter = argument.parameter});
    }
    // RFC 0068 §2: a pointer or a reference to an object of an aliased class,
    // which the callee may use whatever it changes. (Or an owner that holds
    // nothing else, given by value: `node->append(parse(text))`.)
    const auto refers = [&](const Passed &each) {
      if (!library && each.parameter != nullptr && each.expression != nullptr &&
          each.expression->getType()->isRecordType() &&
          !each.parameter->getType()->isReferenceType())
        return kinds.refersToAliased(each.parameter->getType());
      // (Or a temporary made from such: an event that says which node changed,
      // converted to a `std::variant` of events.)
      if (!library && each.parameter != nullptr && each.expression != nullptr &&
          each.parameter->getType()->isReferenceType())
        if (const clang::Expr *made = madeFromOne(*each.expression);
            made != nullptr && kinds.refersToAliased(made->getType()))
          return true;
      return !library && !each.place.isNull() &&
             CxxKinds::aliased(each.place->getAsCXXRecordDecl()) &&
             (each.parameter == nullptr ||
              CxxKinds::pointerLike(each.parameter->getType()));
    };
    // §9, RFC 0052 §5.2 (D5): a callable passed beside what it may
    // change, or a borrow into it, for every callee; a library function is
    // trusted with plain borrows.
    const auto callables = [&](bool below) {
      for (const Passed &callable : passed) {
        // RFC 0053 §2 (D2): every callable, by its loans.
        if (callable.kept || callable.expression == nullptr)
          continue;
        // (Or an object with callables in it, for a callee that may call them:
        // amendment 83.)
        const bool carries = carriesCallables(callable.expression->getType());
        if (carries
                ? !mayCallHeld(call) || callable.expression == call.object ||
                      kinds.ownsCallables(callable.expression->getType())
                : callable.apart ||
                      !CxxKinds::anyCallable(callable.expression->getType()))
          continue;
        Value moved;
        const bool before = std::exchange(byName, below);
        Value changes = carries ? reachedIn(flow, callable.expression)
                                : changedBy(flow, callable.expression, &moved);
        byName = before;
        const std::size_t changed = changes.loans.size();
        changes.loans.append(moved.loans);
        // RFC 0068, amendment 4: a callee may borrow what the object owns that
        // it is given a pointer to. (Not `f` of `f(node)`, which borrows
        // nothing.)
        const auto ofAliased = [&](const Passed &other) {
          const auto changed =
              reachedBy(changes.loans, changes.reference, /*own=*/false);
          return callable.expression != call.object &&
                 llvm::any_of(
                     reachedBy(other.value.loans, other.value.reference,
                               /*own=*/true),
                     [&](Reached place) {
                       place.depth = std::max(place.depth, 1U);
                       return llvm::any_of(changed, [&](const Reached &object) {
                         return (object.field() == nullptr ||
                                 kinds.holdsOwners(
                                     object.field()->getType())) &&
                                endsAliased(place, object, Ends::All, {}) &&
                                !leavesCalled(call, other.parameter,
                                              callable.parameter,
                                              object.field());
                       });
                     });
        };
        for (const Passed &other : passed) {
          if (&other == &callable)
            continue;
          const bool aliased = refers(other);
          if (!below && aliased && ofAliased(other)) {
            error(
                call.at, rule::CallAlias,
                callableName(callable.expression) +
                    " may change what the object that " +
                    spell(other.expression, ast) +
                    " refers to owns, through another pointer to it",
                other.expression->getExprLoc(),
                "collect the changes in a local and apply them after the call");
            return true;
          }
          const bool closure = lambdaOf(other.expression) != nullptr;
          Value reaches = other.value;
          reaches.loans.append(other.held.loans);
          const std::size_t own = other.value.loans.size();
          for (const auto &[at, loan] : llvm::enumerate(reaches.loans))
            for (const auto &[which, change] : llvm::enumerate(changes.loans)) {
              // (An object that is passed, not what is captured or held.)
              const bool given = at < own && !closure;
              bool deep = false;
              if (below)
                deep = given && loan.depth < change.depth &&
                       !other.place.isNull() && ownsBelow(other.place);
              else if (!given || loan.root.except != nullptr)
                deep = loan.depth > change.depth;
              else
                deep = loan.depth >= change.depth;
              if (deep && loan.root.overlaps(change.root) &&
                  change.root.kind != RootKind::Guard &&
                  !(given && staysInside(other.place, loan, change)) &&
                  !(given &&
                    leavesNamed(call, other.expression, other.parameter,
                                other.place, loan, change)) &&
                  !(aliased &&
                    leavesCalled(call, other.parameter, callable.parameter,
                                 change.root.field))) {
                if (which >= changed && given && !other.place.isNull() &&
                    outlasts(call, callable.parameter, *callable.expression,
                             other.parameter))
                  continue;
                error(call.at, rule::CallAlias,
                      callableName(callable.expression) + " may change " +
                          nameOf(change.root) + ", which is passed with it",
                      other.expression->getExprLoc(),
                      "collect the changes in a local and apply them after "
                      "the call" +
                          (library
                               ? std::string()
                               : "; or " + givenObject(call, *other.expression,
                                                       *callable.expression)));
                return true;
              }
            }
        }
      }
      return false;
    };
    if (callables(/*below=*/false))
      return true;
    // Amendment 109: an object that refers to what the callee may change
    // through it, beside a borrow of that: the callee takes them to be apart.
    if (!library && !starts)
      for (const Passed &writer : passed) {
        const Value changes =
            changedThrough(flow, call, *writer.expression, target != nullptr);
        for (const Passed &other : passed) {
          if (&other == &writer || other.expression == nullptr ||
              refers(other) ||
              CxxKinds::anyCallable(other.expression->getType()))
            continue;
          for (const Loan &mine : changes.loans)
            for (const Loan &theirs : other.value.loans)
              // (What a member of a parameter's names is counted from the
              // member; what the parameter leads to, from the parameter.)
              if (mine.root.kind != RootKind::Guard &&
                  (theirs.depth != mine.depth ||
                   (theirs.root.field != nullptr && theirs.root.beyond &&
                    theirs.depth != 0) ||
                   (holderOf(other.expression->getType()).isNull() &&
                    leadsToOwners(borrowed(other.expression)))) &&
                  mine.root.overlaps(theirs.root) &&
                  (kinds.endsThrough(placeType(call, *writer.expression),
                                     borrowed(other.expression),
                                     mine.root.beyond) ||
                   (!other.place.isNull() &&
                    kinds.changesPart(placeType(call, *writer.expression),
                                      other.place)))) {
                const std::string with = spell(other.expression, ast);
                error(call.at, rule::CallAlias,
                      mine.root.kind == RootKind::This && mine.root.beyond
                          ? called(call.callee) +
                                " may change what this object refers to, and " +
                                with + " is passed with it"
                          : called(call.callee) + " may change " +
                                nameOf(mine.root) +
                                through(*writer.expression, mine.root) +
                                ", which is passed with " + with,
                      call.at,
                      "a function takes what it is given to be apart: pass a "
                      "copy of what is read, or only the object that refers to "
                      "it");
                return true;
              }
        }
      }
    // Amendment 106: a polymorphic object that a view of `const` leads to,
    // passed with a borrow into what the object was made from.
    if (mayRunNamed(call)) {
      const auto runsInto = [&](const clang::Expr *view) {
        const Value changes = deepen(flow, namedObjects(flow, view));
        for (const Loan &mine : changes.loans)
          for (const Passed &other : passed)
            for (const Loan &theirs : other.value.loans)
              if (mine.root.kind != RootKind::Guard && !refers(other) &&
                  theirs.depth > mine.depth &&
                  mine.root.overlaps(theirs.root)) {
                error(call.at, rule::CallAlias,
                      spell(other.expression, ast) + " points into " +
                          nameOf(mine.root) + ", which an object that " +
                          spell(view, ast) + " refers to may change when " +
                          called(call.callee) + " calls it",
                      call.at,
                      "pass a copy of what is read; or make the object from "
                      "a reference to 'const'");
                return true;
              }
        return false;
      };
      if ((call.object != nullptr && runsInto(call.object)) ||
          llvm::any_of(call.arguments, [&](const Call::Argument &argument) {
            return runsInto(argument.expression);
          }))
        return true;
    }
    // An object and a part of it: a change of the one ends what a borrow of
    // the other holds, if the part owns something, unless the body the unit
    // has never names that part of the object (`sort(items_)`, a member
    // function that uses only what it is given).
    const auto apart = [&](const Passed &one, const Loan &mine,
                           const Passed &two, const Loan &theirs) {
      const bool first = mine.root.field == nullptr;
      const Passed &whole = first ? one : two;
      return one.place.isNull() || two.place.isNull() ||
             !mine.root.overlaps(theirs.root) ||
             !kinds.holdsOwners((first ? two : one).place) ||
             leavesPart(call, whole.parameter,
                        first ? theirs.root.field : mine.root.field);
    };
    // Amendment 107: whether a change of the one could end the other, by their
    // types: a `Scope` that owns names owns no `Source`.
    const auto endsPlace = [&](const Passed &one, const Passed &two) {
      return one.place.isNull() || two.place.isNull() ||
             CxxKinds::anyCallable(one.place) ||
             CxxKinds::anyCallable(two.place) ||
             kinds.endsThrough(ast.getPointerType(one.place),
                               ast.getPointerType(two.place));
    };
    for (const Passed &changer : passed) {
      if (!changer.changer)
        continue;
      for (const Passed &other : passed) {
        if (&other == &changer || other.own)
          continue;
        const bool reference = refers(other);
        // A library function is trusted with plain borrows, not to keep the
        // callable it runs from what the callable changes: `task_(*this)`
        // may assign `task_`, whose captures it still reads.
        if (library &&
            (!erased || other.expression == call.object ||
             changer.expression == call.object) &&
            (other.place.isNull() || changer.place.isNull() || other.kept ||
             other.apart || !CxxKinds::anyCallable(other.place) ||
             CxxKinds::anyCallable(changer.place)))
          continue;
        if (!other.kept && !library && !reference)
          if (const std::optional<const Loan *> ended = endsCaptured(
                  before.has_value() ? *before : flow, other.expression,
                  changer.value,
                  changer.expression == call.object ? facts : std::nullopt);
              ended.has_value()) {
            if (*ended == nullptr)
              continue;
            error(call.at, rule::CallAlias,
                  spell(other.expression, ast) + " points into " +
                      nameOf((*ended)->root) + ", which " +
                      called(call.callee) + " may change" +
                      through(*changer.expression, (*ended)->root),
                  call.at,
                  apartNote(call, *changer.expression, *other.expression,
                            /*holds=*/false));
            return true;
          }
        for (const Loan &mine : changer.value.loans)
          for (const Loan &theirs : other.value.loans)
            // A borrow below what the callee may change, the same object
            // passed twice, or an object and a part of it that owns
            // something (not two members under one guard).
            if (mine.root.kind != RootKind::Guard &&
                (!reference ||
                 (mine.root.same(theirs.root) && mine.depth == theirs.depth)) &&
                (mine.root.field != nullptr || !lasting(theirs)) &&
                ((((theirs.depth > mine.depth && endsPlace(changer, other)) ||
                   (!changer.place.isNull() &&
                    endsDeeper(theirs, mine, Ends::Into, changer.place,
                               borrowed(other.expression)))) &&
                  mine.root.overlaps(theirs.root) &&
                  !leavesMember(call, changer.parameter, changer.place, mine,
                                theirs)) ||
                 (theirs.depth == 0 && mine.depth == 0 &&
                  (changer.place.isNull() ||
                   !kinds.holdsOwners(changer.place) ||
                   kinds.lendsParts(changer.place)) &&
                  (mine.root.same(theirs.root) ||
                   !apart(changer, mine, other, theirs))))) {
              const bool below = theirs.depth > mine.depth || theirs.deeper ||
                                 mine.root.same(theirs.root);
              const char *how =
                  theirs.root.field != nullptr ? " is a part of " : " holds ";
              if (below)
                how = " points into ";
              const std::string given = spell(other.expression, ast);
              error(call.at, rule::CallAlias,
                    given == nameOf(mine.root)
                        ? given + " is passed twice to " + called(call.callee) +
                              ", which may change it"
                        : given + how + nameOf(mine.root) + ", which " +
                              called(call.callee) + " may change" +
                              through(*changer.expression, mine.root),
                    call.at,
                    library && CxxKinds::anyCallable(other.place)
                        ? "call a copy of the callable, or keep it in a "
                          "'const' member or a 'static const' table, which "
                          "nothing changes while it runs"
                        : apartNote(call, *changer.expression,
                                    *other.expression,
                                    !below && theirs.root.field == nullptr));
              return true;
            }
      }
    }
    // Amendment 109: an element that may be the other one, or that is in the
    // object or the container the other one is.
    const auto element = [&](const Passed &changer, const Loan &mine,
                             const Passed &other, const Loan &theirs) {
      if (library || changer.place.isNull() || other.place.isNull() ||
          mine.depth == 0 || mine.depth < theirs.depth || theirs.deeper ||
          mine.deeper || !mine.root.overlaps(theirs.root) ||
          CxxKinds::anyCallable(changer.place) ||
          CxxKinds::anyCallable(other.place) ||
          !kinds.lendsParts(changer.place))
        return false;
      if (theirs.root.field == nullptr && mine.root.field != nullptr &&
          leavesPart(call, other.parameter, mine.root.field))
        return false;
      const bool holds = kinds.reaches(other.place, changer.place);
      if (mine.depth > theirs.depth)
        return holds;
      return (holds || CxxKinds::related(changer.place, other.place) ||
              kinds.reaches(changer.place, other.place)) &&
             !otherPlace(*changer.expression, *other.expression);
    };
    for (const Passed &changer : passed)
      for (const Passed &other : passed)
        if (changer.changer && &other != &changer && !other.own &&
            !refers(other))
          for (const Loan &mine : changer.value.loans)
            for (const Loan &theirs : other.value.loans)
              if (element(changer, mine, other, theirs)) {
                error(call.at, rule::CallAlias,
                      spell(changer.expression, ast) + ", which " +
                          called(call.callee) + " may change, " +
                          (mine.depth > theirs.depth ? "is a part of "
                                                     : "may be ") +
                          spell(other.expression, ast),
                      call.at,
                      apartNote(call, *changer.expression, *other.expression,
                                /*holds=*/false));
                return true;
              }
    // Amendment 133: what the callable changes in the object, below what the
    // callee is given: `Node &same = *node; each(node, [&] { same.names... })`.
    return !library && callables(/*below=*/true);
  }
  //===--------------------------------------------------------------------===//
  // RFC 0046: reads, thread starts and loans
  //===--------------------------------------------------------------------===//

  /// §5: whether the object `expression` designates (with `pointer`, what
  /// its value points to; with `through`, what the pointer variable it
  /// names points to) is only read where it is used: read, copied, passed
  /// by value or by reference to `const`, given a `const` member function.
  /// With `numbers`, a use of a number in it is one too, a write included.
  [[nodiscard]] bool constUse(const clang::Expr *expression,
                              bool pointer = false, bool through = false,
                              unsigned depth = 0, bool numbers = false) {
    const clang::Expr *at = expression;
    for (unsigned step = 0; step < 64; ++step) {
      // (A list made from braces, as it is written, has no type; a use in a
      // generic lambda nothing calls is not known.)
      if (at->getType().isNull() || at->isTypeDependent())
        return false;
      if (numbers && !pointer &&
          (at->getType()->isArithmeticType() ||
           at->getType()->isEnumeralType()))
        return true;
      // RFC 0046, amendment 47: `store->put(1)`, where the local is a
      // `std::unique_ptr` to an object that threads may change.
      if (sharesObjects && (step != 0 || at == ofOwned) &&
          (pointer ? at->getType()->isPointerType()
                   : at->isGLValue() && at->getType()->isRecordType()) &&
          kinds.shareable(pointer ? at->getType()->getPointeeType()
                                  : at->getType()))
        return true;
      const clang::Stmt *up = parents.getParentIgnoreParens(at);
      if (up == nullptr)
        return false;
      if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(up)) {
        switch (cast->getCastKind()) {
        case clang::CK_LValueToRValue:
          if (pointer || !through || !cast->getType()->isPointerType())
            return true;
          pointer = true;
          through = false;
          break;
        case clang::CK_NoOp:
          if ((pointer ? cast->getType()->getPointeeType().isConstQualified()
                       : cast->getType().isConstQualified()) &&
              !objectOfShallow(*cast))
            return true;
          break;
        case clang::CK_ArrayToPointerDecay:
          pointer = true;
          break;
        case clang::CK_DerivedToBase:
        case clang::CK_UncheckedDerivedToBase:
        case clang::CK_ConstructorConversion:
        case clang::CK_UserDefinedConversion:
          break;
        case clang::CK_PointerToBoolean:
        case clang::CK_PointerToIntegral:
        case clang::CK_ToVoid:
          return true;
        case clang::CK_BitCast:
          // (`tag.get() == handle`, a `void *`.)
          if (const auto *compared =
                  llvm::dyn_cast_or_null<clang::BinaryOperator>(
                      parents.getParentIgnoreParens(cast));
              compared != nullptr && compared->isComparisonOp())
            return true;
          return !pointer;
        default:
          return !pointer;
        }
        at = cast;
        continue;
      }
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(up)) {
        if (member->isArrow() != pointer)
          return false;
        pointer = false;
        if (const auto *method =
                llvm::dyn_cast<clang::CXXMethodDecl>(member->getMemberDecl()))
          return calledConst(*method, parents.getParentIgnoreParens(member),
                             depth, numbers);
        if (const auto *field =
                llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
            field != nullptr && field->isMutable() &&
            kinds.shareable(field->getType()))
          return true;
        at = member;
        continue;
      }
      if (const auto *operation =
              llvm::dyn_cast<clang::CXXOperatorCallExpr>(up);
          operation != nullptr && operation->getNumArgs() != 0 &&
          operation->getArg(0)->IgnoreParens() == at)
        if (const auto *method = llvm::dyn_cast_or_null<clang::CXXMethodDecl>(
                operation->getDirectCallee())) {
          if (pointer)
            return false;
          if (!calledConstStep(*method, operation, at, pointer))
            return method->isConst() || method->isStatic();
          continue;
        }
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(up)) {
        if (passesThrough(*call)) {
          at = call;
          continue;
        }
        const clang::FunctionDecl *callee = call->getDirectCallee();
        const unsigned shift =
            llvm::isa<clang::CXXOperatorCallExpr>(call) &&
                    llvm::isa_and_nonnull<clang::CXXMethodDecl>(callee)
                ? 1
                : 0;
        for (unsigned i = 0; i < call->getNumArgs(); ++i)
          if (call->getArg(i)->IgnoreParens() == at) {
            const clang::ParmVarDecl *parameter =
                callee != nullptr && i >= shift &&
                        i - shift < callee->getNumParams()
                    ? callee->getParamDecl(i - shift)
                    : nullptr;
            // `std::get(v)`, `std::get_if(&v)`: what is done with the part.
            if (parameter != nullptr &&
                pointer == parameter->getType()->isPointerType() &&
                CxxKinds::accessorParameter(*parameter, pointer) &&
                (pointer ? call->getType()->isPointerType()
                         : call->isLValue())) {
              at = call;
              break;
            }
            if (numbers && pointer && shift == 0 && keptUnread(*call, *at))
              return true;
            // (`std::ferror(file_.get())`: the table says that it reads.)
            if (pointer && callee != nullptr)
              if (const auto row = libraryRowOf(*callee, call->getNumArgs()))
                if (const core::LibraryParam *given =
                        row->entry->param(static_cast<unsigned>(
                            std::max(row->rowArgument(i), 0)));
                    given != nullptr && !given->handle && !given->kept &&
                    given->effect == core::LibraryParam::Effect::Borrow &&
                    given->access == core::LibraryParam::Access::Read)
                  return true;
            // `std::ranges::find(v, 3)`, `v | std::views::reverse`.
            if (!pointer && callee != nullptr && isStandard(*callee))
              if (const Call given = describe(*call);
                  (standardFunction(given, "reads") || inViews(*callee)) &&
                  passesConst(given))
                return (!kinds.tracked(call->getType()) &&
                        !call->getType()->isPointerType() &&
                        !call->isGLValue()) ||
                       discarded(*call) || viewRead(*call, depth, numbers);
            if (const auto *member =
                    llvm::dyn_cast<clang::CXXMemberCallExpr>(call);
                pointer && member != nullptr &&
                takesAsConst(callee, member->getImplicitObjectArgument(),
                             at->getType()))
              return true;
            return passedConst(parameter, pointer);
          }
        if (at == call)
          continue;
        return false;
      }
      if (const auto *construct = llvm::dyn_cast<clang::CXXConstructExpr>(up)) {
        const clang::CXXConstructorDecl *constructor =
            construct->getConstructor();
        // (`std::reference_wrapper`, `std::span`: what is done with it.)
        if (!pointer && isLibrary(*constructor) &&
            isLibraryView(construct->getType()))
          return viewRead(*construct, depth, numbers);
        for (unsigned i = 0; i < construct->getNumArgs(); ++i)
          if (construct->getArg(i)->IgnoreParens() == at)
            return (pointer &&
                    takesAsConst(constructor, construct, at->getType())) ||
                   passedConst(i < constructor->getNumParams()
                                   ? constructor->getParamDecl(i)
                                   : nullptr,
                               pointer);
        return false;
      }
      if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(up)) {
        if (unary->isIncrementDecrementOp())
          return false;
        if (unary->getOpcode() == clang::UO_Deref && pointer) {
          pointer = false;
        } else if (unary->getOpcode() == clang::UO_AddrOf && !pointer) {
          pointer = true;
        } else {
          return true;
        }
        at = unary;
        continue;
      }
      if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(up)) {
        if (binary->isAssignmentOp()) {
          if (binary->getRHS()->IgnoreParens() != at)
            return false;
          if (binary->isTypeDependent())
            return !pointer;
          if (!pointer ||
              binary->getType()->getPointeeType().isConstQualified())
            return true;
          const auto *kept = llvm::dyn_cast<clang::DeclRefExpr>(
              binary->getLHS()->IgnoreParens());
          const clang::VarDecl *into =
              kept == nullptr ? nullptr : variableOf(*kept);
          return into != nullptr && into->hasLocalStorage() &&
                 readThrough(*binary, *into, depth, numbers);
        }
        if (binary->getOpcode() == clang::BO_Comma &&
            binary->getLHS()->IgnoreParens() == at)
          return true;
        if (binary->getOpcode() == clang::BO_Comma ||
            (pointer && binary->isAdditiveOp())) {
          at = binary;
          continue;
        }
        return true;
      }
      if (const auto *subscript =
              llvm::dyn_cast<clang::ArraySubscriptExpr>(up)) {
        if (!pointer || subscript->getBase()->IgnoreParens() != at)
          return true;
        pointer = false;
        at = subscript;
        continue;
      }
      if (const auto *conditional =
              llvm::dyn_cast<clang::AbstractConditionalOperator>(up)) {
        if (conditional->getCond()->IgnoreParens() == at)
          return true;
        at = conditional;
        continue;
      }
      if (llvm::isa<clang::MaterializeTemporaryExpr, clang::ExprWithCleanups,
                    clang::CXXBindTemporaryExpr>(up)) {
        at = llvm::cast<clang::Expr>(up);
        continue;
      }
      if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(up))
        return declaredConst(*declaration, at, pointer, depth, numbers);
      if (const auto *capturing = llvm::dyn_cast<clang::LambdaExpr>(up))
        return capturedConst(*capturing, at, depth, numbers);
      if (llvm::isa<clang::ReturnStmt, clang::InitListExpr,
                    clang::CXXParenListInitExpr>(up))
        return false;
      return !llvm::isa<clang::Expr>(up);
    }
    return false;
  }

  /// The body of the outermost lambda `at` is in, or of the function.
  [[nodiscard]] const clang::Stmt *enclosing(const clang::Stmt &at) const {
    const clang::Stmt *within = function.getBody();
    for (const clang::Stmt *up = &at; up != nullptr; up = parents.getParent(up))
      if (const auto *lambda = llvm::dyn_cast<clang::LambdaExpr>(up))
        within = lambda->getBody();
    return within;
  }

  /// Every use of `variable` in `within` satisfies `use`.
  template <typename Use>
  [[nodiscard]] static bool everyUse(const clang::Stmt *within,
                                     const clang::VarDecl &variable,
                                     const Use &use) {
    if (within == nullptr)
      return true;
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(within))
      if (const clang::VarDecl *of = variableOf(*named);
          of != nullptr &&
          of->getCanonicalDecl() == variable.getCanonicalDecl() && !use(*named))
        return false;
    return llvm::all_of(within->children(), [&](const clang::Stmt *child) {
      return everyUse(child, variable, use);
    });
  }

  [[nodiscard]] bool arrayOfPointers(const clang::VarDecl &variable) const {
    const auto *array = variable.getType()->getAsArrayTypeUnsafe();
    return array != nullptr && array->getElementType()->isPointerType() &&
           ownLocal(variable);
  }

  /// The function names `variable`, a local array, only to load and to assign
  /// its elements, and to iterate them: every pointer in it was seen stored.
  [[nodiscard]] bool onlyIndexed(const clang::VarDecl &variable) {
    const auto [known, first] = indexed.try_emplace(&variable, false);
    if (!first)
      return known->second;
    const bool only =
        everyUse(&body, variable, [&](const clang::DeclRefExpr &use) {
          const clang::Stmt *up = parents.getParentIgnoreParenImpCasts(
              // ParentMap takes a mutable expression and changes nothing.
              // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
              const_cast<clang::DeclRefExpr *>(&use));
          if (const auto *element =
                  llvm::dyn_cast_or_null<clang::ArraySubscriptExpr>(up)) {
            const clang::Stmt *user = parents.getParentIgnoreParens(element);
            const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(user);
            const auto *stored = llvm::dyn_cast<clang::BinaryOperator>(user);
            return (cast != nullptr &&
                    cast->getCastKind() == clang::CK_LValueToRValue) ||
                   (stored != nullptr &&
                    stored->getOpcode() == clang::BO_Assign &&
                    stored->getLHS()->IgnoreParens() == element);
          }
          const auto *loop = llvm::dyn_cast_or_null<clang::CXXForRangeStmt>(
              llvm::isa_and_nonnull<clang::DeclStmt>(up) ? parents.getParent(up)
                                                         : nullptr);
          return loop != nullptr && loop->getRangeStmt() == up &&
                 (!loop->getLoopVariable()->getType()->isReferenceType() ||
                  loop->getLoopVariable()
                      ->getType()
                      ->getPointeeType()
                      .isConstQualified());
        });
    return indexed[&variable] = only;
  }
  llvm::DenseMap<const clang::VarDecl *, bool> indexed;

  /// What `variable`, a reference or a pointer, refers to is only read (or a
  /// number in it written) where the lambda around `at` uses it. One that is
  /// being looked at already is, as far as its other uses go.
  [[nodiscard]] bool readThrough(const clang::Stmt &at,
                                 const clang::VarDecl &variable, unsigned depth,
                                 bool numbers) {
    if (!reading.insert(variable.getCanonicalDecl()).second)
      return true;
    const bool pointer = variable.getType()->isPointerType();
    const bool reads =
        everyUse(enclosing(at), variable, [&](const clang::DeclRefExpr &use) {
          return (pointer && reassigned(use)) ||
                 constUse(&use, false, pointer, depth, numbers);
        });
    reading.erase(variable.getCanonicalDecl());
    return reads;
  }

  /// A pointer used only to be given another object to point to.
  [[nodiscard]] bool reassigned(const clang::DeclRefExpr &use) const {
    const auto *assignment = llvm::dyn_cast_or_null<clang::BinaryOperator>(
        parents.getParentIgnoreParens(&use));
    return assignment != nullptr &&
           assignment->getOpcode() == clang::BO_Assign &&
           assignment->getLHS()->IgnoreParens() == &use;
  }

  /// `adds` adds the pointer `given` to a local container of the library
  /// whose elements the lambda around it does not use.
  [[nodiscard]] bool keptUnread(const clang::CallExpr &adds,
                                const clang::Expr &given) {
    const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(&adds);
    const auto *named =
        member == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::DeclRefExpr>(
                  member->getImplicitObjectArgument()->IgnoreParenImpCasts());
    const clang::VarDecl *into =
        named == nullptr ? nullptr : variableOf(*named);
    if (into == nullptr || !into->hasLocalStorage() ||
        !(given.getType()->isPointerType() || isLibraryView(given.getType())) ||
        !CxxKinds::memberIs(*member->getMethodDecl(),
                            into->getType().getNonReferenceType(), "takes"))
      return false;
    return everyUse(enclosing(adds), *into, [&](const clang::DeclRefExpr &use) {
      const auto *of = llvm::dyn_cast_or_null<clang::MemberExpr>(
          parents.getParentIgnoreParens(&use));
      const auto *invoked = llvm::dyn_cast_or_null<clang::CXXMemberCallExpr>(
          of == nullptr ? nullptr : parents.getParentIgnoreParens(of));
      if (invoked == nullptr)
        return false;
      const clang::QualType type = invoked->getType();
      return type->isVoidType() || type->isArithmeticType() ||
             !llvm::isa_and_nonnull<clang::Expr, clang::DeclStmt,
                                    clang::ReturnStmt>(
                 parents.getParentIgnoreParens(invoked));
    });
  }

  /// Amendment 93: a `const` member function that lets its caller change what
  /// it returns: what a smart pointer owns (`owner.items->clear()`).
  [[nodiscard]] static bool shallowConst(const clang::CXXMethodDecl &method) {
    const clang::QualType result = method.getReturnType();
    return (result->isLValueReferenceType() || result->isPointerType()) &&
           !result->isFunctionPointerType() &&
           !result->getPointeeType().isConstQualified();
  }

  /// `object`, made `const`, is what such a member function is called on.
  [[nodiscard]] bool objectOfShallow(const clang::Expr &object) const {
    const clang::Stmt *up = parents.getParentIgnoreParens(&object);
    const clang::CXXMethodDecl *method = nullptr;
    if (const auto *member = llvm::dyn_cast_or_null<clang::MemberExpr>(up))
      method = llvm::dyn_cast<clang::CXXMethodDecl>(member->getMemberDecl());
    else if (const auto *operation =
                 llvm::dyn_cast_or_null<clang::CXXOperatorCallExpr>(up);
             operation != nullptr && operation->getNumArgs() != 0 &&
             operation->getArg(0)->IgnoreParens() == &object)
      method = llvm::dyn_cast_or_null<clang::CXXMethodDecl>(
          operation->getDirectCallee());
    return method != nullptr && shallowConst(*method);
  }

  /// Amendment 94: the body of `method` ends no borrow of the caller's, but
  /// for iterators and views of the object (`addsToMaps`): it finds what the
  /// object holds, or adds it to a map (`registry.get<Health>(entity)`).
  [[nodiscard]] bool changesNothing(const clang::CXXMethodDecl &method) {
    if (isLibrary(method) || method.isVirtual() ||
        method.getParent()->isLambda())
      return false;
    const std::optional<MemberFacts> facts = factsOf(method);
    // (What the polymorphic objects it calls were made from, `lambdaReach`
    // adds.)
    if (!facts.has_value() ||
        (facts->runs &&
         !onlyPolymorphic(ast.getCanonicalTagType(method.getParent()))) ||
        facts->changesGiven ||
        llvm::any_of(facts->changes, [](const MemberFacts::Change &change) {
          return change.ends != Ends::Iterators && change.ends != Ends::Nothing;
        }))
      return false;
    addsToMaps |=
        llvm::any_of(facts->changes, [](const MemberFacts::Change &change) {
          return change.ends == Ends::Iterators;
        });
    return true;
  }

  /// A member function called on the object: `const`, or an accessor whose
  /// result names a part of it, followed on.
  [[nodiscard]] bool calledConst(const clang::CXXMethodDecl &method,
                                 const clang::Stmt *call, unsigned depth,
                                 bool numbers) {
    const auto *member = llvm::dyn_cast_or_null<clang::CXXMemberCallExpr>(call);
    if (method.isStatic() ||
        (method.isConst() && (member == nullptr || !shallowConst(method))))
      return true;
    if (member == nullptr || (!method.isConst() && !kinds.accessor(method) &&
                              !(numbers && changesNothing(method))))
      return false;
    const clang::QualType result = method.getReturnType();
    if (result->isLValueReferenceType() || result->isPointerType())
      return constUse(member, result->isPointerType(), false, depth, numbers);
    if (isLibrary(method) && viewRead(*member, depth, numbers))
      return true;
    if (!isLibrary(method) && !kinds.accessor(method) && !kinds.tracked(result))
      return true;
    // (`it != range.end()`: an iterator that is only compared.)
    const clang::Stmt *up = parents.getParentIgnoreParens(member);
    while (up != nullptr &&
           llvm::isa<clang::ImplicitCastExpr, clang::MaterializeTemporaryExpr,
                     clang::CXXBindTemporaryExpr>(up))
      up = parents.getParentIgnoreParens(up);
    const auto *compares =
        llvm::dyn_cast_or_null<clang::CXXOperatorCallExpr>(up);
    return compares != nullptr && compares->isComparisonOp();
  }

  /// RFC 0053, amendment 50: `view` is an iterator (or another view of the
  /// library) that an accessor of an object that is not `const` returned,
  /// and what it points to is only read: it is compared, stepped, converted
  /// to one that only reads, given to an algorithm that only reads, and
  /// what it gives is used as `const`. A local it is stored in is only used
  /// so.
  [[nodiscard]] bool viewRead(const clang::Expr &view, unsigned depth,
                              bool numbers) {
    const clang::Expr *at = &view;
    if (!isLibraryView(at->getType()))
      return false;
    for (unsigned step = 0; step < 64; ++step) {
      if (readOnlyView(at->getType()))
        return true;
      const clang::Stmt *up = parents.getParentIgnoreParens(at);
      if (const auto *cast = llvm::dyn_cast_or_null<clang::CastExpr>(up)) {
        if (cast->getCastKind() == clang::CK_ToVoid)
          return true;
        at = cast;
      } else if (llvm::isa_and_nonnull<clang::MaterializeTemporaryExpr,
                                       clang::ExprWithCleanups,
                                       clang::CXXBindTemporaryExpr>(up)) {
        at = llvm::cast<clang::Expr>(up);
      } else if (const auto *conditional =
                     llvm::dyn_cast_or_null<clang::ConditionalOperator>(up)) {
        at = conditional;
      } else if (const auto *made =
                     llvm::dyn_cast_or_null<clang::CXXConstructExpr>(up)) {
        // (A copy, or what is made of the elements it goes over.)
        if (!isLibrary(*made->getConstructor()))
          return false;
        if (!kinds.tracked(made->getType()))
          return true;
        at = made;
      } else if (const auto *member =
                     llvm::dyn_cast_or_null<clang::MemberExpr>(up)) {
        const auto *method =
            llvm::dyn_cast<clang::CXXMethodDecl>(member->getMemberDecl());
        const auto *invoked = llvm::dyn_cast_or_null<clang::CallExpr>(
            parents.getParentIgnoreParens(member));
        if (method == nullptr || invoked == nullptr || !isLibrary(*method))
          return false;
        // (`wrapper.get()`.)
        if (invoked->isLValue() || invoked->getType()->isPointerType())
          return constUse(invoked, invoked->getType()->isPointerType(), false,
                          depth, numbers);
        return invoked->getType()->isVoidType() ||
               invoked->getType()->isArithmeticType();
      } else if (const auto *invoked =
                     llvm::dyn_cast_or_null<clang::CallExpr>(up)) {
        const std::optional<bool> reads =
            viewGiven(*invoked, *at, depth, numbers);
        if (reads.has_value())
          return *reads;
        at = invoked;
      } else if (const auto *declaration =
                     llvm::dyn_cast_or_null<clang::DeclStmt>(up)) {
        return viewDeclared(*declaration, *at, depth, numbers);
      } else {
        // (Discarded; not returned, captured or put in an object.)
        return up != nullptr && !llvm::isa<clang::Expr, clang::ReturnStmt>(up);
      }
    }
    return false;
  }

  /// `viewRead` where the view is given to a call: whether what it points
  /// to is only read; nothing if the call returns such a view, to be
  /// followed on.
  [[nodiscard]] std::optional<bool> viewGiven(const clang::CallExpr &invoked,
                                              const clang::Expr &at,
                                              unsigned depth, bool numbers) {
    if (passesThrough(invoked))
      return std::nullopt;
    if (numbers && keptUnread(invoked, at))
      return true;
    const clang::FunctionDecl *callee = invoked.getDirectCallee();
    if (callee == nullptr || !isLibrary(*callee))
      return false;
    const clang::QualType result = invoked.getType();
    const auto of = llvm::find_if(invoked.arguments(), [&](const auto *given) {
      return given->IgnoreParens() == &at;
    });
    if (of == invoked.arg_end())
      return false;
    if (const auto *operation =
            llvm::dyn_cast<clang::CXXOperatorCallExpr>(&invoked);
        operation != nullptr && operation->getOperator() != clang::OO_Pipe &&
        !functionObject(describe(invoked))) {
      switch (operation->getOperator()) {
      case clang::OO_Star:
      case clang::OO_Arrow:
      case clang::OO_Subscript:
        if (result->isPointerType() || invoked.isGLValue())
          return constUse(&invoked, result->isPointerType(), false, depth,
                          numbers);
        return result->isArithmeticType();
      case clang::OO_Equal:
        // (Given another place, or giving a local its own.)
        if (of != invoked.arg_begin()) {
          const auto *into = llvm::dyn_cast<clang::DeclRefExpr>(
              invoked.getArg(0)->IgnoreParens());
          const clang::VarDecl *local =
              into == nullptr ? nullptr : variableOf(*into);
          if (local == nullptr || !local->hasLocalStorage() ||
              !viewsRead(invoked, *local, depth, numbers))
            return false;
        }
        break;
      case clang::OO_PlusPlus:
      case clang::OO_MinusMinus:
      case clang::OO_Plus:
      case clang::OO_Minus:
      case clang::OO_PlusEqual:
      case clang::OO_MinusEqual:
      case clang::OO_EqualEqual:
      case clang::OO_ExclaimEqual:
      case clang::OO_Less:
      case clang::OO_Greater:
      case clang::OO_LessEqual:
      case clang::OO_GreaterEqual:
      case clang::OO_Spaceship:
        break;
      default:
        return false;
      }
    } else {
      // (The first range an algorithm that fills another is given is read.)
      const Call call = describe(invoked);
      const bool first = of == invoked.arg_begin() ||
                         (of == invoked.arg_begin() + 1 &&
                          clang::ASTContext::hasSameUnqualifiedType(
                              invoked.getArg(0)->getType(), at.getType()));
      if (!passesConst(call))
        return false;
      if (first && standardFunction(call, "fills"))
        return true;
      if (!standardFunction(call, "reads") && !inViews(*callee))
        return false;
      if (isLibraryView(result.getNonReferenceType()))
        return std::nullopt;
    }
    if (clang::ASTContext::hasSameUnqualifiedType(result.getNonReferenceType(),
                                                  at.getType()))
      return std::nullopt;
    return (!kinds.tracked(result) && !result->isPointerType() &&
            !invoked.isGLValue()) ||
           discarded(invoked);
  }

  /// Nothing uses the result of `call`.
  [[nodiscard]] bool discarded(const clang::Expr &call) const {
    const clang::Stmt *up = parents.getParentIgnoreParens(&call);
    while (llvm::isa_and_nonnull<clang::ExprWithCleanups,
                                 clang::CXXBindTemporaryExpr>(up))
      up = parents.getParentIgnoreParens(up);
    return up != nullptr &&
           !llvm::isa<clang::Expr, clang::DeclStmt, clang::ReturnStmt>(up);
  }

  /// `viewRead` where the view is what a local, or the range of a `for`,
  /// is made with.
  [[nodiscard]] bool viewDeclared(const clang::DeclStmt &declaration,
                                  const clang::Expr &at, unsigned depth,
                                  bool numbers) {
    if (const auto *loop = llvm::dyn_cast_or_null<clang::CXXForRangeStmt>(
            parents.getParent(&declaration));
        loop != nullptr && loop->getRangeStmt() == &declaration)
      return loopReads(*loop, depth, numbers);
    return llvm::any_of(declaration.decls(), [&](const clang::Decl *declared) {
      const auto *variable = llvm::dyn_cast<clang::VarDecl>(declared);
      return variable != nullptr && variable->hasLocalStorage() &&
             !llvm::isa<clang::DecompositionDecl>(variable) &&
             variable->getInit() != nullptr &&
             variable->getInit()->IgnoreParens() == &at &&
             viewsRead(declaration, *variable, depth, numbers);
    });
  }

  /// `viewRead` of every use of the local `variable` around `at`.
  [[nodiscard]] bool viewsRead(const clang::Stmt &at,
                               const clang::VarDecl &variable, unsigned depth,
                               bool numbers) {
    if (!reading.insert(variable.getCanonicalDecl()).second)
      return true;
    const bool reads =
        everyUse(enclosing(at), variable, [&](const clang::DeclRefExpr &use) {
          return viewRead(use, depth, numbers);
        });
    reading.erase(variable.getCanonicalDecl());
    return reads;
  }

  /// What a range-based `for` goes over is only read through its variable.
  [[nodiscard]] bool loopReads(const clang::CXXForRangeStmt &loop,
                               unsigned depth, bool numbers) {
    const clang::VarDecl &each = *loop.getLoopVariable();
    const clang::QualType type = each.getType();
    return !type->isReferenceType() ||
           type->getPointeeType().isConstQualified() ||
           readThrough(loop, each, depth, numbers);
  }

  /// RFC 0046 amendment 44: `callee`, a function of a class of the library,
  /// that of `object`, takes the pointer `given` as it comes
  /// (`emplace_back(p.get(), 1)`), and every pointer to such an object that the
  /// class's own arguments name is to `const`.
  [[nodiscard]] static bool takesAsConst(const clang::FunctionDecl *callee,
                                         const clang::Expr *object,
                                         clang::QualType given) {
    if (callee == nullptr || !isLibrary(*callee) || !given->isPointerType())
      return false;
    clang::QualType type = object->getType();
    if (type->isPointerType())
      type = type->getPointeeType();
    bool found = false;
    return onlyConst(type, given->getPointeeType(), found) && found;
  }

  static bool onlyConst(clang::QualType type, clang::QualType pointee,
                        bool &found) {
    if (type->isPointerType()) {
      const clang::QualType to = type->getPointeeType();
      if (!to->isRecordType())
        return !to->isVoidType() && !to->isFunctionType();
      if (!CxxKinds::related(pointee, to))
        return true;
      found = true;
      return to.isConstQualified();
    }
    if (type->isScalarType())
      return true;
    const auto *record =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type->getAsCXXRecordDecl());
    return record != nullptr && isLibrary(*record) &&
           llvm::all_of(CxxKinds::typeArguments(*record),
                        [&](clang::QualType argument) {
                          return onlyConst(argument, pointee, found);
                        });
  }

  [[nodiscard]] bool isLibraryView(clang::QualType type) {
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    return record != nullptr && isLibrary(*record) && kinds.pureView(type);
  }

  /// The same for an operator; whether to go on from the call (`at` and
  /// `pointer` updated), else the method decides.
  [[nodiscard]] bool calledConstStep(const clang::CXXMethodDecl &method,
                                     const clang::Expr *call,
                                     const clang::Expr *&at, bool &pointer) {
    if (method.isStatic() ||
        (method.isConst() ? !shallowConst(method) : !kinds.accessor(method)))
      return false;
    const clang::QualType result = method.getReturnType();
    if (!result->isLValueReferenceType() && !result->isPointerType())
      return false;
    at = call;
    pointer = result->isPointerType();
    return true;
  }

  [[nodiscard]] static bool passedConst(const clang::ParmVarDecl *parameter,
                                        bool pointer) {
    if (parameter == nullptr)
      return true;
    const clang::QualType type = parameter->getType();
    if (pointer)
      return type->isPointerType() ? type->getPointeeType().isConstQualified()
                                   : !type->isReferenceType();
    if (type->isRValueReferenceType())
      return false;
    if (type->isLValueReferenceType())
      return type->getPointeeType().isConstQualified();
    return true;
  }

  [[nodiscard]] bool declaredConst(const clang::DeclStmt &declaration,
                                   const clang::Expr *at, bool pointer,
                                   unsigned depth, bool numbers) {
    // `for (const auto &x : v)` reads `v` through a hidden reference.
    if (const auto *loop = llvm::dyn_cast_or_null<clang::CXXForRangeStmt>(
            parents.getParent(&declaration));
        loop != nullptr && loop->getRangeStmt() == &declaration) {
      return loopReads(*loop, depth, numbers);
    }
    for (const clang::Decl *declared : declaration.decls()) {
      const auto *variable = llvm::dyn_cast<clang::VarDecl>(declared);
      if (variable == nullptr || variable->getInit() == nullptr ||
          variable->getInit()->IgnoreParens() != at)
        continue;
      const clang::QualType type = variable->getType();
      if (type->isReferenceType() || (pointer && type->isPointerType()))
        return type->getPointeeType().isConstQualified() ||
               (type->isReferenceType() != pointer &&
                readThrough(declaration, *variable, depth, numbers));
      return !pointer;
    }
    return false;
  }

  [[nodiscard]] bool capturedConst(const clang::LambdaExpr &capturing,
                                   const clang::Expr *at, unsigned depth,
                                   bool numbers) {
    const auto *init = capturing.capture_init_begin();
    for (const clang::LambdaCapture &capture : capturing.captures()) {
      const clang::Expr *expression = *init++;
      if (expression == nullptr || expression->IgnoreParens() != at)
        continue;
      if (capture.getCaptureKind() != clang::LCK_ByRef)
        return true;
      return capture.capturesVariable() && depth < 4 &&
             lambdaReads(capturing, *capture.getCapturedVar(), depth + 1,
                         numbers);
    }
    return false;
  }

  /// §5: the lambda's body uses the variable it captured by reference only
  /// as `const`.
  [[nodiscard]] bool lambdaReads(const clang::LambdaExpr &capturing,
                                 const clang::ValueDecl &captured,
                                 unsigned depth = 0, bool numbers = false) {
    bool reads = true;
    const auto visit = [&](const clang::Stmt *statement,
                           const auto &self) -> void {
      if (statement == nullptr || !reads)
        return;
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement);
          named != nullptr && named->refersToEnclosingVariableOrCapture() &&
          named->getDecl()->getCanonicalDecl() == captured.getCanonicalDecl())
        // (What a pointer points to, where a call of the lambda is asked
        // what it changes; not that the pointer is given another object.)
        reads = numbers && captured.getType()->isPointerType()
                    ? reassigned(*named) ||
                          constUse(named, false, true, depth, numbers)
                    : constUse(named, false, false, depth, numbers);
      for (const clang::Stmt *child : statement->children())
        self(child, self);
    };
    for (const clang::Stmt *instance : bodiesOf(capturing))
      visit(instance, visit);
    return reads;
  }

  /// Amendment 106: the lambda's body uses the captured view otherwise than by
  /// members that lead to no polymorphic object (`c.args.size()`).
  [[nodiscard]] bool namesObjects(const clang::LambdaExpr &capturing,
                                  const clang::ValueDecl &captured) {
    const auto names = [&](const clang::Stmt *statement,
                           const auto &self) -> bool {
      if (statement == nullptr)
        return false;
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement);
      if (named == nullptr || !named->refersToEnclosingVariableOrCapture() ||
          named->getDecl()->getCanonicalDecl() != captured.getCanonicalDecl())
        return llvm::any_of(
            statement->children(),
            [&](const clang::Stmt *child) { return self(child, self); });
      const auto *member = llvm::dyn_cast_or_null<clang::MemberExpr>(
          parents.getParentIgnoreParens(named));
      const auto *field =
          member == nullptr
              ? nullptr
              : llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
      return field == nullptr || leadsToObjects(field->getType());
    };
    return llvm::any_of(bodiesOf(capturing), [&](const clang::Stmt *body) {
      return names(body, names);
    });
  }

  /// `&node == &selected`: which object it is, and nothing in it.
  [[nodiscard]] bool addressCompared(const clang::DeclRefExpr &named) const {
    const auto *address = llvm::dyn_cast_or_null<clang::UnaryOperator>(
        parents.getParentIgnoreParens(&named));
    if (address == nullptr || address->getOpcode() != clang::UO_AddrOf)
      return false;
    const auto *compared = llvm::dyn_cast_or_null<clang::BinaryOperator>(
        parents.getParentIgnoreParenImpCasts(
            // ParentMap takes a mutable expression and changes nothing.
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
            const_cast<clang::UnaryOperator *>(address)));
    return compared != nullptr && compared->isEqualityOp();
  }

  /// The class whose members a captured variable of `type` is named by: its
  /// own, or that of what a pointer in it points to.
  [[nodiscard]] static clang::QualType memberwise(clang::QualType type) {
    type = type.getNonReferenceType();
    if (type->isPointerType()) {
      type = type->getPointeeType();
    } else if (CxxKinds::apart(type) &&
               !CxxKinds::shared(type->getAsCXXRecordDecl())) {
      const auto *owner =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(
              type->getAsCXXRecordDecl());
      const llvm::SmallVector<clang::QualType, 4> parts =
          owner == nullptr ? llvm::SmallVector<clang::QualType, 4>()
                           : CxxKinds::typeArguments(*owner);
      type = parts.empty() ? clang::QualType() : parts.front();
    }
    const clang::CXXRecordDecl *record =
        type.isNull() ? nullptr : type->getAsCXXRecordDecl();
    return record == nullptr || isLibrary(*record) ? clang::QualType() : type;
  }

  /// Amendment 94: the members of the captured variable that the lambda's body
  /// may change, and whether it only adds to maps in one; nothing if it uses
  /// the variable other than by its members. `leads`: it names one that a
  /// borrow in the variable may be in. Amendment 133: or the members of what it
  /// points to, or owns, if it is a pointer.
  [[nodiscard]] std::optional<llvm::MapVector<const clang::FieldDecl *, bool>>
  membersChanged(const clang::LambdaExpr &capturing,
                 const clang::ValueDecl &captured, bool &leads) {
    const clang::QualType object = memberwise(captured.getType());
    if (object.isNull())
      return std::nullopt;
    const clang::CXXRecordDecl *record = object->getAsCXXRecordDecl();
    const bool behind =
        captured.getType()->isPointerType() ||
        isLibrary(
            *captured.getType().getNonReferenceType()->getAsCXXRecordDecl());
    llvm::MapVector<const clang::FieldDecl *, bool> changed;
    bool whole = false;
    const auto visit = [&](const clang::Stmt *statement,
                           const auto &self) -> void {
      if (statement == nullptr || whole)
        return;
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement);
          named != nullptr && named->refersToEnclosingVariableOrCapture() &&
          named->getDecl()->getCanonicalDecl() == captured.getCanonicalDecl() &&
          !addressCompared(*named)) {
        const clang::Stmt *up = parents.getParentIgnoreParens(named);
        // (`node->names`, `(*node).names`; or `if (node)`.)
        if (behind) {
          while (llvm::isa_and_nonnull<clang::ImplicitCastExpr>(up))
            up = parents.getParentIgnoreParens(up);
          if (const auto *op =
                  llvm::dyn_cast_or_null<clang::CXXOperatorCallExpr>(up);
              op != nullptr && (op->getOperator() == clang::OO_Arrow ||
                                op->getOperator() == clang::OO_Star))
            up = parents.getParentIgnoreParens(op);
          else if (const auto *deref =
                       llvm::dyn_cast_or_null<clang::UnaryOperator>(up);
                   deref != nullptr && deref->getOpcode() == clang::UO_Deref)
            up = parents.getParentIgnoreParens(deref);
          if (!llvm::isa_and_nonnull<clang::MemberExpr>(up) &&
              constUse(named, false, /*through=*/true, 0, /*numbers=*/true))
            return;
        }
        const auto *member = llvm::dyn_cast_or_null<clang::MemberExpr>(up);
        const auto *field =
            member == nullptr
                ? nullptr
                : llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
        // (A member of its own class: a loan names no other.)
        whole |= field == nullptr || (!behind && member->isArrow()) ||
                 field->getType()->isReferenceType() ||
                 (behind && (kinds.tracked(field->getType()) ||
                             field->getType()->isPointerType())) ||
                 field->getParent()->getCanonicalDecl() !=
                     record->getCanonicalDecl();
        if (whole)
          return;
        leads |= kinds.tracked(field->getType()) ||
                 field->getType()->isPointerType();
        const bool before = std::exchange(addsToMaps, false);
        if (!constUse(named, false, /*through=*/behind, 0, /*numbers=*/true))
          changed[field] = false;
        else if (addsToMaps)
          changed.try_emplace(field, true);
        addsToMaps = before;
      }
      for (const clang::Stmt *child : statement->children())
        self(child, self);
    };
    for (const clang::Stmt *instance : bodiesOf(capturing))
      visit(instance, visit);
    return whole ? std::nullopt : std::optional(std::move(changed));
  }

  /// The locals `readThrough` is looking at.
  llvm::SmallPtrSet<const clang::VarDecl *, 4> reading;

  /// A view or pointer type through which what it points to is only read.
  [[nodiscard]] static bool readOnlyView(clang::QualType type) {
    type = type.getNonReferenceType();
    if (type->isPointerType())
      return type->getPointeeType().isConstQualified();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition())
      return false;
    bool found = false;
    for (const clang::CXXMethodDecl *method :
         record->getDefinition()->methods()) {
      const clang::OverloadedOperatorKind kind =
          method->getOverloadedOperator();
      if (kind != clang::OO_Star && kind != clang::OO_Subscript &&
          kind != clang::OO_Arrow &&
          !llvm::isa<clang::CXXConversionDecl>(method))
        continue;
      const clang::QualType result = method->getReturnType();
      if (!CxxKinds::pointerLike(result))
        continue;
      found = true;
      if (!result->getPointeeType().isConstQualified())
        return false;
    }
    return found;
  }

  /// §8: an expression that names (or moves) the function's own
  /// WEAVEC_SENDS parameter.
  [[nodiscard]] bool sendsParameter(const clang::Expr *expression) const {
    const clang::VarDecl *variable = movedName(expression);
    return sends(llvm::dyn_cast_or_null<clang::ParmVarDecl>(variable));
  }

  /// The variable an expression names through copies, moves and
  /// conversions (`std::move(task)`, `std::function<void()>(task)`).
  [[nodiscard]] static const clang::VarDecl *
  movedName(const clang::Expr *expression) {
    for (expression = strip(expression); expression != nullptr;) {
      const auto *construct =
          llvm::dyn_cast<clang::CXXConstructExpr>(expression);
      const auto *call = llvm::dyn_cast<clang::CallExpr>(expression);
      if (construct != nullptr && construct->getNumArgs() == 1)
        expression = strip(construct->getArg(0)->IgnoreParenImpCasts());
      else if (call != nullptr && passesThrough(*call))
        expression = strip(call->getArg(0));
      else
        break;
    }
    const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(
        expression == nullptr ? nullptr : expression->IgnoreParenImpCasts());
    return named == nullptr ? nullptr : variableOf(*named);
  }

  [[nodiscard]] bool sends(const clang::ParmVarDecl *parameter) const {
    return parameter != nullptr &&
           hasAnnotation(annotationsOf(parameter->getType(), ast),
                         SendsAnnotation);
  }

  [[nodiscard]] std::string typeName(clang::QualType type) const {
    type = type.getNonReferenceType().getUnqualifiedType();
    return "'" + shownType(type, ast) + "'";
  }

  /// What a shared pointer of `type` points to, or `type`.
  [[nodiscard]] static clang::QualType subject(clang::QualType type) {
    type = type.getNonReferenceType();
    const auto *specialization =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type->getAsCXXRecordDecl());
    if (specialization == nullptr || !CxxKinds::shared(specialization))
      return type;
    const llvm::SmallVector<clang::QualType, 4> arguments =
        CxxKinds::typeArguments(*specialization);
    return arguments.empty() ? type : arguments.front();
  }

  /// The note that says why `type` may not be shared (or sent).
  [[nodiscard]] std::string why(clang::QualType type, bool toShare) {
    const clang::QualType object = subject(type);
    const bool viaShared = object != type.getNonReferenceType();
    // (One that shares it as `const` already is told what `const` leaves.)
    const std::string orConst = viaShared && !object.isConstQualified()
                                    ? ", or share a 'std::shared_ptr<const " +
                                          shownType(object, ast) + ">'"
                                    : "";
    const clang::CXXRecordDecl *record = object->getAsCXXRecordDecl();
    // Amendment 27.
    if (const clang::CXXRecordDecl *derived =
            kinds.derivedBlocker(object, !object.isConstQualified());
        derived != nullptr && (viaShared || toShare))
      return typeName(ast.getCanonicalTagType(derived)) + " is derived from " +
             typeName(object) + ", and has a member " +
             (object.isConstQualified() ? "its 'const' functions change"
                                        : "two threads could change") +
             " with no lock; give it a 'std::mutex' member, or make the "
             "member a 'std::atomic'";
    if (record != nullptr && record->hasDefinition() &&
        kinds.lockedClass(*record).severalLocks)
      return typeName(object) +
             " has two lock members; give each lock and the members it "
             "guards a class of their own";
    bool shares = toShare || viaShared;
    if (const clang::FieldDecl *field = kinds.innerBlocker(object, shares)) {
      const auto *in = llvm::dyn_cast<clang::CXXRecordDecl>(field->getParent());
      const std::string name =
          "'" + field->getNameAsString() + "'" +
          (record != nullptr && in != nullptr &&
                   in->getCanonicalDecl() != record->getCanonicalDecl()
               ? " of " + typeName(ast.getCanonicalTagType(in))
               : "");
      if (!shares && CxxKinds::pointerLike(field->getType()))
        return name + " points to " +
               typeName(field->getType()->getPointeeType()) +
               ", which another thread could change at the same time; keep "
               "an owner or an index instead, or point to an object that is "
               "safe to share";
      if (!shares && CxxKinds::shared(field->getType()->getAsCXXRecordDecl()))
        return name + " shares " + typeName(subject(field->getType())) +
               " with owners in other threads, which could change it at the "
               "same time; own it, or share an object of a class that locks "
               "its members, a 'std::atomic', or a "
               "'std::shared_ptr<const T>'";
      const std::string lock =
          "give " + typeName(ast.getCanonicalTagType(field->getParent())) +
          " a 'std::mutex' member";
      // Amendment 51: the lock is there, and guards what leads to an object
      // that is not safe to share.
      if (in != nullptr && kinds.lockedClass(*in).locked.contains(field))
        if (const CxxKinds::Reason inside = kinds.reasonIn(
                field->getType(), CxxKinds::Fact::SendableMember))
          return name + " leads to " +
                 typeName(ast.getCanonicalTagType(
                     inside.base != nullptr ? inside.base : inside.in)) +
                 (inside.base != nullptr
                      ? ", from which " +
                            typeName(ast.getCanonicalTagType(inside.in)) +
                            " is derived"
                      : "") +
                 ", and " + unsafeMember(*inside.member);
      if (CxxKinds::anyCallable(field->getType()) &&
          kinds.erased(field->getType()) &&
          (field->getType().isConstQualified() || object.isConstQualified()))
        return unsafeMember(*field);
      // Amendment 41: a container of atomics, which itself could be changed.
      const auto *container =
          llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
              field->getType()->getAsCXXRecordDecl());
      const llvm::SmallVector<clang::QualType, 4> elements =
          container != nullptr && isLibrary(*container)
              ? CxxKinds::typeArguments(*container)
              : llvm::SmallVector<clang::QualType, 4>();
      if (!elements.empty() && CxxKinds::tableIs(field->getType(), "values") &&
          kinds.shareable(elements.front()))
        return "two threads may use the elements of " + name +
               ", and not add or remove one; hold them by a "
               "'const std::unique_ptr<" +
               shownType(elements.front(), ast) + "[]>', or " + lock;
      return name + " is " +
             (field->isMutable() && object.isConstQualified()
                  ? "'mutable', and has no lock; "
                  : "a member with no lock; ") +
             lock + ", " +
             (field->isMutable() && object.isConstQualified()
                  ? "take 'mutable' away or make it a 'std::atomic'"
                  : "make " + name + " 'const' or a 'std::atomic'") +
             orConst;
    }
    if (const std::string moved = moveInstead(object); !moved.empty())
      return moved;
    return typeName(object) +
           " is not synchronized; share an object of a class that locks its "
           "members, a 'std::atomic', or a 'std::shared_ptr<const T>'";
  }

  /// Why a member keeps an object from being shared, and what to do.
  [[nodiscard]] std::string unsafeMember(const clang::FieldDecl &member) {
    const std::string name = "'" + member.getNameAsString() + "'";
    const std::string owner =
        typeName(ast.getCanonicalTagType(member.getParent()));
    if (CxxKinds::anyCallable(member.getType()) &&
        kinds.erased(member.getType()))
      return "two threads may call " + name + " of " + owner +
             " at once, which may change what it captured, 'const' or not; "
             "call it under a 'std::mutex' that is a member of " +
             owner + ", or give each thread a callable of its own";
    return "two threads could change " + name + " of " + owner +
           " with no lock; give " + owner + " a 'std::mutex' member, or make " +
           name + " a 'std::atomic'";
  }

  /// What to do in place of sharing an object of a library class that has one
  /// owner (it can be moved and not copied) and that one thread uses at a
  /// time: a `std::packaged_task`, a `std::promise`; empty for any other.
  [[nodiscard]] std::string moveInstead(clang::QualType type) {
    const clang::CXXRecordDecl *record =
        type.getNonReferenceType()->getAsCXXRecordDecl();
    // (Not a stream, which many write to.)
    if (record == nullptr || !isLibrary(*record) || !record->hasDefinition() ||
        record->getDefinition()->isPolymorphic() || kinds.view(type) ||
        (kinds.lends(type) && !kinds.erased(type)) ||
        !record->getDefinition()->hasMoveConstructor() ||
        llvm::any_of(record->getDefinition()->ctors(),
                     [](const clang::CXXConstructorDecl *each) {
                       return each->isCopyConstructor() && !each->isDeleted();
                     }))
      return "";
    return typeName(type.getCanonicalType()) +
           " has one owner: keep it in a local, and move it into the one "
           "callable that uses it ('[task = std::move(task)]() mutable { ... "
           "}'); such callables go in a " +
           (ast.getLangOpts().CPlusPlus23
                ? "'std::move_only_function<void()>' or a "
                : "") +
           "'std::packaged_task<void()>', not in a 'std::function<void()>', "
           "which copies";
  }

  /// §1: the class of `method` lists it under `clause` in the table.
  [[nodiscard]] static bool listed(const clang::CXXMethodDecl &method,
                                   clang::QualType object,
                                   llvm::StringRef clause) {
    if (method.getIdentifier() == nullptr)
      return false;
    const auto has = [&](const clang::CXXRecordDecl *record) {
      return record != nullptr && isLibrary(*record) &&
             core::LibrarySpec::shipped().classMember(
                 CxxKinds::qualifiedName(*record), clause.str(),
                 method.getName().str());
    };
    if (!object.isNull() && object->isPointerType())
      object = object->getPointeeType();
    return has(object.isNull()
                   ? nullptr
                   : object.getNonReferenceType()->getAsCXXRecordDecl()) ||
           has(method.getParent());
  }

  /// Where a thread object a thread start makes goes.
  enum class Holder : std::uint8_t { Local, Member, Temporary, Elsewhere };
  struct Start {
    Holder kind = Holder::Elsewhere;
    const clang::VarDecl *local = nullptr;
    const clang::FieldDecl *member = nullptr;
    bool replaces = false;
  };

  [[nodiscard]] static bool contains(const clang::Stmt *statement,
                                     const clang::Stmt *inner) {
    if (statement == nullptr)
      return false;
    if (statement == inner)
      return true;
    return llvm::any_of(statement->children(), [&](const clang::Stmt *child) {
      return contains(child, inner);
    });
  }

  [[nodiscard]] Start holderFor(const clang::Expr *object, bool replaces) {
    object = object->IgnoreParenImpCasts();
    // An element of a container of thread objects (`threads[i] = ...`).
    if (const auto *element =
            llvm::dyn_cast<clang::CXXOperatorCallExpr>(object);
        element != nullptr && element->getNumArgs() != 0 &&
        element->getOperator() != clang::OO_Equal) {
      const Start whole = holderFor(element->getArg(0), false);
      if (whole.kind == Holder::Local)
        return whole;
    }
    if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(object))
      if (const clang::CXXMethodDecl *method = member->getMethodDecl();
          method != nullptr && kinds.accessor(*method)) {
        const Start whole =
            holderFor(member->getImplicitObjectArgument(), false);
        if (whole.kind == Holder::Local)
          return whole;
      }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(object))
      if (const auto *field =
              llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
          field != nullptr && llvm::isa<clang::CXXThisExpr>(
                                  member->getBase()->IgnoreParenImpCasts()))
        return {.kind = Holder::Member, .member = field};
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(object))
      if (const clang::VarDecl *variable = variableOf(*named);
          variable != nullptr && ownLocal(*variable) &&
          !variable->getType()->isReferenceType() &&
          kinds.holdsThread(variable->getType()))
        return {.kind = Holder::Local,
                .local = variable->getCanonicalDecl(),
                .replaces = replaces};
    return {};
  }

  /// §5: what holds the thread object `start` makes.
  [[nodiscard]] Start holderOf(const clang::Expr &start) {
    const clang::Stmt *at = &start;
    for (unsigned step = 0; step < 32; ++step) {
      const clang::Stmt *up = parents.getParent(at);
      if (up == nullptr) {
        if (const auto *constructor =
                llvm::dyn_cast<clang::CXXConstructorDecl>(&function))
          for (const clang::CXXCtorInitializer *initializer :
               constructor->inits())
            if (initializer->getMember() != nullptr &&
                contains(initializer->getInit(), &start))
              return {.kind = Holder::Member,
                      .member = initializer->getMember()};
        return {};
      }
      const auto *construct = llvm::dyn_cast<clang::CXXConstructExpr>(up);
      const auto *through = llvm::dyn_cast<clang::CallExpr>(up);
      if (llvm::isa<clang::MaterializeTemporaryExpr,
                    clang::CXXBindTemporaryExpr, clang::ExprWithCleanups,
                    clang::ImplicitCastExpr, clang::ParenExpr,
                    clang::CXXFunctionalCastExpr>(up) ||
          (construct != nullptr && construct->getNumArgs() == 1) ||
          (through != nullptr && passesThrough(*through))) {
        at = up;
        continue;
      }
      if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(up)) {
        for (const clang::Decl *declared : declaration->decls())
          if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(declared);
              variable != nullptr && contains(variable->getInit(), &start))
            return variable->hasLocalStorage()
                       ? Start{.kind = Holder::Local,
                               .local = variable->getCanonicalDecl()}
                       : Start{};
        return {};
      }
      if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(up)) {
        const clang::Expr *object = member->getImplicitObjectArgument();
        if (contains(object, &start))
          return {.kind = Holder::Temporary};
        return holderFor(object, false);
      }
      if (const auto *operation =
              llvm::dyn_cast<clang::CXXOperatorCallExpr>(up);
          operation != nullptr && operation->getOperator() == clang::OO_Equal &&
          operation->getNumArgs() == 2 &&
          !contains(operation->getArg(0), &start))
        return holderFor(operation->getArg(0), true);
      return llvm::isa<clang::Expr>(up) ? Start{}
                                        : Start{.kind = Holder::Temporary};
    }
    return {};
  }

  /// A local that is immutable: `const` with a frozen type (§2).
  [[nodiscard]] bool immutable(const clang::VarDecl &variable) {
    return variable.getType().isConstQualified() &&
           kinds.frozen(variable.getType());
  }

  /// §3, rule 2: a borrow that crosses into a thread: of a shareable
  /// object, of an immutable one, or of a local, which is lent.
  void cross(Flow &flow, const Value &value, clang::QualType type, bool write,
             clang::SourceLocation at, const std::string &what,
             const Start &holder, const clang::VarDecl *slot = nullptr) {
    type = type.getNonReferenceType();
    const bool fine = kinds.shareableBehind(type) ||
                      (type.isConstQualified() && kinds.frozenBehind(type) &&
                       value.loans.empty());
    const auto refuse = [&](const std::string &where) {
      error(at, rule::ThreadShare,
            what + " is shared with a thread, and " + typeName(type) +
                " is not safe to share",
            at, where.empty() ? why(type, true) : where);
    };
    if (value.reference && !fine) {
      refuse("it is reached through a pointer kept in memory; " +
             why(type, true));
      return;
    }
    for (const Loan &loan : value.loans) {
      if (loan.root.kind == RootKind::Temp)
        continue;
      if (loan.root.kind == RootKind::Guard) {
        error(at, rule::ThreadShare,
              what + " is used under the lock " + nameOf(loan.root) +
                  ", which the thread does not hold",
              at, "take the lock in the thread, or give the thread a copy");
        return;
      }
      const clang::VarDecl *variable = loan.root.variable();
      if (variable != nullptr && localRoot(loan.root)) {
        const clang::QualType local =
            loan.root.field != nullptr && loan.depth == 0
                ? loan.root.field->getType()
                : variable->getType();
        if (kinds.shareable(local) || kinds.shareable(variable->getType()) ||
            immutable(*variable))
          continue;
        if (holder.kind == Holder::Local) {
          const Lend lend{.local = variable->getCanonicalDecl(),
                          .write = write || !kinds.frozen(variable->getType()),
                          .at = at,
                          .slot = slot};
          if (!llvm::is_contained(flow.lends, std::pair(holder.local, lend)))
            flow.lends.emplace_back(holder.local, lend);
        } else if (holder.kind == Holder::Elsewhere) {
          error(at, rule::Escape,
                what + " is lent to a thread object that is kept where the "
                       "rules stop following it",
                at,
                "keep the thread object in a local of this function, or a "
                "container local, and join it there; or capture by value");
          return;
        }
        continue;
      }
      if (loan.root.kind == RootKind::This) {
        const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
        const clang::QualType self =
            method != nullptr && !method->isStatic()
                ? method->getFunctionObjectParameterType()
                : type;
        if (holder.kind != Holder::Member && !kinds.shareableBehind(self) &&
            !kinds.shareableBehind(type)) {
          error(at, rule::ThreadShare,
                "'this' is shared with a thread, and " + typeName(self) +
                    " is not safe to share",
                at, why(self, true));
          return;
        }
        continue;
      }
      // What a shared pointer points to: shareable, or `const` and frozen.
      if (variable != nullptr && loan.depth > 0 &&
          CxxKinds::shared(variable->getType()->getAsCXXRecordDecl()) &&
          kinds.sendable(variable->getType()))
        continue;
      if (fine)
        continue;
      if (variable != nullptr && llvm::isa<clang::ParmVarDecl>(variable) &&
          !loan.root.beyond) {
        refuse("a parameter is not lent to a thread; share it as a "
               "'std::shared_ptr<const T>', or start the threads in the "
               "function that owns it");
        return;
      }
      refuse("");
      return;
    }
  }

  /// Whether `given` is an erased callable made under a guard, of a lambda
  /// that uses what the lock guards: the thread does not hold it.
  bool madeUnderLock(Flow &flow, const clang::Expr *given,
                     clang::SourceLocation at, const std::string &what,
                     const Start &holder) {
    if (given == nullptr)
      return false;
    const clang::QualType type = given->getType().getNonReferenceType();
    if (!kinds.erased(type) || kinds.view(type))
      return false;
    for (const Loan &loan : points(flow, given).loans)
      if (loan.root.kind == RootKind::Guard) {
        Value guarded;
        guarded.add(loan);
        cross(flow, guarded, type, true, at, what, holder);
        return true;
      }
    return false;
  }

  /// §3, rule 1: a value that crosses by copy.
  void crossCopy(Flow &flow, const clang::Expr *given, clang::QualType type,
                 clang::SourceLocation at, const std::string &what,
                 const Start &holder) {
    type = type.getNonReferenceType();
    if (type->isFunctionType() || type->isFunctionPointerType() ||
        type->isMemberPointerType())
      return;
    if (madeUnderLock(flow, given, at, what, holder))
      return;
    if (kinds.hides(type) && !unsent(flow, given).has_value())
      return;
    if (kinds.erased(type) && !kinds.view(type)) {
      if (sendsParameter(given) || kinds.sendable(type))
        return;
      // A local made from a function, or from a lambda, and never assigned:
      // what crosses is what it was made from.
      if (const std::optional<const clang::Expr *> made = madeFrom(given)) {
        if (*made != nullptr)
          crossCopy(flow, *made, (*made)->getType(), at, what, holder);
        return;
      }
      const std::string moved = moveInstead(subject(type));
      error(at, rule::ThreadSend,
            what + " is a " + typeName(type) +
                ", which does not say what it captured, and is handed to a "
                "thread",
            at,
            !moved.empty()
                ? moved
                : "pass the lambda itself, or take the callable as a "
                  "WEAVEC_SENDS parameter, which says that callers give one "
                  "that may be sent");
      return;
    }
    // (A shared pointer to a class that is safe to share, whatever its lock
    // guards: amendment 50.)
    if (CxxKinds::shared(type->getAsCXXRecordDecl()) && kinds.sendable(type))
      return;
    if (type->isPointerType() || kinds.view(type)) {
      const Value value =
          type->isPointerType() ? pointee(flow, given) : points(flow, given);
      const clang::QualType object =
          type->isPointerType() ? type->getPointeeType() : type;
      cross(flow, value, object,
            !readOnlyView(type) ||
                (type->isPointerType() && !kinds.frozen(object)),
            at, what, holder);
      return;
    }
    if (kinds.sendable(type))
      return;
    error(at, rule::ThreadSend,
          what + " is copied into a thread, and " + typeName(subject(type)) +
              " can be changed by two threads at once",
          at, why(type, false));
  }

  /// `expression` past parentheses and integer conversions that lose
  /// nothing (to a type at least as wide), which keep distinct values
  /// distinct.
  [[nodiscard]] const clang::Expr *
  widened(const clang::Expr *expression) const {
    for (;;) {
      expression = expression->IgnoreParens();
      const auto *cast = llvm::dyn_cast<clang::CastExpr>(expression);
      if (cast == nullptr)
        return expression;
      const clang::QualType to = cast->getType();
      const clang::QualType from = cast->getSubExpr()->getType();
      const bool keeps = cast->getCastKind() == clang::CK_LValueToRValue ||
                         cast->getCastKind() == clang::CK_NoOp ||
                         (cast->getCastKind() == clang::CK_IntegralCast &&
                          to->isIntegerType() && from->isIntegerType() &&
                          ast.getTypeSize(to) >= ast.getTypeSize(from));
      if (!keeps)
        return expression;
      expression = cast->getSubExpr();
    }
  }

  /// The parent of `statement` past parentheses and implicit casts.
  [[nodiscard]] const clang::Stmt *above(const clang::Stmt *statement) const {
    const clang::Stmt *up = parents.getParent(statement);
    while (llvm::isa_and_nonnull<clang::ParenExpr, clang::ImplicitCastExpr>(up))
      up = parents.getParent(up);
    return up;
  }

  /// Amendment: a lambda that uses a local container only as `v[i]`, `i` a
  /// by-copy capture it does not change of the counter of the innermost
  /// loop around the thread start, which nothing else in the loop changes:
  /// each iteration lends a different element. The counter, or null.
  [[nodiscard]] const clang::VarDecl *
  slotOf(const clang::Expr &start, const clang::LambdaExpr &closure,
         const clang::ValueDecl &container) {
    const clang::VarDecl *counter = nullptr;
    bool only = true;
    const clang::ValueDecl *index = nullptr;
    const auto visit = [&](const clang::Stmt *statement,
                           const auto &self) -> void {
      if (statement == nullptr || !only)
        return;
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement);
          named != nullptr && named->getDecl()->getCanonicalDecl() ==
                                  container.getCanonicalDecl()) {
        const clang::Expr *at = named;
        const clang::Stmt *up = above(at);
        const clang::Expr *subscript = nullptr;
        if (const auto *operation =
                llvm::dyn_cast_or_null<clang::CXXOperatorCallExpr>(up);
            operation != nullptr &&
            operation->getOperator() == clang::OO_Subscript &&
            operation->getNumArgs() == 2) {
          const auto *method = llvm::dyn_cast_or_null<clang::CXXMethodDecl>(
              operation->getDirectCallee());
          if (method != nullptr && kinds.accessor(*method) &&
              method->getReturnType()->isLValueReferenceType())
            subscript = operation->getArg(1);
        } else if (const auto *array =
                       llvm::dyn_cast_or_null<clang::ArraySubscriptExpr>(up)) {
          subscript = array->getIdx();
        }
        const auto *key = llvm::dyn_cast_or_null<clang::DeclRefExpr>(
            subscript == nullptr ? nullptr : widened(subscript));
        if (key == nullptr || !key->refersToEnclosingVariableOrCapture() ||
            (index != nullptr && key->getDecl() != index)) {
          only = false;
          return;
        }
        index = key->getDecl();
        return;
      }
      for (const clang::Stmt *child : statement->children())
        self(child, self);
    };
    visit(closure.getBody(), visit);
    if (!only || index == nullptr || !index->getType()->isIntegerType())
      return nullptr;
    // The index is a by-copy capture of a loop counter, unchanged in the
    // body.
    const auto *init = closure.capture_init_begin();
    for (const clang::LambdaCapture &capture : closure.captures()) {
      const clang::Expr *expression = *init++;
      if (!capture.capturesVariable() || capture.getCapturedVar() != index)
        continue;
      if (capture.getCaptureKind() != clang::LCK_ByCopy ||
          !lambdaReads(closure, *index))
        return nullptr;
      const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(
          expression == nullptr ? nullptr : expression->IgnoreParenImpCasts());
      counter = named == nullptr ? nullptr : variableOf(*named);
    }
    if (counter == nullptr)
      return nullptr;
    const clang::Stmt *at = &start;
    for (const clang::Stmt *up = parents.getParent(at); up != nullptr;
         at = up, up = parents.getParent(up)) {
      if (llvm::isa<clang::WhileStmt, clang::DoStmt, clang::CXXForRangeStmt>(
              up))
        return nullptr;
      const auto *loop = llvm::dyn_cast<clang::ForStmt>(up);
      if (loop == nullptr)
        continue;
      if (at != loop->getBody())
        return nullptr;
      return countsBy(*loop, *counter) ? counter->getCanonicalDecl() : nullptr;
    }
    return nullptr;
  }

  /// Amendment: `[&mine = v[i]]`, an element of a local container at the
  /// counter of the innermost loop around the thread start.
  [[nodiscard]] std::optional<const clang::VarDecl *>
  elementSlot(const clang::Expr &start, const clang::Expr *init) {
    const auto *element =
        llvm::dyn_cast<clang::CXXOperatorCallExpr>(strip(init));
    const auto *method = element == nullptr
                             ? nullptr
                             : llvm::dyn_cast_or_null<clang::CXXMethodDecl>(
                                   element->getDirectCallee());
    if (method == nullptr || element->getOperator() != clang::OO_Subscript ||
        element->getNumArgs() != 2 || !kinds.accessor(*method) ||
        !method->getReturnType()->isLValueReferenceType())
      return std::nullopt;
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
        element->getArg(1)->IgnoreParenImpCasts());
    const clang::VarDecl *counter =
        named == nullptr ? nullptr : variableOf(*named);
    if (counter == nullptr)
      return std::nullopt;
    const clang::Stmt *at = &start;
    for (const clang::Stmt *up = parents.getParent(at); up != nullptr;
         at = up, up = parents.getParent(up)) {
      if (llvm::isa<clang::WhileStmt, clang::DoStmt, clang::CXXForRangeStmt>(
              up))
        return std::nullopt;
      if (const auto *loop = llvm::dyn_cast<clang::ForStmt>(up))
        return at == loop->getBody() && countsBy(*loop, *counter)
                   ? std::optional(counter->getCanonicalDecl())
                   : std::nullopt;
    }
    return std::nullopt;
  }

  /// The loop's counter is declared in its init, stepped only by its
  /// increment (`++i`, `i++`, `i += n`, `n` a nonzero constant) and only
  /// read anywhere else in it.
  [[nodiscard]] bool countsBy(const clang::ForStmt &loop,
                              const clang::VarDecl &counter) {
    const auto *declaration =
        llvm::dyn_cast_or_null<clang::DeclStmt>(loop.getInit());
    if (declaration == nullptr ||
        !llvm::is_contained(declaration->decls(), &counter))
      return false;
    const clang::Expr *increment = loop.getInc();
    const clang::Expr *stepped = nullptr;
    if (const auto *unary = llvm::dyn_cast_or_null<clang::UnaryOperator>(
            increment == nullptr ? nullptr : increment->IgnoreParens());
        unary != nullptr && unary->isIncrementOp())
      stepped = unary->getSubExpr();
    else if (const auto *compound =
                 llvm::dyn_cast_or_null<clang::CompoundAssignOperator>(
                     increment == nullptr ? nullptr
                                          : increment->IgnoreParens());
             compound != nullptr &&
             compound->getOpcode() == clang::BO_AddAssign &&
             compound->getRHS()->getIntegerConstantExpr(ast).value_or(
                 llvm::APSInt()) != 0)
      stepped = compound->getLHS();
    const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(
        stepped == nullptr ? nullptr : stepped->IgnoreParenImpCasts());
    if (named == nullptr || named->getDecl() != &counter)
      return false;
    bool reads = true;
    const auto visit = [&](const clang::Stmt *statement,
                           const auto &self) -> void {
      if (statement == nullptr || !reads)
        return;
      if (const auto *use = llvm::dyn_cast<clang::DeclRefExpr>(statement);
          use != nullptr && use->getDecl() == &counter &&
          !llvm::isa_and_nonnull<clang::LambdaExpr>(above(use)))
        reads = constUse(use);
      for (const clang::Stmt *child : statement->children())
        self(child, self);
    };
    visit(loop.getCond(), visit);
    visit(loop.getBody(), visit);
    return reads;
  }

  /// §8, amendment: the callable an erased local was made from (null for a
  /// function), when it is never assigned again.
  [[nodiscard]] std::optional<const clang::Expr *>
  madeFrom(const clang::Expr *given) {
    const clang::VarDecl *variable = movedName(given);
    if (variable == nullptr || !ownLocal(*variable) ||
        llvm::isa<clang::ParmVarDecl>(variable) ||
        assignedLocals.contains(variable->getCanonicalDecl()))
      return std::nullopt;
    const auto *construct = llvm::dyn_cast_or_null<clang::CXXConstructExpr>(
        strip(variable->getInit()));
    if (construct == nullptr || construct->getNumArgs() != 1)
      return std::nullopt;
    const clang::Expr *source = construct->getArg(0)->IgnoreParenImpCasts();
    if (const auto *callee = llvm::dyn_cast<clang::DeclRefExpr>(source);
        callee != nullptr && llvm::isa<clang::FunctionDecl>(callee->getDecl()))
      return nullptr;
    if (lambdaOf(source) != nullptr)
      return source;
    return std::nullopt;
  }

  /// What the callable a thread starts with returns; null when unknown.
  [[nodiscard]] clang::QualType
  resultOf(llvm::ArrayRef<const clang::Expr *> crossing) {
    for (const clang::Expr *given : crossing) {
      clang::QualType type = given->getType();
      if (const clang::LambdaExpr *closure = lambdaOf(given))
        type = closure->getCallOperator()->getType();
      else if (type->isMemberPointerType())
        type = type->castAs<clang::MemberPointerType>()->getPointeeType();
      else if (type->isFunctionPointerType())
        type = type->getPointeeType();
      if (const auto *callable = type->getAs<clang::FunctionType>())
        return callable->getReturnType();
    }
    return {};
  }

  /// §3: what a thread start gives the thread it starts.
  void threadStart(Flow &flow, const clang::Expr &start,
                   llvm::ArrayRef<const clang::Expr *> crossing) {
    // A container that makes the thread object from its arguments holds it.
    const auto *container = llvm::dyn_cast<clang::CXXMemberCallExpr>(&start);
    const Start holder =
        container != nullptr
            ? holderFor(container->getImplicitObjectArgument(), false)
            : holderOf(start);
    if (holder.kind == Holder::Local && holder.replaces)
      llvm::erase_if(flow.lends, [&](const auto &entry) {
        return entry.first == holder.local;
      });
    if (holder.kind == Holder::Member && reachThis(flow, crossing))
      threadMember(start, *holder.member);
    flow.started = true;
    if (const clang::QualType result = resultOf(crossing);
        !result.isNull() && threadsOwn(result))
      error(start.getExprLoc(), rule::ThreadSend,
            "what the thread returns, " + typeName(result) +
                ", may refer to a 'thread_local' of its own",
            start.getExprLoc(), "return a copy");
    for (const clang::Expr *given : crossing) {
      if (madeUnderLock(flow, given, given->getExprLoc(), spell(given, ast),
                        holder))
        continue;
      const clang::LambdaExpr *closure = lambdaOf(given);
      if (closure == nullptr) {
        crossCopy(flow, given, given->getType(), given->getExprLoc(),
                  spell(given, ast), holder);
        continue;
      }
      const auto *init = closure->capture_init_begin();
      for (const clang::LambdaCapture &capture : closure->captures()) {
        const clang::Expr *expression = *init++;
        const clang::SourceLocation at = capture.getLocation().isValid()
                                             ? capture.getLocation()
                                             : closure->getBeginLoc();
        if (capture.capturesThis()) {
          const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
          if (method == nullptr || method->isStatic())
            continue;
          const clang::QualType self = method->getFunctionObjectParameterType();
          if (capture.getCaptureKind() == clang::LCK_StarThis)
            crossCopy(flow, nullptr, self, at, "'*this'", holder);
          else if (holder.kind != Holder::Member &&
                   !kinds.shareableBehind(self))
            error(at, rule::ThreadShare,
                  "'this' is shared with a thread, and " + typeName(self) +
                      " is not safe to share",
                  at, why(self, true));
          continue;
        }
        if (!capture.capturesVariable() || expression == nullptr)
          continue;
        const clang::ValueDecl *variable = capture.getCapturedVar();
        const std::string what = "'" + variable->getNameAsString() + "'";
        if (capture.getCaptureKind() == clang::LCK_ByRef) {
          const clang::QualType type =
              variable->getType().getNonReferenceType();
          const clang::VarDecl *slot =
              elementSlot(start, expression)
                  .value_or(slotOf(start, *closure, *variable));
          // A slot is lent again by the same expression in the loop's next
          // iteration: its loan is where that expression begins.
          if (madeUnderLock(flow, expression, at, what, holder))
            continue;
          cross(flow, object(flow, expression), type,
                !(readsLent(*closure, *variable) && kinds.frozen(type)),
                slot != nullptr ? expression->getBeginLoc() : at, what, holder,
                slot);
          continue;
        }
        crossCopy(flow, expression, variable->getType(), at, what, holder);
      }
    }
  }

  /// §7: whether what a thread is given leads to `*this`: a capture of
  /// `this` or of a member by reference, `this` as an argument, `std::ref`
  /// of a member.
  [[nodiscard]] bool reachThis(const Flow &flow,
                               llvm::ArrayRef<const clang::Expr *> crossing) {
    return llvm::any_of(crossing, [&](const clang::Expr *given) {
      const clang::LambdaExpr *closure = lambdaOf(given);
      Value value;
      if (closure != nullptr)
        value = captured(flow, *closure);
      else if (given->getType()->isPointerType() ||
               kinds.tracked(given->getType()))
        value = points(flow, given);
      return llvm::any_of(value.loans, [](const Loan &loan) {
        return loan.root.kind == RootKind::This;
      });
    });
  }

  /// §7: a thread member started with `this`.
  void threadMember(const clang::Expr &start, const clang::FieldDecl &member) {
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
    if (method == nullptr)
      return;
    const clang::CXXRecordDecl *record = method->getParent();
    if (record == nullptr || !record->hasDefinition())
      return;
    record = record->getDefinition();
    const std::string name = "'" + member.getNameAsString() + "'";
    std::string fault;
    clang::SourceLocation noteAt = member.getLocation();
    const clang::QualType self = method->getFunctionObjectParameterType();
    const clang::FieldDecl *later = nullptr;
    for (const clang::FieldDecl *field : record->fields())
      if (field->getFieldIndex() > member.getFieldIndex() &&
          !kinds.holdsThread(field->getType()))
        later = field;
    // The implicit members Clang has not declared yet count too.
    const bool copies =
        (record->needsImplicitCopyConstructor() &&
         !record->defaultedCopyConstructorIsDeleted()) ||
        (record->needsImplicitMoveConstructor() &&
         !record->defaultedMoveConstructorIsDeleted()) ||
        llvm::any_of(record->ctors(),
                     [](const clang::CXXConstructorDecl *constructor) {
                       return constructor->isCopyOrMoveConstructor() &&
                              !constructor->isDeleted();
                     });
    const bool assigns =
        llvm::any_of(record->methods(), [](const clang::CXXMethodDecl *other) {
          return (other->isCopyAssignmentOperator() ||
                  other->isMoveAssignmentOperator()) &&
                 !other->isDeleted() && !other->isImplicit();
        });
    if (later != nullptr) {
      fault = "the thread in " + name + " uses 'this', and '" +
              later->getNameAsString() + "' is destroyed before it is joined";
      noteAt = later->getLocation();
      error(start.getExprLoc(), rule::Escape, fault, noteAt,
            "declare " + name + " after every other member");
      return;
    }
    // Without virtual functions the thread reaches only this class's own
    // members, which a derived class's destructor leaves alone.
    if (record->isPolymorphic() && !record->hasAttr<clang::FinalAttr>()) {
      error(start.getExprLoc(), rule::Escape,
            "the thread in " + name +
                " uses 'this', and a class derived from " + typeName(self) +
                " would destroy its members before it is joined",
            record->getLocation(), "declare the class 'final'");
      return;
    }
    if (copies || assigns) {
      error(start.getExprLoc(), rule::Escape,
            "the thread in " + name + " uses 'this', and " + typeName(self) +
                " can be copied or moved away from it",
            record->getLocation(),
            "delete the copy constructor and the copy assignment: '" +
                record->getNameAsString() + "(const " +
                record->getNameAsString() + " &) = delete;'");
      return;
    }
    if (!kinds.shareableBehind(self))
      error(start.getExprLoc(), rule::ThreadShare,
            "'this' is shared with the thread in " + name + ", and " +
                typeName(self) + " is not safe to share",
            noteAt, why(self, true));
  }

  /// While `constUse` answers for a local that is lent to a thread, whose
  /// shareable objects may change (`sharesObjects`): the use of a reference to
  /// one that is asked about.
  const clang::Expr *ofOwned = nullptr;

  /// Amendment 47: `closure`, a thread's, only reads the local that it was
  /// lent, but for shareable objects that this owns.
  [[nodiscard]] bool readsLent(const clang::LambdaExpr &closure,
                               const clang::ValueDecl &local) {
    const llvm::SaveAndRestore<bool> shares(sharesObjects, true);
    return lambdaReads(closure, local);
  }

  /// §5: a use of a local against a loan a live thread object holds.
  void lentUse(const Flow &flow, const clang::VarDecl &variable,
               const clang::Expr &named, bool pointerBorrow,
               std::optional<bool> reads = std::nullopt) {
    for (const auto &[holder, lend] : flow.lends) {
      if (lend.local != variable.getCanonicalDecl())
        continue;
      const auto readsOnly = [&] {
        const llvm::SaveAndRestore<bool> shares(sharesObjects, true);
        const auto *of = llvm::dyn_cast<clang::DeclRefExpr>(&named);
        const bool itself = of != nullptr && variableOf(*of) == &variable;
        const llvm::SaveAndRestore<const clang::Expr *> by(
            ofOwned, itself ? nullptr : &named);
        return constUse(&named, false, pointerBorrow);
      };
      if (!lend.write && (reads.has_value() ? *reads : readsOnly()))
        continue;
      // The same capture, lending the next element in the loop's next
      // iteration.
      if (lend.slot != nullptr && named.getBeginLoc() == lend.at)
        continue;
      if (!emit ||
          !reportedLends.emplace(&variable, lend.at.getRawEncoding()).second)
        return;
      const std::string name = "'" + variable.getNameAsString() + "'";
      const std::string thread = "'" + holder->getNameAsString() + "'";
      std::string message = name;
      message += lend.write ? " is used while the thread "
                            : " is changed while the thread ";
      message += thread;
      message += lend.write ? " may be changing it" : " reads it";
      std::string note = thread;
      note += " was given ";
      note += name;
      note += " by reference here; join ";
      note += thread;
      note += " or end its scope first, or give each thread its own data and "
              "collect the results";
      report(named.getExprLoc(), rule::ThreadLent, message, lend.at, note);
      return;
    }
  }
  std::set<std::pair<const clang::VarDecl *, unsigned>> reportedLends;

  /// §5: the loans of the thread object `from` names move to `to`.
  static void moveLends(Flow &flow, const clang::Expr *from,
                        const clang::VarDecl *to) {
    const clang::VarDecl *variable = movedName(from);
    if (variable == nullptr || to == nullptr)
      return;
    variable = variable->getCanonicalDecl();
    for (auto &[holder, lend] : flow.lends)
      if (holder == variable)
        holder = to;
  }

  //===--------------------------------------------------------------------===//
  // RFC 0046 §6: guards and locked members
  //===--------------------------------------------------------------------===//

  /// The object a locked member is reached through: `this` (null), or a
  /// variable named directly, but not a pointer that may be pointed
  /// elsewhere unseen; nothing for any other expression.
  [[nodiscard]] std::optional<const clang::VarDecl *>
  lockedObject(const clang::Expr *base) const {
    base = base->IgnoreParenImpCasts();
    if (llvm::isa<clang::CXXThisExpr>(base))
      return nullptr;
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(base))
      if (const clang::VarDecl *variable = variableOf(*named);
          variable != nullptr &&
          !reseated.contains(variable->getCanonicalDecl()))
        return variable->getCanonicalDecl();
    return std::nullopt;
  }

  /// The lock member a guard is constructed from, and of which object.
  [[nodiscard]] std::optional<HeldGuard>
  guardOn(const clang::Expr *argument) const {
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(argument->IgnoreParenImpCasts());
    const auto *field =
        member == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    if (field == nullptr || !CxxKinds::lockClass(field->getType()))
      return std::nullopt;
    const std::optional<const clang::VarDecl *> object =
        lockedObject(member->getBase());
    if (!object.has_value())
      return std::nullopt;
    return HeldGuard{.object = *object, .lock = field};
  }

  /// A guard local constructed where it is declared.
  void declareGuard(Flow &flow, const clang::VarDecl &variable) {
    const auto *construct = llvm::dyn_cast_or_null<clang::CXXConstructExpr>(
        strip(variable.getInit()));
    if (construct == nullptr)
      return;
    const bool shared = CxxKinds::tableIs(variable.getType(), "guard(shared)");
    // RFC 0046, amendment 33: made with `std::defer_lock`, it holds nothing
    // until it takes its lock (`locks`).
    const auto defers = [](const clang::Expr *argument) {
      return CxxKinds::tableIs(argument->getType(), "deferred");
    };
    const bool deferred = llvm::any_of(construct->arguments(), defers);
    llvm::SmallVector<HeldGuard, 1> &locks =
        guardLocks[variable.getCanonicalDecl()];
    locks.clear();
    for (const clang::Expr *argument : construct->arguments()) {
      if (llvm::isa<clang::CXXDefaultArgExpr>(argument) || defers(argument))
        continue;
      if (!CxxKinds::lockClass(argument->getType())) {
        error(argument->getExprLoc(), rule::NotModeled,
              "a guard constructed with a tag or from another guard is not "
              "followed by the rules",
              argument->getExprLoc(),
              "construct the guard from the lock alone ('std::unique_lock "
              "lock(mu_);'), with 'std::defer_lock' to take the lock later, "
              "or with 'std::try_to_lock' and a test ('if (lock)')");
        return;
      }
      if (std::optional<HeldGuard> guard = guardOn(argument)) {
        if (!deferred)
          lockedTwice(flow, *guard, argument->getExprLoc(), nullptr);
        guard->guard = variable.getCanonicalDecl();
        guard->shared = shared;
        if (!deferred)
          flow.guards.push_back(*guard);
        locks.push_back(*guard);
      }
    }
  }

  /// A lock taken where a guard already holds it: the thread waits for
  /// itself (not for a `std::recursive_mutex`). `method` is the member function
  /// that takes it.
  void lockedTwice(const Flow &flow, const HeldGuard &taken,
                   clang::SourceLocation at,
                   const clang::CXXMethodDecl *method) {
    const llvm::SmallVector<HeldGuard, 2> held =
        heldOn(flow, taken.object, taken.lock);
    if (held.empty() || CxxKinds::tableIs(taken.lock->getType(), "reenters"))
      return;
    const std::string lock = "'" + taken.lock->getNameAsString() + "'";
    const std::string guard = "'" + held.front().guard->getNameAsString() + "'";
    if (method == nullptr)
      error(at, rule::LockHeld,
            "a second lock on " + lock + ", which " + guard +
                " already holds here, waits forever",
            at, "use what the lock guards under the guard that is held");
    else
      error(at, rule::LockHeld,
            "'" + method->getNameAsString() + "' takes a lock on " + lock +
                ", which " + guard +
                " already holds here, and would wait forever",
            at,
            "end the scope of " + guard + " before the call, or give '" +
                method->getNameAsString() +
                "' the guard instead of a lock of its own: "
                "'std::unique_lock<" +
                taken.lock->getType().getUnqualifiedType().getAsString(
                    ast.getPrintingPolicy()) +
                "> &lock'");
  }

  /// Whether `statement`, of a member function whose body this file has,
  /// takes `lock` of `*this` with a guard, itself or in a member function it
  /// calls on `*this`.
  [[nodiscard]] static bool
  takesLock(const clang::Stmt *statement, const clang::FieldDecl *lock,
            llvm::SmallPtrSetImpl<const clang::FunctionDecl *> &seen) {
    if (statement == nullptr || llvm::isa<clang::LambdaExpr>(statement))
      return false;
    const auto ofThis = [](const clang::Expr *object) {
      return object != nullptr &&
             llvm::isa<clang::CXXThisExpr>(object->IgnoreParenImpCasts());
    };
    if (const auto *construct =
            llvm::dyn_cast<clang::CXXConstructExpr>(statement);
        construct != nullptr && CxxKinds::guardClass(construct->getType()))
      for (const clang::Expr *argument : construct->arguments())
        if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(
                argument->IgnoreParenImpCasts());
            member != nullptr && member->getMemberDecl() == lock &&
            ofThis(member->getBase()))
          return true;
    if (const auto *call = llvm::dyn_cast<clang::CXXMemberCallExpr>(statement);
        call != nullptr && call->getMethodDecl() != nullptr &&
        ofThis(call->getImplicitObjectArgument())) {
      const clang::FunctionDecl *defined = nullptr;
      if (call->getMethodDecl()->hasBody(defined) &&
          seen.insert(defined).second &&
          takesLock(defined->getBody(), lock, seen))
        return true;
    }
    return llvm::any_of(statement->children(), [&](const clang::Stmt *child) {
      return takesLock(child, lock, seen);
    });
  }

  /// The lambda a local names, when `expression` is that local, or a copy
  /// of it made for an argument.
  [[nodiscard]] static std::pair<const clang::LambdaExpr *,
                                 const clang::DeclRefExpr *>
  namedLambda(const clang::Expr *expression) {
    expression = strip(expression);
    while (expression != nullptr) {
      if (const auto *temporary =
              llvm::dyn_cast<clang::MaterializeTemporaryExpr>(expression))
        expression = strip(temporary->getSubExpr());
      else if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(expression))
        expression = strip(cast->getSubExpr());
      else if (const auto *copy =
                   llvm::dyn_cast<clang::CXXConstructExpr>(expression);
               copy != nullptr && copy->getNumArgs() >= 1 &&
               (copy->getConstructor()->isCopyOrMoveConstructor() ||
                CxxKinds::anyCallable(copy->getType())))
        expression = strip(copy->getArg(0));
      else
        break;
    }
    const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(expression);
    const clang::VarDecl *variable =
        named == nullptr ? nullptr : variableOf(*named);
    if (variable == nullptr || !variable->hasLocalStorage() ||
        !CxxKinds::anyLambda(variable->getType()))
      return {};
    return {lambdaInPlace(variable->getInit()), named};
  }

  /// An object of `type` may hold the closure `lambda`, or one it does not
  /// name.
  [[nodiscard]] bool mayHold(clang::QualType type,
                             const clang::CXXRecordDecl &lambda,
                             unsigned depth = 0) {
    type = type.getNonReferenceType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr)
      return false;
    if (record == lambda.getDefinition() || kinds.erased(type) || depth > 8)
      return true;
    if (const auto *specialization =
            llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
        specialization != nullptr &&
        llvm::any_of(CxxKinds::typeArguments(*specialization),
                     [&](clang::QualType argument) {
                       return mayHold(argument, lambda, depth + 1);
                     }))
      return true;
    return !isLibrary(*record) &&
           (llvm::any_of(record->bases(),
                         [&](const clang::CXXBaseSpecifier &base) {
                           return mayHold(base.getType(), lambda, depth + 1);
                         }) ||
            llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
              return mayHold(field->getType(), lambda, depth + 1);
            }));
  }

  /// How often `variable` is named in `statement`.
  [[nodiscard]] static unsigned countUses(const clang::Stmt *statement,
                                          const clang::ValueDecl *variable) {
    if (statement == nullptr)
      return 0;
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement);
    unsigned uses = named != nullptr && named->getDecl() == variable ? 1 : 0;
    for (const clang::Stmt *child : statement->children())
      uses += countUses(child, variable);
    return uses;
  }

  /// §6: a lambda a local names runs where it is called, or passed to be
  /// called, with the guards held at each of those; one a new object may
  /// hold runs anywhere.
  void runsNamed(const Flow &flow, const clang::Expr *expression,
                 const clang::Expr &call) {
    const auto [lambda, named] = namedLambda(expression);
    if (lambda == nullptr || llvm::isa<clang::CXXConstructExpr>(call) ||
        (call.isPRValue() &&
         mayHold(call.getType(), *lambda->getLambdaClass())))
      return;
    const auto [use, first] = kinds.namedLambdas.try_emplace(lambda);
    if (first)
      use->second.uses = countUses(&body, named->getDecl());
    use->second.run.insert(named);
    const auto [found, inserted] =
        kinds.lambdaGuards.try_emplace(lambda, flow.guards);
    if (!inserted)
      llvm::erase_if(found->second, [&](const HeldGuard &held) {
        return !llvm::is_contained(flow.guards, held);
      });
  }

  /// What each guard local was constructed on, to take again (`locks`).
  llvm::DenseMap<const clang::VarDecl *, llvm::SmallVector<HeldGuard, 1>>
      guardLocks;

  /// The guard takes the locks it was made on.
  void relock(Flow &flow, const clang::VarDecl *guard,
              clang::SourceLocation at) {
    const auto made = guardLocks.find(guard->getCanonicalDecl());
    if (made == guardLocks.end())
      return;
    for (const HeldGuard &held : made->second)
      if (!llvm::is_contained(flow.guards, held)) {
        lockedTwice(flow, held, at, nullptr);
        flow.guards.push_back(held);
      }
  }

  /// RFC 0046, amendment 37: the guards that hold their locks where
  /// `condition` is `truth`: `if (lock)`, `if (!lock.try_lock()) return;`.
  void holdsWhen(Flow &flow, const clang::Expr *condition, bool truth) {
    if (condition == nullptr || guardLocks.empty())
      return;
    condition = condition->IgnoreParenImpCasts();
    const clang::Expr *same = nullptr;
    if (const auto *full = llvm::dyn_cast<clang::ExprWithCleanups>(condition))
      same = full->getSubExpr();
    else if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(condition))
      same = cast->getSubExpr();
    if (same != nullptr) {
      holdsWhen(flow, same, truth);
      return;
    }
    if (const auto *negated = llvm::dyn_cast<clang::UnaryOperator>(condition);
        negated != nullptr && negated->getOpcode() == clang::UO_LNot) {
      holdsWhen(flow, negated->getSubExpr(), !truth);
      return;
    }
    if (const auto *both = llvm::dyn_cast<clang::BinaryOperator>(condition);
        both != nullptr &&
        both->getOpcode() == (truth ? clang::BO_LAnd : clang::BO_LOr)) {
      holdsWhen(flow, both->getLHS(), truth);
      holdsWhen(flow, both->getRHS(), truth);
      return;
    }
    const auto *call = llvm::dyn_cast<clang::CXXMemberCallExpr>(condition);
    if (call == nullptr || call->getMethodDecl() == nullptr || !truth)
      return;
    const clang::Expr *object = call->getImplicitObjectArgument();
    const clang::VarDecl *guard =
        CxxKinds::guardClass(object->getType()) ? guardNamed(object) : nullptr;
    if (guard == nullptr ||
        !(llvm::isa<clang::CXXConversionDecl>(call->getMethodDecl()) ||
          listed(*call->getMethodDecl(), object->getType(), "holds")))
      return;
    if (const auto made = guardLocks.find(guard->getCanonicalDecl());
        made != guardLocks.end())
      for (const HeldGuard &held : made->second)
        if (!llvm::is_contained(flow.guards, held))
          flow.guards.push_back(held);
  }

  /// The condition `block` branches on: of `a && b`, the operand it evaluated.
  [[nodiscard]] static const clang::Expr *
  branchOn(const clang::CFGBlock &block) {
    if (const clang::Expr *last = block.getLastCondition())
      return last;
    // (A call that may throw ends its block, and the branch has its own.)
    const clang::Expr *condition = nullptr;
    if (const auto *either =
            llvm::dyn_cast<clang::BinaryOperator>(block.getTerminatorStmt()))
      condition = either->getLHS();
    else
      condition = llvm::dyn_cast_or_null<clang::Expr>(
          block.getTerminatorCondition(/*StripParens=*/true));
    while (condition != nullptr) {
      const auto *either =
          llvm::dyn_cast<clang::BinaryOperator>(condition->IgnoreParens());
      if (either == nullptr || !either->isLogicalOp())
        break;
      condition = either->getRHS();
    }
    return condition;
  }

  /// What `block` leaves for its successor `index`.
  [[nodiscard]] Flow leaving(const clang::CFGBlock &block, unsigned index,
                             const Flow &out) {
    Flow flow = out;
    if (block.succ_size() == 2 &&
        llvm::isa_and_nonnull<clang::IfStmt, clang::WhileStmt, clang::ForStmt,
                              clang::DoStmt, clang::ConditionalOperator,
                              clang::BinaryOperator>(block.getTerminatorStmt()))
      holdsWhen(flow, branchOn(block), index == 0);
    return flow;
  }

  /// A guard of this function on `object`'s lock `lock` that is alive at
  /// `use`, where it may not hold it.
  [[nodiscard]] const clang::VarDecl *
  guardBeside(const clang::VarDecl *object, const clang::FieldDecl *lock,
              const clang::Stmt &use) const {
    for (const clang::Stmt *at = &use; at != nullptr;
         at = parents.getParent(at))
      for (const clang::Stmt *child : at->children())
        if (const auto *declared =
                llvm::dyn_cast_or_null<clang::DeclStmt>(child))
          for (const clang::Decl *each : declared->decls())
            if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(each))
              if (const auto made =
                      guardLocks.find(variable->getCanonicalDecl());
                  made != guardLocks.end() &&
                  llvm::any_of(made->second, [&](const HeldGuard &guard) {
                    return guard.object == object && guard.lock == lock;
                  }))
                return variable;
    return nullptr;
  }

  /// §6: a guard that ends, or gives its lock away for a while, ends the
  /// borrows taken under it.
  void unlock(Flow &flow, const clang::VarDecl *guard, clang::SourceLocation at,
              bool ends) {
    Value value;
    value.loans.push_back(
        {.root = {.kind = RootKind::Guard, .base = guard}, .depth = 0});
    invalidate(flow, value, Ends::All, End::Why::Unlocked, at, nullptr);
    // Amendment 50: and what an iterator read from a guarded member is into.
    for (auto &[variable, borrow] : flow.borrows)
      if (borrow.end.why == End::Why::None)
        if (const auto *const loan =
                llvm::find_if(borrow.loans,
                              [&](const Loan &each) {
                                return each.root.kind == RootKind::Guard &&
                                       each.root.base == guard &&
                                       each.root.beyond &&
                                       keepsPositions(each.root);
                              });
            loan != borrow.loans.end())
          borrow.end = {
              .why = End::Why::Unlocked, .at = at, .root = loan->root};
    if (ends)
      llvm::erase_if(flow.guards, [&](const HeldGuard &held) {
        return held.guard == guard;
      });
  }

  /// Amendment 50: `root` is a member that keeps iterators of a list beside it.
  [[nodiscard]] bool keepsPositions(const Root &root) {
    return root.field != nullptr && lockedMember(*root.field) != nullptr &&
           !kinds.sendableMember(root.field->getType());
  }

  /// The guards held on `object`'s lock `lock`.
  [[nodiscard]] static llvm::SmallVector<HeldGuard, 2>
  heldOn(const Flow &flow, const clang::VarDecl *object,
         const clang::FieldDecl *lock) {
    llvm::SmallVector<HeldGuard, 2> held;
    for (const HeldGuard &guard : flow.guards)
      if (guard.object == object && guard.lock == lock)
        held.push_back(guard);
    return held;
  }

  /// A locked member, or a thread member, of a class with such members.
  [[nodiscard]] const LockedClass *lockedMember(const clang::FieldDecl &field) {
    const auto *record =
        llvm::dyn_cast<clang::CXXRecordDecl>(field.getParent());
    if (record == nullptr || record->isLambda() || isLibrary(*record))
      return nullptr;
    const LockedClass &info = kinds.lockedClass(*record);
    if (info.locked.contains(&field) || info.threads.contains(&field))
      return &info;
    return nullptr;
  }

  /// A member that needs no lock if it is `const`, for a note.
  [[nodiscard]] std::string constNote(const clang::FieldDecl &field) {
    const clang::QualType type = field.getType();
    if (type.isConstQualified() || type->isReferenceType() ||
        !kinds.frozen(type) || kinds.holdsThread(type))
      return {};
    const std::string name = field.getNameAsString();
    return "; or, if only constructors set it, declare it '" +
           (type->isPointerType() ? shownType(type, ast) + "const "
                                  : "const " + shownType(type, ast) + " ") +
           name + "', which needs no lock";
  }

  /// §6, the rule: a locked member used where no guard on its object's lock
  /// is held.
  void lockedUse(const Flow &flow, const clang::MemberExpr &member) {
    const auto *field =
        llvm::dyn_cast<clang::FieldDecl>(member.getMemberDecl());
    const LockedClass *info = field == nullptr ? nullptr : lockedMember(*field);
    if (info == nullptr || !emit)
      return;
    const std::optional<const clang::VarDecl *> object =
        lockedObject(member.getBase());
    const bool thread = info->threads.contains(field);
    if (!llvm::isa<clang::CXXDestructorDecl>(function) &&
        positionsKept(*field, *info) && mayGiveElements(member))
      report(member.getMemberLoc(), rule::LockHeld,
             "the elements of '" + field->getNameAsString() +
                 "' may go to another list here, and " +
                 typeName(ast.getCanonicalTagType(field->getParent())) +
                 " keeps iterators to them",
             member.getMemberLoc(),
             "an iterator that a member keeps is used under the lock of this "
             "object, which does not guard the other list: move the elements "
             "('std::move(*it)') and erase them, or clear what keeps the "
             "iterators and copy the list");
    // A constructor and a destructor run where no other thread has the
    // object, unless its own thread, or one it started, may already run;
    // member initializers run before it starts.
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
    if (object.has_value() && *object == nullptr && method != nullptr &&
        llvm::isa<clang::CXXConstructorDecl, clang::CXXDestructorDecl>(
            method) &&
        ((info->threads.empty() && !flow.started) || thread ||
         !parents.hasParent(&member)))
      return;
    const std::string name = "'" + field->getNameAsString() + "'";
    const std::string lock =
        info->lock == nullptr ? "" : "'" + info->lock->getNameAsString() + "'";
    if (!reportedLocks.insert(member.getMemberLoc().getRawEncoding()).second)
      return;
    if (!object.has_value()) {
      report(member.getMemberLoc(), rule::LockHeld,
             name + " is reached through an expression the rules do not "
                    "follow to its lock",
             member.getMemberLoc(),
             "name the object first ('auto &queue = *owner;'), then take "
             "its lock with a guard");
      return;
    }
    const llvm::SmallVector<HeldGuard, 2> held =
        info->lock == nullptr ? llvm::SmallVector<HeldGuard, 2>()
                              : heldOn(flow, *object, info->lock);
    if (const clang::VarDecl *guard =
            held.empty() && info->lock != nullptr
                ? guardBeside(*object, info->lock, member)
                : nullptr) {
      const std::string own = guard->getNameAsString();
      report(member.getMemberLoc(), rule::LockHeld,
             name + " is used without a lock on " + lock, guard->getLocation(),
             "'" + own + "' may not hold it there: 'if (" + own +
                 ")' tests whether it does, '" + own + ".lock();' takes it");
      return;
    }
    if (held.empty()) {
      const std::string which =
          lock.empty() ? "mutex_" : lock.substr(1, lock.size() - 2);
      std::string advice;
      if (kinds.holdsThread(field->getType()))
        advice = llvm::formatv(
            "a thread that needs the lock is not joined while it is held: take "
            "the threads out under it, 'auto mine = [&] {{ const "
            "std::lock_guard lock({0}); return std::exchange({1}, {{}); }();', "
            "and join 'mine' after it",
            which, field->getName());
      else if (info->lock == nullptr)
        advice = "give the class a 'std::mutex' member, and use " + name +
                 " under a guard on it";
      else
        advice = llvm::formatv(
            "hold one for as long as {0} or a reference into it is used: "
            "'std::lock_guard lock({1});'; a function called with the lock "
            "held takes its caller's guard instead: 'std::unique_lock<{2}> "
            "&lock'{3}",
            name, which,
            info->lock->getType().getUnqualifiedType().getAsString(
                ast.getPrintingPolicy()),
            constNote(*field));
      report(member.getMemberLoc(), rule::LockHeld,
             info->lock == nullptr
                 ? name + " is a thread member, used outside the constructor "
                          "and the destructor of a class with no lock"
                 : name + " is used without a lock on " + lock,
             member.getMemberLoc(), advice);
      return;
    }
    if (llvm::any_of(held,
                     [](const HeldGuard &guard) { return !guard.shared; }))
      return;
    if (!constUse(&member) || !kinds.frozen(field->getType()))
      report(member.getMemberLoc(), rule::LockHeld,
             name + " is changed under a shared lock on " + lock +
                 ", which other readers hold too",
             member.getMemberLoc(),
             "change it under an exclusive guard ('std::unique_lock "
             "lock(" +
                 lock.substr(1, lock.size() - 2) + ");')");
  }
  std::set<unsigned> reportedLocks;

  /// §6: the guards a member of a locked class finds held at its start (a
  /// guard parameter), and those a lambda inherits from where it is
  /// written.
  void entryGuards(Flow &flow) {
    for (const clang::ParmVarDecl *parameter : function.parameters())
      if (sends(parameter) && kinds.hides(parameter->getType()))
        flow.sent.push_back(parameter->getCanonicalDecl());
    if (writtenAs != nullptr) {
      if (const auto found = kinds.lambdaGuards.find(writtenAs);
          found != kinds.lambdaGuards.end()) {
        const auto named = kinds.namedLambdas.find(writtenAs);
        if (named == kinds.namedLambdas.end() ||
            named->second.run.size() == named->second.uses)
          flow.guards = found->second;
      }
      return;
    }
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
    if (method == nullptr || method->isStatic())
      return;
    const LockedClass &info = kinds.lockedClass(*method->getParent());
    if (info.lock == nullptr)
      return;
    for (const clang::ParmVarDecl *parameter : function.parameters())
      if (parameter->getType()->isLValueReferenceType() &&
          CxxKinds::guardClass(parameter->getType()))
        flow.guards.push_back({.guard = parameter->getCanonicalDecl(),
                               .object = nullptr,
                               .lock = info.lock,
                               .shared = CxxKinds::tableIs(parameter->getType(),
                                                           "guard(shared)")});
  }

  /// §6 at a call: locks taken by hand, guards used as the rules do not
  /// follow, guards handed to helpers, and what a lambda inherits.
  void lockCall(Flow &flow, const Call &call, const clang::Expr &expression) {
    const bool library = call.callee != nullptr && isLibrary(*call.callee);
    if (call.object != nullptr && call.method != nullptr &&
        !call.method->isConst() && !call.method->isStatic() &&
        !llvm::isa<clang::CXXConstructorDecl, clang::CXXDestructorDecl>(
            call.method)) {
      const clang::QualType type = objectType(call);
      if (CxxKinds::lockClass(type))
        error(call.at, rule::LockHeld,
              "'" + call.method->getNameAsString() +
                  "' takes or releases a lock by hand",
              call.at,
              "take the lock with a guard object, which releases it on every "
              "path: 'std::lock_guard lock(mu);'");
      if (CxxKinds::guardClass(type))
        if (const clang::VarDecl *guard = guardNamed(call.object)) {
          if (listed(*call.method, type, "resets")) {
            if (llvm::isa<clang::ParmVarDecl>(guard))
              error(call.at, rule::LockHeld,
                    "a helper releases the guard it was given", call.at,
                    "release the lock in the function that took it");
            unlock(flow, guard, call.at, /*ends=*/true);
          } else if (listed(*call.method, type, "locks") &&
                     guardLocks.contains(guard)) {
            // The guard takes its lock again; borrows taken before stay
            // ended.
            relock(flow, guard, call.at);
          } else if (!listed(*call.method, type, "holds")) {
            error(call.at, rule::NotModeled,
                  "'" + call.method->getNameAsString() +
                      "' on a guard is not followed by the rules",
                  call.at,
                  "hold the lock for a scope with one guard, and end the "
                  "scope to release it");
          }
        }
    }
    for (const Call::Argument &argument : call.arguments) {
      const clang::QualType given = argument.expression->getType();
      const clang::QualType parameter = argument.parameter == nullptr
                                            ? clang::QualType()
                                            : argument.parameter->getType();
      if (CxxKinds::lockClass(given) &&
          !CxxKinds::guardClass(expression.getType()) &&
          !(parameter.isNull() ||
            (parameter->isReferenceType() &&
             parameter->getPointeeType().isConstQualified())))
        error(argument.expression->getExprLoc(), rule::NotModeled,
              "a lock handed to " + called(call.callee) +
                  " is not followed by the rules",
              argument.expression->getExprLoc(),
              "take each lock with a guard; 'std::scoped_lock both(a.mu_, "
              "b.mu_);' takes two");
      if (!CxxKinds::guardClass(given))
        continue;
      const clang::VarDecl *guard = guardNamed(argument.expression);
      if (guard == nullptr)
        continue;
      if (parameter.isNull() || !parameter->isLValueReferenceType()) {
        error(argument.expression->getExprLoc(), rule::NotModeled,
              "a guard that is moved or copied is not followed by the rules",
              argument.expression->getExprLoc(),
              "pass the guard by reference ('std::unique_lock<std::mutex> "
              "&lock')");
        continue;
      }
      if (parameter->getPointeeType().isConstQualified())
        continue;
      // A guard passed to be given away for a while (a condition
      // variable's `wait`) ends the borrows taken under it.
      unlock(flow, guard, argument.expression->getExprLoc(), /*ends=*/false);
      // (`std::lock(first, second)` takes the locks of both.)
      if (standardFunction(call, "locks"))
        relock(flow, guard, call.at);
      if (library || call.method == nullptr)
        continue;
      // Helpers take the guard: one held on the lock of the object the
      // helper is called on.
      const LockedClass &info = kinds.lockedClass(*call.method->getParent());
      std::optional<const clang::VarDecl *> object =
          call.object == nullptr
              ? std::optional<const clang::VarDecl *>(nullptr)
              : lockedObject(call.object);
      if (info.lock == nullptr || !object.has_value() ||
          llvm::none_of(
              heldOn(flow, *object, info.lock),
              [&](const HeldGuard &held) { return held.guard == guard; }))
        error(argument.expression->getExprLoc(), rule::LockHeld,
              "the guard passed to " + called(call.callee) +
                  " is not held on the lock of the object it is called on",
              argument.expression->getExprLoc(),
              "pass a guard on that object's lock, taken in this function");
    }
    // A member function that takes the lock itself, where it is held.
    if (call.object != nullptr && call.method != nullptr && !library)
      if (const LockedClass &info =
              kinds.lockedClass(*call.method->getParent());
          info.lock != nullptr)
        if (const std::optional<const clang::VarDecl *> object =
                lockedObject(call.object);
            object.has_value() && !heldOn(flow, *object, info.lock).empty()) {
          llvm::SmallPtrSet<const clang::FunctionDecl *, 8> seen;
          const clang::FunctionDecl *defined = nullptr;
          if (call.method->hasBody(defined) &&
              takesLock(defined->getBody(), info.lock, seen))
            lockedTwice(flow, {.object = *object, .lock = info.lock}, call.at,
                        call.method);
        }
    // Lambdas run where they are written, with the guards held there; but
    // not on a thread of their own.
    if (kinds.startOf(expression).has_value())
      return;
    if (call.object != nullptr && call.method != nullptr &&
        call.method->getOverloadedOperator() == clang::OO_Call) {
      if (const clang::LambdaExpr *written = lambdaInPlace(call.object))
        kinds.lambdaGuards[written] = flow.guards;
      else
        runsNamed(flow, call.object, expression);
    }
    for (const Call::Argument &argument : call.arguments) {
      if (keeps(argument.parameter) || sends(argument.parameter))
        continue;
      if (const clang::LambdaExpr *written = lambdaInPlace(argument.expression))
        kinds.lambdaGuards[written] = flow.guards;
      else
        runsNamed(flow, argument.expression, expression);
    }
  }

  /// A guard local or parameter named directly.
  [[nodiscard]] static const clang::VarDecl *
  guardNamed(const clang::Expr *expression) {
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(expression->IgnoreParenImpCasts());
    const clang::VarDecl *variable =
        named == nullptr ? nullptr : variableOf(*named);
    return variable == nullptr ? nullptr : variable->getCanonicalDecl();
  }

  /// A lambda written in place as an expression (not through a local).
  [[nodiscard]] static const clang::LambdaExpr *
  lambdaInPlace(const clang::Expr *expression) {
    expression = strip(expression);
    while (expression != nullptr) {
      if (const auto *written = llvm::dyn_cast<clang::LambdaExpr>(expression))
        return written;
      if (const auto *temporary =
              llvm::dyn_cast<clang::MaterializeTemporaryExpr>(expression))
        expression = strip(temporary->getSubExpr());
      else if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(expression))
        expression = strip(cast->getSubExpr());
      else
        return nullptr;
    }
    return nullptr;
  }

  /// RFC 0046 at a call: thread starts, joins and detaches, locks and
  /// guards, WEAVEC_SENDS arguments.
  void threads(Flow &flow, const Call &call, const clang::Expr &expression) {
    const CxxKinds::Relying noted(kinds, call.at, emit);
    if (const std::optional<llvm::SmallVector<const clang::Expr *, 4>>
            crossing = kinds.startOf(expression)) {
      threadStart(flow, expression, *crossing);
      // What a thread stores in a local lent to it is there when it ends.
      for (const clang::Expr *given : *crossing)
        if (const clang::LambdaExpr *lambda = lambdaOf(given))
          storesViews(flow, *lambda, call, nullptr);
    }
    lockCall(flow, call, expression);
    // §2 (D4): what an owning pointer reached through a `const` path holds
    // is used as `const`.
    if (call.object != nullptr && call.method != nullptr &&
        call.method->isConst() &&
        CxxKinds::libraryOwner(call.method->getParent()) &&
        call.object->IgnoreParenImpCasts()->getType().isConstQualified()) {
      const clang::QualType result = call.method->getReturnType();
      if (CxxKinds::pointerLike(result) &&
          !result->getPointeeType().isConstQualified() &&
          !kinds.shareable(result->getPointeeType()) &&
          !constUse(&expression, result->isPointerType()) && emit &&
          constPaths
              .insert(ast.getSourceManager().getExpansionLineNumber(call.at))
              .second)
        error(call.at, rule::OwnerPath,
              spell(call.object, ast) +
                  " is 'const' here, and what it points to is written",
              call.at,
              "write it in a member function that is not 'const', or keep "
              "what changes in a 'std::atomic' or behind a lock; to only read "
              "it, take it as 'const': 'const auto &' or "
              "'std::as_const(*" +
                  bare(call.object) + ")'");
    }
    if (call.object != nullptr && call.method != nullptr) {
      const clang::QualType type = objectType(call);
      const clang::VarDecl *holder = viewLocal(call.object);
      if (listed(*call.method, type, "joins") && holder != nullptr) {
        llvm::erase_if(flow.lends, [&](const auto &entry) {
          return entry.first == holder;
        });
        flow.borrows[holder].loans.clear();
      } else if (listed(*call.method, type, "detaches")) {
        // §5: a detached thread outlives everything it borrowed.
        const Value held = points(flow, call.object);
        if (!held.loans.empty())
          error(call.at, rule::Escape,
                "the thread " + spell(call.object, ast) +
                    " is detached while it holds a reference to " +
                    nameOf(held.loans.front().root),
                call.at,
                "capture by value what the thread needs, or keep the thread "
                "object and join it");
      } else if (holder != nullptr && kinds.holdsThread(type) &&
                 (listed(*call.method, type, "resets") ||
                  call.method->getOverloadedOperator() == clang::OO_Equal)) {
        if (call.method->getOverloadedOperator() == clang::OO_Equal &&
            !call.arguments.empty() &&
            kinds.startOf(*strip(call.arguments.front().expression)) ==
                std::nullopt)
          llvm::erase_if(flow.lends, [&](const auto &entry) {
            return entry.first == holder;
          });
        if (call.method->getOverloadedOperator() == clang::OO_Equal &&
            !call.arguments.empty())
          moveLends(flow, call.arguments.front().expression, holder);
        else
          llvm::erase_if(flow.lends, [&](const auto &entry) {
            return entry.first == holder;
          });
      } else if (holder != nullptr && kinds.holdsThread(type) &&
                 !call.method->isConst()) {
        for (const Call::Argument &argument : call.arguments)
          if (kinds.holdsThread(argument.expression->getType()))
            moveLends(flow, argument.expression, holder);
      }
    }
    // §8: what a WEAVEC_SENDS parameter is given, and what is stored in
    // what other threads take it from.
    for (const Call::Argument &argument : call.arguments)
      if (sends(argument.parameter))
        if (const std::optional<Unsent> why = unsent(flow, argument.expression))
          unsentValue(flow, *why, "");
    storedHidden(flow, call, expression);
  }

  /// §8: why a value may hold what must not be handed to another thread:
  /// the lambda whose captures say so, or the expression, `typed` when its
  /// own type says so.
  struct Unsent {
    const clang::Expr *given = nullptr;
    const clang::LambdaExpr *closure = nullptr;
    bool typed = false;
    /// It is a callable called with the member, which may store there.
    bool called = false;
  };

  /// §8: a value of a type that hides what it holds may be sent when it is
  /// made from what may: a WEAVEC_SENDS parameter, a lambda whose captures
  /// are sendable, a local that holds only such, what a lock already
  /// guards, or parts that are each one of these (`Entry{1, task}`).
  [[nodiscard]] std::optional<Unsent>
  unsent(const Flow &flow, const clang::Expr *given, unsigned depth = 0) {
    const clang::Expr *shown = given;
    const clang::Expr *e = strip(given);
    if (e == nullptr)
      return std::nullopt;
    const auto each = [&](auto &&parts) -> std::optional<Unsent> {
      for (const clang::Expr *part : parts)
        if (std::optional<Unsent> found = unsent(flow, part, depth + 1))
          return found;
      return std::nullopt;
    };
    const Unsent unknown{.given = shown};
    if (depth > 32)
      return unknown;
    if (const auto *closure = llvm::dyn_cast<clang::LambdaExpr>(e)) {
      if (sentClosure(flow, *closure, depth + 1))
        return std::nullopt;
      return Unsent{.given = shown, .closure = closure};
    }
    if (const auto *temporary =
            llvm::dyn_cast<clang::MaterializeTemporaryExpr>(e))
      return unsent(flow, temporary->getSubExpr(), depth + 1);
    if (const auto *list = llvm::dyn_cast<clang::CXXStdInitializerListExpr>(e))
      return unsent(flow, list->getSubExpr(), depth + 1);
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(e))
      return each(list->inits());
    if (const auto *list = llvm::dyn_cast<clang::CXXParenListInitExpr>(e))
      return each(list->getInitExprs());
    if (const auto *init = llvm::dyn_cast<clang::CXXDefaultInitExpr>(e))
      return unsent(flow, init->getExpr(), depth + 1);
    if (const auto *init = llvm::dyn_cast<clang::CXXDefaultArgExpr>(e))
      return unsent(flow, init->getExpr(), depth + 1);
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e);
        cast != nullptr && cast->getCastKind() != clang::CK_LValueToRValue &&
        !cast->getSubExpr()->getType()->isPointerType())
      return unsent(flow, cast->getSubExpr(), depth + 1);
    const clang::QualType type = e->getType().getNonReferenceType();
    if (CxxKinds::anyLambda(type)) {
      if (const clang::VarDecl *variable = movedName(e);
          variable != nullptr && ownLocal(*variable)) {
        if (llvm::is_contained(flow.sent, variable->getCanonicalDecl())) {
          kinds.reliesOnSent(*variable->getCanonicalDecl());
          return std::nullopt;
        }
        if (const clang::LambdaExpr *closure = lambdaOf(e))
          return Unsent{.given = shown, .closure = closure};
      }
      if (sentCaptures(*type->getAsCXXRecordDecl()))
        return std::nullopt;
      return unknown;
    }
    if (kinds.sendable(type) || type->isFunctionType() ||
        type->isFunctionPointerType() || type->isMemberPointerType() ||
        type->isNullPtrType())
      return std::nullopt;
    // A borrow of what hides it (a range to copy from).
    if (type->isPointerType() || kinds.view(type)) {
      llvm::SmallVector<clang::QualType, 4> named;
      if (type->isPointerType())
        named.push_back(type->getPointeeType());
      if ((type->isPointerType() || kinds.pointsTo(type, named)) &&
          llvm::none_of(named,
                        [&](clang::QualType of) { return kinds.hides(of); }))
        return std::nullopt;
      if (sentPlaces(flow, type->isPointerType() ? pointee(flow, e)
                                                 : points(flow, e)))
        return std::nullopt;
      return unknown;
    }
    if (const auto *conditional =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(e)) {
      if (std::optional<Unsent> found =
              unsent(flow, conditional->getTrueExpr(), depth + 1))
        return found;
      return unsent(flow, conditional->getFalseExpr(), depth + 1);
    }
    const bool hidden = kinds.hides(type);
    if (const auto *construct = llvm::dyn_cast<clang::CXXConstructExpr>(e)) {
      const auto passed =
          llvm::make_range(construct->arg_begin(), construct->arg_end());
      // (A copy: what is copied, shown as it is written.)
      if (construct->getConstructor()->isCopyOrMoveConstructor() &&
          construct->getNumArgs() != 0) {
        std::optional<Unsent> found =
            unsent(flow, construct->getArg(0), depth + 1);
        return found;
      }
      if (std::optional<Unsent> found = each(passed))
        return found;
      if (!hidden)
        return Unsent{.given = shown, .typed = true};
      return madeUnsent(flow, *construct->getConstructor())
                 ? std::optional<Unsent>(unknown)
                 : std::nullopt;
    }
    if (const auto *plain = llvm::dyn_cast<clang::CallExpr>(e)) {
      if (passesThrough(*plain)) {
        std::optional<Unsent> found = unsent(flow, plain->getArg(0), depth + 1);
        if (found.has_value() && found->closure == nullptr)
          found->given = shown;
        return found;
      }
      // What the standard library returns is of what it is given.
      const clang::FunctionDecl *callee = plain->getDirectCallee();
      const auto *method = llvm::dyn_cast_or_null<clang::CXXMethodDecl>(callee);
      if (hidden && callee != nullptr && isStandard(*callee) &&
          (method == nullptr ||
           method->getOverloadedOperator() != clang::OO_Call)) {
        if (const auto *member =
                llvm::dyn_cast<clang::CXXMemberCallExpr>(plain))
          if (const clang::Expr *object = member->getImplicitObjectArgument())
            if (std::optional<Unsent> found = unsent(flow, object, depth + 1))
              return found;
        return each(plain->arguments());
      }
    }
    if (!hidden)
      return Unsent{.given = shown, .typed = true};
    // A captured parameter of the function around the lambda.
    if (const clang::VarDecl *variable = movedName(e);
        variable != nullptr && !ownLocal(*variable) &&
        sends(llvm::dyn_cast<clang::ParmVarDecl>(variable)))
      return std::nullopt;
    if (e->isGLValue() && sentPlaces(flow, object(flow, e)))
      return std::nullopt;
    if (const clang::LambdaExpr *closure = lambdaOf(e);
        closure != nullptr && !sentClosure(flow, *closure, depth + 1))
      return Unsent{.given = shown, .closure = closure};
    return unknown;
  }

  /// Every object `value` names is a local that holds only what may be sent,
  /// or is guarded by a lock.
  [[nodiscard]] bool sentPlaces(const Flow &flow, const Value &value) {
    return !value.reference && !value.loans.empty() &&
           llvm::all_of(value.loans, [&](const Loan &loan) {
             const clang::VarDecl *variable = loan.root.variable();
             if (hiddenMember(loan))
               return true;
             if (variable == nullptr || loan.root.beyond ||
                 !llvm::is_contained(flow.sent, variable->getCanonicalDecl()))
               return false;
             kinds.reliesOnSent(*variable->getCanonicalDecl());
             return true;
           });
  }

  /// A loan of a member a lock guards whose type hides what it holds, or of
  /// a lambda's parameter that may name one.
  [[nodiscard]] bool hiddenMember(const Loan &loan) {
    if (loan.root.field != nullptr) {
      const LockedClass *info = lockedMember(*loan.root.field);
      if (info != nullptr && info->locked.contains(loan.root.field) &&
          kinds.hides(loan.root.field->getType()))
        return true;
    }
    const auto *parameter =
        llvm::dyn_cast_or_null<clang::ParmVarDecl>(loan.root.variable());
    const auto *method =
        parameter == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::CXXMethodDecl>(parameter->getDeclContext());
    return method != nullptr && parameter->getType()->isReferenceType() &&
           kinds.givenHidden.contains(
               method->getParent()->getCanonicalDecl()) &&
           kinds.hides(parameter->getType());
  }

  /// The captures of a lambda may each be handed to another thread, and are
  /// copies. (`depth`: a callable may capture itself, `f = [f] { … }`.)
  [[nodiscard]] bool sentClosure(const Flow &flow,
                                 const clang::LambdaExpr &closure,
                                 unsigned depth = 0) {
    const auto *init = closure.capture_init_begin();
    return llvm::all_of(closure.captures(),
                        [&](const clang::LambdaCapture &capture) {
                          return sentCapture(flow, capture, *init++, depth);
                        });
  }
  [[nodiscard]] bool sentCapture(const Flow &flow,
                                 const clang::LambdaCapture &capture,
                                 const clang::Expr *init, unsigned depth) {
    if (capture.capturesThis() || capture.getCaptureKind() == clang::LCK_ByRef)
      return false;
    if (!capture.capturesVariable() || init == nullptr)
      return true;
    // (`[s]` of a reference copies what it names.)
    const clang::QualType type =
        capture.getCapturedVar()->getType().getNonReferenceType();
    if (type->isPointerType() || kinds.view(type))
      return false;
    return kinds.sendable(type) ||
           ((kinds.hides(type) || CxxKinds::anyLambda(type)) &&
            !unsent(flow, init, depth).has_value());
  }
  /// The same of a lambda known only by its type (a template's callable).
  [[nodiscard]] bool sentCaptures(const clang::CXXRecordDecl &closure) {
    return llvm::all_of(closure.fields(), [&](const clang::FieldDecl *field) {
      const clang::QualType type = field->getType();
      if (type->isReferenceType() || type->isPointerType() || kinds.view(type))
        return false;
      if (CxxKinds::anyLambda(type))
        return sentCaptures(*type->getAsCXXRecordDecl());
      return kinds.sendable(type);
    });
  }

  /// A constructor of the program gives a member that hides what it holds
  /// something other than its parameters, which its call is checked for.
  [[nodiscard]] bool madeUnsent(const Flow &flow,
                                const clang::CXXConstructorDecl &constructor) {
    const clang::FunctionDecl *defined = nullptr;
    if (isLibrary(constructor) || constructor.isImplicit() ||
        !constructor.hasBody(defined))
      return false;
    Flow given = flow;
    for (const clang::ParmVarDecl *parameter : defined->parameters())
      given.sent.push_back(parameter->getCanonicalDecl());
    return llvm::any_of(
        llvm::cast<clang::CXXConstructorDecl>(defined)->inits(),
        [&](const clang::CXXCtorInitializer *initializer) {
          const clang::FieldDecl *field = initializer->getMember();
          if (field == nullptr || !kinds.hides(field->getType()) ||
              initializer->getInit() == nullptr)
            return false;
          const clang::VarDecl *named = movedName(initializer->getInit());
          return (named == nullptr ||
                  !llvm::is_contained(given.sent, named->getCanonicalDecl())) &&
                 unsent(given, initializer->getInit(), 1).has_value();
        });
  }

  /// §8 at a call that may store what it is given in what other threads
  /// take it from, or in a local that held only what may be sent.
  void storedHidden(Flow &flow, const Call &call,
                    const clang::Expr &expression) {
    Value into;
    const clang::Expr *member = nullptr;
    llvm::SmallPtrSet<const clang::Expr *, 4> changed;
    const auto add = [&](const clang::Expr *target) {
      const clang::QualType type = target->getType().getNonReferenceType();
      const bool borrow = type->isPointerType() || kinds.view(type);
      if (borrow && readOnlyView(type))
        return;
      Value value;
      if (type->isPointerType())
        value = pointee(flow, target);
      else
        value = borrow ? points(flow, target) : object(flow, target);
      const bool guarded = (borrow || kinds.hides(type)) &&
                           llvm::any_of(value.loans, [&](const Loan &loan) {
                             return hiddenMember(loan);
                           });
      if (!guarded && llvm::none_of(value.loans, [&](const Loan &loan) {
            const clang::VarDecl *variable = loan.root.variable();
            return variable != nullptr && !loan.root.beyond &&
                   llvm::is_contained(flow.sent, variable->getCanonicalDecl());
          }))
        return;
      if (guarded && member == nullptr)
        member = target;
      changed.insert(target);
      into.add(value);
    };
    const bool runs = call.method != nullptr &&
                      call.method->getOverloadedOperator() == clang::OO_Call &&
                      call.functionObject == nullptr;
    const bool constructs = llvm::isa<clang::CXXConstructExpr>(expression);
    if (call.object != nullptr && call.method != nullptr && !constructs &&
        !runs && !call.method->isConst())
      add(call.object);
    for (const Call::Argument &argument : call.arguments)
      if (const clang::QualType type = argument.expression->getType();
          (changes(argument.parameter) || type->isPointerType() ||
           kinds.view(type)) &&
          !movedFrom(argument.expression).has_value() && !constructs)
        add(argument.expression);
    if (changed.empty())
      return;
    std::optional<Unsent> why;
    // A callable that is given it may store what it captured.
    if (runs && call.object != nullptr) {
      if (const clang::LambdaExpr *written = lambdaOf(call.object))
        kinds.givenHidden.insert(written->getLambdaClass()->getCanonicalDecl());
      else if (why = unsent(flow, call.object); why.has_value())
        why->called = true;
    }
    for (const Call::Argument &argument : call.arguments) {
      if (why.has_value())
        break;
      if (changed.contains(argument.expression))
        continue;
      if (CxxKinds::anyLambda(argument.expression->getType()) &&
          takesHidden(call, argument)) {
        if (const clang::LambdaExpr *written = lambdaOf(argument.expression))
          kinds.givenHidden.insert(
              written->getLambdaClass()->getCanonicalDecl());
        else
          why = unsent(flow, argument.expression);
        continue;
      }
      why = unsent(flow, argument.expression);
    }
    if (!why.has_value())
      return;
    if (member != nullptr)
      unsentValue(flow, *why, spell(member, ast));
    for (const Loan &loan : into.loans)
      if (const clang::VarDecl *variable = loan.root.variable())
        llvm::erase(flow.sent, variable->getCanonicalDecl());
  }

  /// A lambda passed to be called with the elements (a predicate), and not
  /// to be stored as one: it can take one.
  [[nodiscard]] bool takesHidden(const Call &call,
                                 const Call::Argument &argument) {
    if (call.method != nullptr && call.functionObject == nullptr &&
        (call.method->isOverloadedOperator() ||
         listed(*call.method, objectType(call), "makes")))
      return false;
    const auto takes = [&](const clang::FunctionDecl &called) {
      return llvm::any_of(
          called.parameters(), [&](const clang::ParmVarDecl *parameter) {
            const clang::QualType type = parameter->getType();
            return type->isDependentType() || type->isUndeducedAutoType() ||
                   kinds.hides(type) ||
                   (type->isPointerType() &&
                    kinds.hides(type->getPointeeType()));
          });
    };
    const clang::CXXRecordDecl *closure =
        argument.expression->getType()->getAsCXXRecordDecl();
    if (const clang::CXXMethodDecl *called = closure->getLambdaCallOperator())
      return takes(*called);
    return false;
  }

  /// Reports `why`: for a WEAVEC_SENDS parameter, or for what is stored in
  /// `member`, when it is not empty.
  void unsentValue(Flow &flow, const Unsent &why, const std::string &member) {
    if (why.closure != nullptr) {
      sendsClosure(flow, *why.closure, member);
      return;
    }
    const clang::Expr *given = why.given;
    if (member.empty()) {
      error(given->getExprLoc(), rule::ThreadSend,
            spell(given, ast) +
                " is handed to a WEAVEC_SENDS parameter, and what it "
                "captured is not in its type",
            given->getExprLoc(),
            "pass a lambda written there that captures by value, or the "
            "function's own WEAVEC_SENDS parameter");
      return;
    }
    if (why.called) {
      error(given->getExprLoc(), rule::ThreadSend,
            spell(given, ast) + " is called with " + member +
                ", where it may store a callable that another thread runs, "
                "and what it captured is not in its type",
            given->getExprLoc(),
            "give it a 'const' reference or a copy, or store in a member "
            "function that takes the callable as a WEAVEC_SENDS parameter");
      return;
    }
    if (why.typed) {
      const clang::QualType type = given->getType();
      error(given->getExprLoc(), rule::ThreadSend,
            spell(given, ast) + " is stored in " + member +
                ", which another thread may use, and " +
                typeName(subject(type)) +
                " can be changed by two threads at once",
            given->getExprLoc(), this->why(type, false));
      return;
    }
    sendsFix(given, given->getExprLoc());
    error(given->getExprLoc(), rule::ThreadSend,
          spell(given, ast) + " is stored in " + member +
              ", which another thread may run, and what it captured is "
              "not in its type",
          given->getExprLoc(),
          "take the callable as a WEAVEC_SENDS parameter "
          "('std::function<void()> WEAVEC_SENDS task'), so that callers "
          "give one that captures by value");
  }

  /// RFC 0046, amendment 34: `given` is the function's own parameter, taken
  /// by value, that is stored: the fix says that callers send what they give.
  void sendsFix(const clang::Expr *given, clang::SourceLocation at) {
    given = strip(given);
    if (const auto *moves = llvm::dyn_cast_or_null<clang::CallExpr>(given);
        moves != nullptr && moves->isCallToStdMove())
      given = strip(moves->getArg(0));
    const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(given);
    const auto *parameter =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::ParmVarDecl>(named->getDecl());
    if (parameter == nullptr || !ownLocal(*parameter) ||
        parameter->getDeclContext() != &function ||
        parameter->getName().empty() || parameter->getType()->isReferenceType())
      return;
    const clang::FunctionDecl *declared =
        function.getTemplateInstantiationPattern();
    if (declared == nullptr)
      declared = &function;
    const clang::SourceManager &sources = ast.getSourceManager();
    Want wanted;
    for (const clang::FunctionDecl *each : declared->redecls()) {
      const clang::ParmVarDecl *own =
          each->getParamDecl(parameter->getFunctionScopeIndex());
      if (own->getTypeSourceInfo() == nullptr)
        return;
      const clang::SourceLocation end = clang::Lexer::getLocForEndOfToken(
          own->getTypeSourceInfo()->getTypeLoc().getEndLoc(), 0, sources,
          ast.getLangOpts());
      if (end.isInvalid() || end.isMacroID())
        return;
      wanted.insertions.emplace_back(end, " WEAVEC_SENDS");
    }
    wanted.kind = Want::Kind::Write;
    wanted.declaration =
        declared->getParamDecl(parameter->getFunctionScopeIndex());
    wanted.level = "certain";
    wanted.aspect = "sends";
    wanted.fact = "WEAVEC_SENDS";
    wanted.macros = true;
    wanted.description =
        shownType(llvm::cast<clang::ParmVarDecl>(wanted.declaration)->getType(),
                  ast) +
        " WEAVEC_SENDS " + parameter->getNameAsString();
    kinds.want(at, std::move(wanted));
  }

  /// What to capture in place of a borrow of `type`; or, of a shared object
  /// with a member that is a reference, which member that is.
  [[nodiscard]] std::string borrowNote(clang::QualType type) {
    const clang::CXXRecordDecl *record = subject(type)->getAsCXXRecordDecl();
    if (record != nullptr && record->hasDefinition() && !isLibrary(*record))
      for (const clang::FieldDecl *field : record->getDefinition()->fields())
        if (const clang::QualType member = field->getType();
            member->isReferenceType()) {
          const std::string name = field->getNameAsString();
          return (llvm::Twine("'") + name + "' of '" +
                  record->getNameAsString() +
                  "' is a reference, so that a callable with one borrows what "
                  "it names; keep a '" +
                  shownType(member->getPointeeType(), ast) + " *const " + name +
                  "', or a 'std::shared_ptr'")
              .str();
        }
    return "capture what owns its data, or a 'std::shared_ptr'";
  }

  /// §8: the captures of a lambda given to a WEAVEC_SENDS parameter, or
  /// stored in `member`, are copies of sendable type.
  void sendsClosure(Flow &flow, const clang::LambdaExpr &written,
                    const std::string &member) {
    const clang::LambdaExpr *closure = &written;
    const std::string where = member.empty()
                                  ? "handed to a WEAVEC_SENDS parameter"
                                  : "stored in " + member;
    const auto *init = closure->capture_init_begin();
    for (const clang::LambdaCapture &capture : closure->captures()) {
      const clang::Expr *expression = *init++;
      const clang::SourceLocation at = capture.getLocation().isValid()
                                           ? capture.getLocation()
                                           : closure->getBeginLoc();
      if (capture.capturesThis() ||
          capture.getCaptureKind() == clang::LCK_ByRef) {
        error(
            at, rule::ThreadSend,
            std::string(
                capture.capturesThis()
                    ? "'this'"
                    : "'" + capture.getCapturedVar()->getNameAsString() + "'") +
                " is captured by reference by a callable " + where +
                ", which may run it on another thread after this function "
                "returns",
            at,
            "capture by value what the callable needs ('[name]', '[p = "
            "std::move(p)]'), or a 'std::shared_ptr' to an object that is "
            "safe to share");
        return;
      }
      if (!capture.capturesVariable() || expression == nullptr)
        continue;
      const clang::QualType type =
          capture.getCapturedVar()->getType().getNonReferenceType();
      if (!sentCapture(flow, capture, expression, 0)) {
        crossCopy(flow, expression, type, at,
                  "'" + capture.getCapturedVar()->getNameAsString() + "'",
                  Start{});
        if (type->isPointerType() || kinds.view(type))
          error(at, rule::ThreadSend,
                "'" + capture.getCapturedVar()->getNameAsString() +
                    "' is a borrow, copied into a callable " + where,
                at, borrowNote(type));
        return;
      }
    }
  }

  /// RFC 0046: a guard that ends releases its lock; a thread object that
  /// ends joins its thread, which is a use of what it borrowed (Z5).
  void ended(Flow &flow, const clang::VarDecl &variable,
             clang::SourceLocation at) {
    if (CxxKinds::guardClass(variable.getType()))
      unlock(flow, &variable, at, /*ends=*/true);
    if (!kinds.holdsThread(variable.getType()))
      return;
    if (const auto found = flow.borrows.find(&variable);
        found != flow.borrows.end() &&
        found->second.end.why == End::Why::Destroyed &&
        !found->second.loans.empty() && emit &&
        reported.emplace(&variable, found->second.end.at.getRawEncoding())
            .second)
      report(at, rule::StaleBorrow,
             "the thread '" + variable.getNameAsString() +
                 "' is still running when " + nameOf(found->second.end.root) +
                 ", which it uses, ends",
             found->second.end.at,
             nameOf(found->second.end.root) +
                 " ends here; declare it before the thread object, or join "
                 "the thread first");
    llvm::erase_if(flow.lends,
                   [&](const auto &entry) { return entry.first == &variable; });
  }

  /// §5: the container of thread objects a range-for joins element by
  /// element, when its body does nothing but that (perhaps under a test of
  /// the element's own `const` member function, `joinable()`).
  [[nodiscard]] const clang::VarDecl *
  joinsEach(const clang::CXXForRangeStmt &loop) {
    const clang::VarDecl *element = loop.getLoopVariable();
    const auto single = [](const clang::Stmt *statement) {
      while (const auto *block =
                 llvm::dyn_cast_or_null<clang::CompoundStmt>(statement)) {
        if (block->size() != 1)
          return static_cast<const clang::Stmt *>(nullptr);
        statement = block->body_front();
      }
      return statement;
    };
    const auto onElement = [&](const clang::Expr *object) {
      const auto *named =
          llvm::dyn_cast<clang::DeclRefExpr>(object->IgnoreParenImpCasts());
      return named != nullptr && named->getDecl() == element;
    };
    const clang::Stmt *step = single(loop.getBody());
    if (const auto *test = llvm::dyn_cast_or_null<clang::IfStmt>(step)) {
      const auto *condition = llvm::dyn_cast_or_null<clang::CXXMemberCallExpr>(
          test->getCond()->IgnoreParenImpCasts());
      if (test->getElse() != nullptr || test->hasInitStorage() ||
          condition == nullptr || condition->getMethodDecl() == nullptr ||
          !condition->getMethodDecl()->isConst() ||
          !onElement(condition->getImplicitObjectArgument()))
        return nullptr;
      step = single(test->getThen());
    }
    const auto *expression = llvm::dyn_cast_or_null<clang::Expr>(step);
    const auto *join = llvm::dyn_cast_or_null<clang::CXXMemberCallExpr>(
        expression == nullptr ? nullptr : strip(expression));
    if (join == nullptr || join->getMethodDecl() == nullptr ||
        !onElement(join->getImplicitObjectArgument()) ||
        !listed(*join->getMethodDecl(),
                join->getImplicitObjectArgument()->getType(), "joins"))
      return nullptr;
    const auto *range = llvm::dyn_cast<clang::DeclRefExpr>(
        loop.getRangeInit()->IgnoreParenImpCasts());
    const clang::VarDecl *holder =
        range == nullptr ? nullptr : variableOf(*range);
    return holder != nullptr && ownLocal(*holder) &&
                   kinds.holdsThread(holder->getType())
               ? holder->getCanonicalDecl()
               : nullptr;
  }

  /// What `changed.others` says of `*this`.
  [[nodiscard]] Value othersOf(const Changes &changed) {
    Value objects;
    const clang::CXXRecordDecl *self = thisClass();
    if (!changed.others || self == nullptr)
      return objects;
    objects.add(
        {.root = {.kind = RootKind::This, .except = &kinds.ownCallables(*self)},
         .depth = 0});
    return reachedByOwn(std::move(objects));
  }

  /// RFC 0052 §5.1: the objects of the enclosing function a lambda's body
  /// may change: a variable it captured, what a captured reference names,
  /// what a captured view points to, and `*this` when it captures `this`.
  [[nodiscard]] Value lambdaObjects(const Flow &flow,
                                    const clang::LambdaExpr &lambda) {
    Changes changed;
    lambdaChanges(lambda, changed);
    Value objects;
    for (const clang::VarDecl *variable : changed.variables) {
      const clang::QualType type = variable->getType();
      // A capture by copy is the lambda's own: what it changes of the
      // enclosing function is what the copy points to; through a shared
      // pointer, what other holders already change (RFC 0044 §8).
      const auto *capture = llvm::find_if(
          lambda.captures(), [&](const clang::LambdaCapture &each) {
            return each.capturesVariable() &&
                   each.getCapturedVar()->getCanonicalDecl() == variable;
          });
      if (capture != lambda.capture_end() &&
          capture->getCaptureKind() == clang::LCK_ByCopy) {
        if (kinds.tracked(type) &&
            !CxxKinds::shared(type->getAsCXXRecordDecl()))
          objects.add(borrowOf(flow, *variable));
        continue;
      }
      if (const auto &parts = changed.through[variable];
          !parts.contains(nullptr)) {
        for (const clang::FieldDecl *part : parts)
          objects.add(partOf(*variable, part));
        continue;
      }
      if (type->isReferenceType()) {
        objects.add(borrowOf(flow, *variable));
        continue;
      }
      objects.add(at(*variable));
      if (kinds.tracked(type))
        objects.add(borrowOf(flow, *variable));
    }
    objects.through.clear();
    // `*this`'s members the body changes, or all of it; and what a view
    // member of it points to.
    if (changed.self) {
      objects.add({.root = {.kind = RootKind::This}, .depth = 0});
      objects.add(
          {.root = {.kind = RootKind::This, .beyond = true}, .depth = 0});
    }
    objects.add(othersOf(changed));
    for (const clang::FieldDecl *member : changed.members) {
      objects.add(
          {.root = {.kind = RootKind::This, .field = member}, .depth = 0});
      objects.add(
          {.root = {.kind = RootKind::This, .field = member, .beyond = true},
           .depth = 0});
    }
    return objects;
  }

  /// What a value the standard library makes from a lambda
  /// (`std::views::filter(lambda)`) reaches: what the lambda does, and where
  /// the other arguments point.
  [[nodiscard]] std::optional<Value> reachOfMade(const Flow &flow,
                                                 const clang::Expr *made) {
    made = strip(made);
    while (const auto *temporary =
               llvm::dyn_cast_or_null<clang::MaterializeTemporaryExpr>(made))
      made = strip(temporary->getSubExpr());
    if (made == nullptr || !llvm::isa<clang::CallExpr>(made) ||
        !made->isPRValue())
      return std::nullopt;
    const Call call = describe(*made);
    if (call.callee == nullptr || !isStandard(*call.callee) ||
        (call.object != nullptr && kinds.tracked(objectType(call))) ||
        llvm::none_of(call.arguments, [&](const Call::Argument &argument) {
          return lambdaOf(argument.expression) != nullptr;
        }))
      return std::nullopt;
    Value reach;
    for (const Call::Argument &argument : call.arguments) {
      const clang::Expr *given = argument.expression;
      if (const clang::LambdaExpr *lambda = lambdaOf(given)) {
        for (const Reach &each : lambdaReach(flow, *lambda))
          reach.add(each.objects);
        continue;
      }
      if (given->isGLValue())
        reach.add(object(flow, given));
      if (given->getType()->isPointerType() || kinds.tracked(given->getType()))
        reach.add(points(flow, given));
    }
    return reach;
  }

  /// RFC 0053 §1 (D1): what a call of a callable reaches: where its loans
  /// point. For a lambda the function wrote, only the captures its body
  /// does not provably only read (the narrowing): a capture of `this`
  /// reaches the members the body changes (RFC 0052 amendment 4); a view
  /// or a callable captured reaches where it points. A callable the loans
  /// reach (a lambda behind a pointer another captured) reaches what its
  /// own loans do.
  /// `moved` is given what it does no more to than add to maps (amendment
  /// 94).
  [[nodiscard]] Value reachOf(const Flow &flow, const clang::Expr *callable,
                              Value *moved = nullptr) {
    Value reach;
    Value alone;
    if (const auto lambdas = lambdasOf(callable); !lambdas.empty())
      for (const clang::LambdaExpr *lambda : lambdas) {
        for (const Reach &each : lambdaReach(flow, *lambda)) {
          if (each.moves && moved != nullptr)
            moved->add(each.objects);
          else
            (each.itself || each.moves ? alone : reach).add(each.objects);
        }
        if (movedOn(*lambda, *callable))
          reach.add(points(flow, callable));
      }
    else if (std::optional<Value> made = reachOfMade(flow, callable))
      reach = std::move(*made);
    else
      reach = callable->getType()->isPointerType()
                  ? viewOf(flow, pointee(flow, callable))
                  : points(flow, callable);
    alone.through.clear();
    reach.through.clear();
    alone.add(deepen(flow, reachedByOwn(std::move(reach))));
    return alone;
  }

  /// RFC 0053 §1, §5: what a call that reaches `value` reaches through the
  /// views and callables it names: a local view or callable it points at
  /// or into (a lambda behind a pointer another one captured; a holder of
  /// an `M &` whose `M` holds a `V &`) points where its own loans do, and
  /// so on. Not through a view of `const` (a list of `std::string_view`),
  /// which changes nothing it names.
  [[nodiscard]] Value deepen(const Flow &flow, Value value) {
    llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
    for (std::size_t at = 0; at < value.loans.size(); ++at) {
      const clang::VarDecl *variable = value.loans[at].root.variable();
      if (variable == nullptr || value.loans[at].root.beyond ||
          typeOf(*variable)->isReferenceType() ||
          typeOf(*variable)->isPointerType() || !seen.insert(variable).second)
        continue;
      const auto found = flow.borrows.find(variable);
      if (found == flow.borrows.end() || onlyReads(typeOf(*variable)) ||
          (byName && keepsPointers(typeOf(*variable))))
        continue;
      const Loans inner = found->second.loans;
      for (Loan loan : inner) {
        if (loan.via == nullptr)
          loan.via = variable;
        value.add(loan);
      }
    }
    return value;
  }

  /// `value`, what the object that `named` names borrows, as what is borrowed
  /// through it.
  [[nodiscard]] static Value via(Value value, const clang::Expr *named) {
    const auto *reference =
        llvm::dyn_cast<clang::DeclRefExpr>(named->IgnoreParenImpCasts());
    const auto *local = reference == nullptr ? nullptr : variableOf(*reference);
    if (local != nullptr && !local->getType()->isReferenceType() &&
        !local->getType()->isPointerType())
      for (Loan &loan : value.loans)
        if (loan.via == nullptr)
          loan.via = local->getCanonicalDecl();
    return value;
  }

  /// A view that writes nothing it names, and calls nothing.
  [[nodiscard]] bool onlyReads(clang::QualType type) {
    return kinds.tracked(type) && !kinds.writesThrough(type) &&
           !CxxKinds::anyCallable(type) && !kinds.mutableOwners(type) &&
           !holdsCallable(type);
  }

  /// What a call of a callable may change: what its loans reach, unless it
  /// holds views of `const` only (`std::bind(f, std::cref(v))`).
  [[nodiscard]] Value changedBy(const Flow &flow, const clang::Expr *callable,
                                Value *moved = nullptr) {
    clang::QualType type = callable->getType().getNonReferenceType();
    if (type->isPointerType())
      type = type->getPointeeType();
    if (lambdaOf(callable) == nullptr && kinds.readsOnly(type))
      return {};
    return reachOf(flow, callable, moved);
  }

  /// RFC 0053 amendment 41: whether a class with a call operator that holds no
  /// borrow and no callable is passed by value or as `const`. Its call may
  /// change no more than the copy, or nothing: `a * a`, for a matrix whose
  /// elements are `a(i, j)`.
  [[nodiscard]] bool changesOnlyItself(const Call::Argument &argument) {
    if (argument.parameter == nullptr ||
        lambdaOf(argument.expression) != nullptr)
      return false;
    const clang::QualType taken = argument.parameter->getType();
    const clang::QualType type = taken.getNonReferenceType();
    return type->isRecordType() &&
           (!taken->isReferenceType() || type.isConstQualified()) &&
           !kinds.tracked(type) && !kinds.mutableOwners(type) &&
           !kinds.erased(type) && !holdsCallable(type);
  }

  /// What a call of a lambda reaches through one of its captures, and what
  /// the capture itself holds.
  struct Reach {
    Value objects;
    Value held;
    /// It changes the captured object alone, not what the object points to.
    bool itself = false;
    /// It only adds to maps in it, which ends the iterators into it
    /// (amendment 94).
    bool moves = false;
  };

  /// (A `std::reference_wrapper` has a call operator for every type; one of
  /// the library that erases a callable has a call operator that runs it.)
  [[nodiscard]] static bool standardClass(clang::QualType type) {
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    return record != nullptr && isStandard(*record);
  }

  [[nodiscard]] static clang::QualType
  objectOfCall(const clang::CXXMemberCallExpr &invoked) {
    return invoked.getImplicitObjectArgument()
        ->IgnoreParenImpCasts()
        ->getType();
  }

  /// RFC 0052, amendment 22: the lambda's body uses the container it captured
  /// by reference only by calls of the library that change the container (or
  /// count its elements), not what its elements point to:
  /// `picked.push_back(e)`.
  [[nodiscard]] bool storesOnly(const clang::LambdaExpr &lambda,
                                const clang::ValueDecl &variable) {
    const auto *local = llvm::dyn_cast<clang::VarDecl>(&variable);
    const clang::CXXRecordDecl *record =
        variable.getType().getNonReferenceType()->getAsCXXRecordDecl();
    // (Or such a container that is a member of a class followed for its
    // polymorphic objects, or a call that leaves those alone: RFC 0053,
    // amendment 57.)
    const bool parts = CxxKinds::polymorphicParent(record) &&
                       onlyPolymorphic(variable.getType());
    if (local == nullptr || record == nullptr ||
        (!isStandard(*record) && !parts))
      return false;
    return llvm::all_of(bodiesOf(lambda), [&](const clang::Stmt *run) {
      return everyUse(run, *local, [&](const clang::DeclRefExpr &use) {
        const auto *of = llvm::dyn_cast_or_null<clang::MemberExpr>(
            parents.getParentIgnoreParens(&use));
        while (parts && of != nullptr && !of->isArrow() &&
               llvm::isa<clang::FieldDecl>(of->getMemberDecl()) &&
               !of->getType()->isArithmeticType())
          of = llvm::dyn_cast_or_null<clang::MemberExpr>(
              parents.getParentIgnoreParens(of));
        // (A number in it.)
        if (parts && of != nullptr && of->getType()->isArithmeticType())
          return true;
        const auto *invoked = llvm::dyn_cast_or_null<clang::CXXMemberCallExpr>(
            of == nullptr ? nullptr : parents.getParentIgnoreParens(of));
        if (parts && invoked != nullptr &&
            !standardClass(objectOfCall(*invoked)) &&
            !leavesHeld(describe(*invoked)))
          return false;
        return invoked != nullptr &&
               (invoked->getType()->isVoidType() ||
                invoked->getType()->isArithmeticType()) &&
               llvm::none_of(invoked->arguments(),
                             [](const clang::Expr *given) {
                               return CxxKinds::anyCallable(given->getType()) &&
                                      !standardClass(given->getType());
                             });
      });
    });
  }

  /// One entry for each capture its body does not only read. A write of a
  /// number changes no owner, and so ends no borrow. A lambda of the function
  /// that is captured reaches what its own captures do.
  [[nodiscard]] llvm::SmallVector<Reach, 4>
  lambdaReach(const Flow &flow, const clang::LambdaExpr &lambda) {
    llvm::SmallVector<const clang::LambdaExpr *, 4> within;
    return lambdaReach(flow, lambda, within);
  }
  [[nodiscard]] llvm::SmallVector<Reach, 4>
  lambdaReach(const Flow &flow, const clang::LambdaExpr &lambda,
              llvm::SmallVectorImpl<const clang::LambdaExpr *> &within,
              unsigned depth = 0) {
    llvm::SmallVector<Reach, 4> reaches;
    // (One that calls itself: what its captures were given is not the flow's
    // to say in its own body.)
    if (&lambda == writtenAs) {
      const Value objects = lambdaObjects(flow, lambda);
      reaches.push_back({.objects = objects, .held = objects});
      return reaches;
    }
    const auto *init = lambda.capture_init_begin();
    for (const clang::LambdaCapture &capture : lambda.captures()) {
      const clang::Expr *given = *init++;
      Value objects;
      if (capture.capturesThis()) {
        if (capture.getCaptureKind() == clang::LCK_This) {
          Changes changed;
          lambdaChanges(lambda, changed);
          if (changed.self) {
            objects.add({.root = {.kind = RootKind::This}, .depth = 0});
            objects.add(
                {.root = {.kind = RootKind::This, .beyond = true}, .depth = 0});
          }
          objects.add(othersOf(changed));
          for (const clang::FieldDecl *member : changed.members) {
            objects.add({.root = {.kind = RootKind::This, .field = member},
                         .depth = 0});
            objects.add({.root = {.kind = RootKind::This,
                                  .field = member,
                                  .beyond = true},
                         .depth = 0});
          }
          reaches.push_back({.objects = objects, .held = objects});
        }
        continue;
      }
      if (!capture.capturesVariable() || given == nullptr)
        continue;
      const clang::ValueDecl *variable = capture.getCapturedVar();
      const bool tracked = kinds.tracked(variable->getType());
      const bool byReference = capture.getCaptureKind() == clang::LCK_ByRef;
      Value kept;
      if (byReference)
        kept.add(object(flow, given));
      if (tracked)
        kept.add(points(flow, given));
      llvm::SmallVector<const clang::LambdaExpr *, 4> inner;
      if (CxxKinds::anyLambda(variable->getType()) ||
          erasesOne(variable->getType()))
        inner = lambdasOf(given);
      if (!inner.empty() && depth < 8) {
        for (const clang::LambdaExpr *each : inner) {
          // (`std::function<void(int)> walk = [&](int n) { walk(n - 1); };`)
          if (each == &lambda || llvm::is_contained(within, each))
            continue;
          within.push_back(&lambda);
          for (Reach &reach : lambdaReach(flow, *each, within, depth + 1))
            reaches.push_back(
                {.objects = std::move(reach.objects), .held = kept});
          within.pop_back();
          if (byReference && !each->getCallOperator()->isConst())
            reaches.push_back({.objects = object(flow, given), .held = kept});
        }
        continue;
      }
      // A view's `const` is shallow: only a view of `const` is read.
      const clang::QualType held = variable->getType().getNonReferenceType();
      const bool writes = kinds.writesThrough(held);
      const bool view = kinds.tracked(held) && writes;
      addsToMaps = false;
      // Amendment 94: an object that is followed for the polymorphic ones it
      // owns, and is only read, lets go of what those were made from at most.
      if (view && onlyPolymorphic(held) && !held->isPointerType() &&
          !kinds.mutableOwners(held) &&
          lambdaReads(lambda, *variable, 0, /*numbers=*/true)) {
        objects = known(flow, given);
        objects.through.clear();
        if (!objects.loans.empty())
          reaches.push_back({.objects = std::move(objects), .held = kept});
        if (addsToMaps)
          reaches.push_back(
              {.objects = object(flow, given), .held = kept, .moves = true});
        continue;
      }
      // Amendment 107: a struct of references that it changes something
      // through.
      if (const auto *named = llvm::dyn_cast<clang::VarDecl>(variable);
          view && byReference && named != nullptr &&
          llvm::isa<clang::ParmVarDecl>(named)) {
        Changes changed;
        lambdaChanges(lambda, changed);
        const auto found = changed.through.find(named->getCanonicalDecl());
        if (found != changed.through.end() &&
            !found->second.contains(nullptr)) {
          for (const clang::FieldDecl *part : found->second)
            objects.add(partOf(*named, part));
          reaches.push_back({.objects = std::move(objects), .held = kept});
          continue;
        }
      }
      addsToMaps = false;
      // Amendment 106: (the objects behind a view of `const` too).
      if (Value behind = namedObjects(flow, given);
          !behind.loans.empty() && namesObjects(lambda, *variable))
        reaches.push_back({.objects = std::move(behind), .held = kept});
      if (!view && !CxxKinds::anyCallable(variable->getType()) &&
          !kinds.mutableOwners(held) &&
          ((held.isConstQualified() && kinds.frozenViews(held)) ||
           lambdaReads(lambda, *variable, 0, /*numbers=*/true))) {
        if (addsToMaps)
          reaches.push_back(
              {.objects = object(flow, given), .held = kept, .moves = true});
        continue;
      }
      bool leads = true;
      if (byReference || held->isPointerType()) {
        bool named = false;
        const bool owns = CxxKinds::apart(held);
        Value whole =
            held->isPointerType() ? points(flow, given) : object(flow, given);
        if (owns)
          whole = whole.inside(true);
        // Amendment 94: (or only some of its members.)
        if (const auto changed = !CxxKinds::anyCallable(variable->getType())
                                     ? membersChanged(lambda, *variable, named)
                                     : std::nullopt;
            changed.has_value()) {
          leads = named;
          for (const auto &[field, moves] : *changed) {
            Value from = whole;
            // (Not what views in the others point to.)
            if (!owns && !held->isPointerType() &&
                !kinds.tracked(field->getType()))
              llvm::erase_if(from.loans, [](const Loan &loan) {
                return loan.root.beyond && loan.depth != 0;
              });
            const Value part =
                placed(from, {.root = {.kind = RootKind::Var, .field = field},
                              .depth = 0});
            if (moves)
              reaches.push_back({.objects = part, .held = kept, .moves = true});
            else
              objects.add(part);
          }
        } else if (byReference) {
          objects.add(object(flow, given));
        }
      }
      // (A pointer that it only gives another object, and reads through:
      // `if (best == nullptr || node.count > best->count) best = &node;`. Not
      // to a callable, or what else a `const` member function may change
      // something through.)
      const clang::QualType to =
          held->isPointerType() ? held->getPointeeType() : clang::QualType();
      leads = leads && (to.isNull() || CxxKinds::anyCallable(to) ||
                        kinds.holdsErased(to) || kinds.mutableOwners(to) ||
                        (kinds.writesThrough(to) &&
                         !CxxKinds::aliased(to->getAsCXXRecordDecl())) ||
                        !lambdaReads(lambda, *variable, 0, /*numbers=*/true));
      leads = leads && !(byName && keepsPointers(held));
      const bool itself =
          tracked && byReference && storesOnly(lambda, *variable);
      if (tracked && !itself && leads &&
          (writes || held->isPointerType() ||
           CxxKinds::anyCallable(variable->getType())) &&
          !CxxKinds::shared(variable->getType()->getAsCXXRecordDecl()))
        objects.add(byReference && onlyPolymorphic(held) ? known(flow, given)
                                                         : points(flow, given));
      objects.through.clear();
      // (What the lambda changes through a local's own borrow is that
      // local's business, as in a call on the local where the lambda is.)
      if (const auto *local = llvm::dyn_cast<clang::VarDecl>(variable))
        objects.through.push_back(local->getCanonicalDecl());
      reaches.push_back(
          {.objects = std::move(objects), .held = kept, .itself = itself});
    }
    return reaches;
  }

  /// RFC 0052 §5.1: a view a lambda's body stores in a view it captured by
  /// reference (`last = names[0]`, `views.push_back(name)`).
  struct ViewStored {
    /// Null for a member of `*this` (`self`: `member`, null for all of it),
    /// or for what is not known (asked only for `facts`).
    const clang::VarDecl *into = nullptr;
    const clang::FieldDecl *member = nullptr;
    bool self = false;
    /// It is stored in what `into`, a pointer, points to (`p->text = s`).
    bool pointed = false;
    /// The type of the part of it that is stored in (`node->text`).
    clang::QualType leaf;
    /// The variables of the enclosing function, and the members of `*this`
    /// (null for all of it), the stored expression names.
    llvm::SmallSetVector<const clang::VarDecl *, 4> from;
    llvm::SmallSetVector<const clang::FieldDecl *, 2> members;
    /// It names a parameter of the lambda that refers to something.
    bool given = false;
    /// `into` is a parameter of the lambda: what its caller gives it.
    bool out = false;
    /// Each call of the lambda assigns all of `into`, from other things.
    bool whole = false;
  };

  /// Where an expression of a lambda's body stores: in a variable, in what it
  /// points to (`pointed`), in a parameter's object (`out`), or in a member
  /// of the object the lambda captured (`self`).
  struct StoredPlace {
    const clang::VarDecl *variable = nullptr;
    const clang::FieldDecl *member = nullptr;
    bool out = false;
    bool pointed = false;
    bool self = false;
  };

  /// Amendment 23: the variable that an expression of a lambda's body names a
  /// place in: one it captured (or what one points to), or a parameter by
  /// which its caller gives it something to change.
  [[nodiscard]] StoredPlace storedPlace(const clang::Expr *into) {
    bool pointer = false;
    // (As it was before the last step, which followed a pointer: one that an
    // owner gives, `node->name`, `*node.get()`, points into the owner.)
    bool before = false;
    for (unsigned step = 0; into != nullptr && step < 16; ++step) {
      into = strip(into)->IgnoreParenImpCasts();
      if (const auto *access = llvm::dyn_cast<clang::MemberExpr>(into)) {
        if (llvm::isa<clang::CXXThisExpr>(
                access->getBase()->IgnoreParenImpCasts()))
          return {.member =
                      llvm::dyn_cast<clang::FieldDecl>(access->getMemberDecl()),
                  .self = !pointer};
        before = pointer;
        pointer |= access->isArrow();
        into = access->getBase();
        continue;
      }
      if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(into);
          unary != nullptr && unary->getOpcode() == clang::UO_Deref) {
        before = pointer;
        pointer = true;
        into = unary->getSubExpr();
        continue;
      }
      if (llvm::isa<clang::CallExpr>(into)) {
        const Call call = describe(*into);
        if (call.object == nullptr || call.method == nullptr ||
            !isLibrary(*call.method))
          return {};
        const clang::OverloadedOperatorKind op =
            call.method->getOverloadedOperator();
        const bool through =
            isLibraryView(objectType(call)) &&
            (op == clang::OO_Star || op == clang::OO_Subscript ||
             op == clang::OO_Arrow);
        const clang::QualType gives = call.method->getReturnType();
        const bool owned =
            (call.method->isConst() || kinds.accessor(*call.method)) &&
            CxxKinds::pointerLike(gives) &&
            !gives->getPointeeType().isConstQualified() &&
            CxxKinds::libraryOwner(pointerType(call)->getAsCXXRecordDecl()) &&
            !CxxKinds::shared(pointerType(call)->getAsCXXRecordDecl());
        if (!through && !owned && !kinds.accessor(*call.method))
          return {};
        if (owned && gives->isPointerType())
          pointer = before;
        before = pointer;
        into = call.object;
        continue;
      }
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(into);
      const clang::VarDecl *variable =
          named == nullptr ? nullptr : variableOf(*named);
      if (variable == nullptr)
        return {};
      // (One step: what a pointer in memory points to is not followed.)
      if (named->refersToEnclosingVariableOrCapture())
        return pointer && (before || !typeOf(*variable)->isPointerType())
                   ? StoredPlace{}
                   : StoredPlace{.variable = variable, .pointed = pointer};
      const clang::QualType type = typeOf(*variable);
      if (llvm::isa<clang::ParmVarDecl>(variable)) {
        const bool changes =
            (type->isLValueReferenceType() || type->isPointerType()) &&
            !type->getPointeeType().isConstQualified();
        return {.variable = changes ? variable : nullptr, .out = true};
      }
      // (`for (auto &each : names)`, `auto it = names.begin()`.)
      if (!variable->hasLocalStorage() ||
          !(CxxKinds::pointerLike(type) || isLibraryView(type)))
        return {};
      into = variable->getInit();
    }
    return {};
  }

  /// The assignments among the statements of a lambda's body that no
  /// condition guards, and no `return` precedes.
  static void
  assignsAlways(const clang::Stmt *body,
                llvm::SmallPtrSetImpl<const clang::Stmt *> &always) {
    const auto *block = llvm::dyn_cast_or_null<clang::CompoundStmt>(body);
    if (block == nullptr)
      return;
    for (const clang::Stmt *statement : block->body()) {
      if (llvm::isa<clang::DeclStmt>(statement))
        continue;
      const auto *expression = llvm::dyn_cast<clang::Expr>(statement);
      if (expression == nullptr)
        return;
      expression = strip(expression);
      const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(expression);
      const auto *call = llvm::dyn_cast<clang::CXXOperatorCallExpr>(expression);
      if ((binary != nullptr && binary->getOpcode() == clang::BO_Assign) ||
          (call != nullptr && call->getOperator() == clang::OO_Equal))
        always.insert(expression);
    }
  }

  /// What an expression of a lambda's body names, through the locals of the
  /// body it is computed from.
  void storedFrom(const clang::Stmt *statement, ViewStored &stored,
                  llvm::SmallPtrSetImpl<const clang::VarDecl *> &seen) {
    if (statement == nullptr)
      return;
    if (const auto *access = llvm::dyn_cast<clang::MemberExpr>(statement))
      if (const auto *member =
              llvm::dyn_cast<clang::FieldDecl>(access->getMemberDecl());
          member != nullptr && llvm::isa<clang::CXXThisExpr>(
                                   access->getBase()->IgnoreParenImpCasts())) {
        stored.members.insert(member);
        return;
      }
    if (llvm::isa<clang::CXXThisExpr>(statement))
      stored.members.insert(nullptr);
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement))
      if (const clang::VarDecl *variable = variableOf(*named)) {
        variable = variable->getCanonicalDecl();
        if (named->refersToEnclosingVariableOrCapture())
          stored.from.insert(variable);
        else if (llvm::isa<clang::ParmVarDecl>(variable))
          stored.given |= variable->getType()->isReferenceType() ||
                          kinds.tracked(variable->getType());
        else if (variable->hasLocalStorage() && seen.insert(variable).second)
          storedFrom(variable->getInit(), stored, seen);
      }
    for (const clang::Stmt *child : statement->children())
      storedFrom(child, stored, seen);
  }

  void viewsStored(const clang::Stmt *statement,
                   llvm::SmallVectorImpl<ViewStored> &found,
                   const llvm::SmallPtrSetImpl<const clang::Stmt *> &always,
                   unsigned depth = 0) {
    if (statement == nullptr || depth > 4)
      return;
    const auto note = [&](const clang::Expr *into,
                          llvm::ArrayRef<const clang::Expr *> from) {
      // (What the lambda is given by a parameter, through locals of the body.)
      const StoredPlace place = storedPlace(into);
      const bool out = place.out;
      Changes changed;
      if (place.variable != nullptr)
        changed.variables.insert(place.variable->getCanonicalDecl());
      into = strip(into)->IgnoreParenImpCasts();
      const clang::QualType leaf = llvm::isa<clang::CXXThisExpr>(into)
                                       ? into->getType()->getPointeeType()
                                       : into->getType();
      const bool part = llvm::isa<clang::MemberExpr>(into);
      bool pointer = false;
      while (const auto *access = llvm::dyn_cast<clang::MemberExpr>(into)) {
        pointer |= access->isArrow();
        into = strip(access->getBase())->IgnoreParenImpCasts();
      }
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(into);
      const clang::VarDecl *variable =
          named != nullptr && named->refersToEnclosingVariableOrCapture()
              ? variableOf(*named)
              : nullptr;
      // (Or an element of one: `views[0] = name`, `std::get<0>(pair)`.)
      const bool plain = !out && !pointer;
      if (plain && named == nullptr)
        noteChanged(into, changed);
      else if (plain && variable != nullptr)
        changed.variables.insert(variable->getCanonicalDecl());
      // (A local of the body keeps what it is given, unless it writes through
      // what it holds.)
      if (observed != nullptr && changed.variables.empty() &&
          (named == nullptr || kinds.writesThrough(named->getType()) ||
           pointer)) {
        ViewStored elsewhere;
        llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
        for (const clang::Expr *source : from)
          storedFrom(source, elsewhere, seen);
        found.push_back(std::move(elsewhere));
      }
      for (const clang::VarDecl *each : changed.variables) {
        // (A reference is bound once; what it names may keep a view.)
        // (Nor does a part of it that holds none: `root.name += node.name`.)
        if (!kinds.tracked(each->getType().getNonReferenceType()) ||
            (part && !kinds.tracked(leaf)))
          continue;
        ViewStored stored;
        stored.into = each;
        stored.leaf = leaf;
        stored.out = out;
        stored.pointed =
            place.pointed && place.variable != nullptr &&
            each->getCanonicalDecl() == place.variable->getCanonicalDecl();
        llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
        for (const clang::Expr *source : from)
          storedFrom(source, stored, seen);
        stored.whole = variable != nullptr &&
                       variable->getCanonicalDecl() == each && !part && !out &&
                       !stored.from.contains(each) &&
                       always.contains(statement);
        stored.from.remove(each);
        if (stored.given || !stored.from.empty() || !stored.members.empty())
          found.push_back(std::move(stored));
      }
      // In the object the lambda captured: what the body alone does not see,
      // that a local of the enclosing function ends.
      if (place.self)
        changed.members.insert(place.member);
      if (changed.self)
        changed.members.insert(nullptr);
      if (!kinds.tracked(leaf))
        return;
      for (const clang::FieldDecl *member : changed.members) {
        ViewStored stored;
        stored.member = member;
        stored.self = true;
        stored.leaf = leaf;
        llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
        for (const clang::Expr *source : from)
          storedFrom(source, stored, seen);
        stored.given = false;
        stored.members.clear();
        if (!stored.from.empty())
          found.push_back(std::move(stored));
      }
    };
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(statement);
        binary != nullptr && binary->getOpcode() == clang::BO_Assign &&
        kinds.tracked(binary->getType()))
      note(binary->getLHS(), {binary->getRHS()});
    if (const auto *expression = llvm::dyn_cast<clang::Expr>(statement);
        expression != nullptr &&
        llvm::isa<clang::CallExpr, clang::CXXConstructExpr>(expression)) {
      const Call call = describe(*expression);
      llvm::SmallVector<const clang::Expr *, 4> given;
      llvm::SmallVector<const clang::Expr *, 4> kept;
      for (const Call::Argument &argument : call.arguments) {
        given.push_back(argument.expression);
        if (!keptNowhere(call, argument))
          kept.push_back(argument.expression);
      }
      if (call.object != nullptr &&
          (changing(call) ||
           (observed != nullptr && kinds.writesThrough(objectType(call)))))
        note(call.object, kept);
      if (call.object != nullptr) {
        given.push_back(call.object);
        const std::optional<MemberFacts> facts = factsOf(call);
        if (!facts.has_value() || facts->storedViews ||
            !facts->storedOwn.empty())
          kept.push_back(call.object);
      }
      for (const Call::Argument &argument : call.arguments)
        // (`struct Writer { std::string &out; }` has no place for a borrow.)
        if (outParameter(argument.parameter) && !givesItself(call, argument) &&
            !kinds.onlyRefers(
                argument.parameter->getType()->getPointeeType())) {
          llvm::SmallVector<const clang::Expr *, 4> others;
          llvm::copy_if(kept, std::back_inserter(others),
                        [&](const clang::Expr *each) {
                          return each != argument.expression;
                        });
          note(addressed(argument.expression), others);
        }
      // A lambda the body calls, or passes on to be called.
      for (const clang::Expr *callable : given) {
        const clang::LambdaExpr *inner = lambdaOf(callable);
        if (inner == nullptr)
          continue;
        llvm::SmallVector<ViewStored, 2> nested;
        const llvm::SmallPtrSet<const clang::Stmt *, 1> none;
        for (const clang::Stmt *instance : bodiesOf(*inner))
          viewsStored(instance, nested, none, depth + 1);
        for (ViewStored &each : nested) {
          llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
          if (std::exchange(each.given, false))
            for (const clang::Expr *other : given)
              if (other != callable)
                storedFrom(other, each, seen);
          if (!each.out) {
            found.push_back(std::move(each));
            continue;
          }
          // (What the inner lambda is given is a place of this one's.)
          for (const clang::Expr *other : given) {
            ViewStored outer = each;
            const StoredPlace place =
                other == callable ? StoredPlace{} : storedPlace(other);
            outer.out = place.out;
            outer.pointed = place.pointed;
            if (place.self) {
              outer.into = nullptr;
              outer.member = place.member;
              outer.self = true;
              outer.members.clear();
              if (!outer.from.empty())
                found.push_back(std::move(outer));
              continue;
            }
            if (place.variable == nullptr ||
                !kinds.tracked(place.variable->getType()))
              continue;
            outer.into = place.variable->getCanonicalDecl();
            outer.from.remove(outer.into);
            found.push_back(std::move(outer));
          }
        }
      }
    }
    if (llvm::isa<clang::LambdaExpr>(statement))
      return;
    for (const clang::Stmt *child : statement->children())
      viewsStored(child, found, always, depth);
  }

  /// RFC 0053, amendment 39: the variables a lambda captured that hold
  /// borrows and that its body assigns or adds to, and where first.
  using Assignments =
      llvm::MapVector<const clang::VarDecl *, clang::SourceLocation>;
  void lambdaAssigns(const clang::Stmt *statement, Assignments &found,
                     unsigned depth = 0) {
    if (statement == nullptr || depth > 4)
      return;
    const auto note = [&](const clang::Expr *place, clang::SourceLocation at) {
      Changes changed;
      noteChanged(place, changed);
      for (const clang::VarDecl *variable : changed.variables)
        if (kinds.tracked(variable->getType()))
          found.insert({variable, at});
    };
    const auto runs = [&](const clang::Expr *callable) {
      if (const clang::LambdaExpr *inner = lambdaOf(callable))
        for (const clang::Stmt *instance : bodiesOf(*inner))
          lambdaAssigns(instance, found, depth + 1);
    };
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(statement);
        binary != nullptr && binary->getOpcode() == clang::BO_Assign) {
      note(binary->getLHS(), binary->getOperatorLoc());
    } else if (const auto *expression = llvm::dyn_cast<clang::Expr>(statement);
               expression != nullptr &&
               llvm::isa<clang::CallExpr, clang::CXXConstructExpr>(
                   expression)) {
      const Call call = describe(*expression);
      if (call.object != nullptr && changing(call))
        note(call.object, call.at);
      for (const Call::Argument &argument : call.arguments) {
        if (outParameter(argument.parameter))
          note(addressed(argument.expression), call.at);
        runs(argument.expression);
      }
      if (call.object != nullptr)
        runs(call.object);
    }
    for (const clang::Stmt *child : statement->children())
      lambdaAssigns(child, found, depth);
  }

  /// Amendment 39: what a lambda's body leaves in the variables it captured
  /// outlives the call (its own copies too, which its next call reads): no
  /// borrow of a local of the body, nor one taken under a lock of it.
  void leaves(const Flow &flow) {
    if (writtenAs == nullptr || !emit)
      return;
    Assignments assignments;
    lambdaAssigns(&body, assignments);
    for (const auto &[variable, at] : assignments) {
      const auto found = flow.borrows.find(variable);
      if (found == flow.borrows.end() || ownLocal(*variable))
        continue;
      const std::string name = "'" + variable->getNameAsString() + "'";
      const auto outlives = [&](const Root &root) {
        const std::string message = "a borrow of " + nameOf(root) +
                                    " is stored in " + name +
                                    ", which outlives it";
        // (Said where a lambda the body calls stored it.)
        if (llvm::any_of(
                said, [&](const auto &each) { return each.second == message; }))
          return;
        error(at, rule::Escape, message, at,
              "store a copy that owns its data, or an index; what the lambda "
              "makes ends with its call");
      };
      // (One that ended with a change of what is not the body's own is seen
      // where the lambda is called.)
      const End &end = found->second.end;
      if (end.why != End::Why::None) {
        if (end.why == End::Why::Destroyed || localRoot(end.root))
          outlives(end.root);
        continue;
      }
      for (const Loan &loan : found->second.loans) {
        if (loan.root.kind == RootKind::Guard) {
          const clang::VarDecl *guard = loan.root.guard();
          if (guard == nullptr || !ownLocal(*guard))
            continue;
          error(at, rule::Escape,
                "a borrow of a locked member is stored in " + name +
                    ", which outlives the lock " + nameOf(loan.root),
                at, "store a copy: values leave a lock by copy or by move");
          break;
        }
        if (localRoot(loan.root)) {
          outlives(loan.root);
          break;
        }
      }
    }
  }

  /// Whether a view of type `view` could name what an object of type `given`
  /// is or owns.
  [[nodiscard]] bool couldName(clang::QualType view, clang::QualType given) {
    view = view.getNonReferenceType();
    if (view->isPointerType())
      return kinds.reaches(given, view);
    const clang::CXXRecordDecl *record = view->getAsCXXRecordDecl();
    return record == nullptr || kinds.mayBorrow(record, given);
  }

  /// What `into` could hold of a view of type `given` is a copy of it: it is
  /// one, or a container of them.
  [[nodiscard]] bool copies(clang::QualType into, clang::QualType given,
                            unsigned depth = 0) {
    into = into.getNonReferenceType();
    if (clang::ASTContext::hasSameUnqualifiedType(into, given))
      return kinds.pureView(given);
    const auto *made =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            into->getAsCXXRecordDecl());
    return made != nullptr && isLibrary(*made) && !kinds.pureView(into) &&
           depth < 8 &&
           llvm::all_of(
               CxxKinds::typeArguments(*made),
               [&](clang::QualType each) {
                 return !kinds.tracked(each) || copies(each, given, depth + 1);
               });
  }

  /// Amendment 23: a lambda that `call` calls, or is given as `callable`,
  /// stores `value` in what its parameter `out` refers to: the argument for
  /// it, or anything a function that runs the lambda is given.
  void storesGiven(Flow &flow, const Call &call, const clang::Expr *callable,
                   const clang::VarDecl &out, const Value &value) {
    if (value.loans.empty())
      return;
    const clang::QualType into = out.getType()->getPointeeType();
    // (The end of a range is where its begin is.)
    Loans last;
    const auto store = [&](const clang::Expr *given, const Value &target) {
      if (target.loans == last && !last.empty())
        return;
      last = target.loans;
      keepWithin(flow, target, value);
      if (outside(target) && !onlyPolymorphic(into) && !keepsCallables(into))
        storedOutside(target, value, call.at, spell(given, ast),
                      /*viewTarget=*/true, into);
    };
    if (callable == nullptr || callable == call.object) {
      const unsigned index =
          llvm::cast<clang::ParmVarDecl>(out).getFunctionScopeIndex();
      if (index >= call.arguments.size())
        return;
      const clang::Expr *given = call.arguments[index].expression;
      const clang::VarDecl *local = viewLocal(addressed(given));
      if (local != nullptr)
        store(given, at(*local));
      else
        store(given, given->getType()->isPointerType() ? pointee(flow, given)
                                                       : object(flow, given));
      return;
    }
    const auto among = [&](const clang::Expr *given) {
      const clang::QualType type = given->getType();
      if (given == callable || CxxKinds::anyCallable(type))
        return;
      if (type->isPointerType() || kinds.pureView(type))
        store(given, points(flow, given));
      else if (given->isGLValue() && kinds.tracked(type))
        store(given, object(flow, given));
    };
    for (const Call::Argument &argument : call.arguments)
      among(argument.expression);
    if (call.object != nullptr)
      among(call.object);
  }

  /// The type of what an iterator, or the iterator of a range, names, as
  /// its `*` returns it; null if it has none or it is not known.
  [[nodiscard]] clang::QualType elementOf(clang::QualType type) const {
    type = type.getNonReferenceType();
    if (const clang::ArrayType *array = ast.getAsArrayType(type))
      return ast.getLValueReferenceType(array->getElementType());
    const auto returns = [&](clang::QualType of, clang::DeclarationName name) {
      const clang::CXXRecordDecl *record = of->getAsCXXRecordDecl();
      const clang::CXXMethodDecl *found = nullptr;
      const auto find = [&](const clang::CXXRecordDecl *each) {
        for (const clang::NamedDecl *member : each->lookup(name))
          if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(member);
              method != nullptr && method->getNumParams() == 0 &&
              !method->getReturnType()->isUndeducedType() &&
              (found == nullptr || method->isConst() == of.isConstQualified()))
            found = method;
        return found == nullptr;
      };
      if (record != nullptr && record->hasDefinition() && find(record))
        record->forallBases(find);
      return found != nullptr ? found->getReturnType() : clang::QualType();
    };
    // (A range is what a range-based `for` takes.)
    if (const clang::QualType begin = returns(type, &ast.Idents.get("begin"));
        !begin.isNull())
      type = begin.getNonReferenceType();
    if (type->isPointerType())
      return ast.getLValueReferenceType(type->getPointeeType());
    return returns(type,
                   ast.DeclarationNames.getCXXOperatorName(clang::OO_Star));
  }

  /// Whether the library function a lambda is passed to may give one of the
  /// lambda's parameters an object it made for the call: an element of a
  /// view that makes them (`std::views::transform(f)`), what a projection
  /// returns or what the last call of the lambda did, or what an element is
  /// converted to.
  [[nodiscard]] bool handsTemporaries(const Call &call,
                                      const clang::Expr *callable,
                                      const clang::LambdaExpr &lambda) {
    const clang::FunctionDecl *called = lambda.getCallOperator();
    if (const clang::FunctionTemplateDecl *pattern =
            called->getDescribedFunctionTemplate()) {
      const auto instances = pattern->specializations();
      called = instances.empty() ? nullptr : *instances.begin();
    }
    if (called == nullptr)
      return true;
    // One of the lambda's parameters names, or could name a part of, what
    // is made.
    const auto takes = [&](clang::QualType made) {
      return !made->isVoidType() &&
             llvm::any_of(called->parameters(), [&](const auto *parameter) {
               const clang::QualType type =
                   parameter->getType().getNonReferenceType();
               return (parameter->getType()->isReferenceType() &&
                       CxxKinds::related(made, type)) ||
                      (kinds.tracked(type) && !kinds.tracked(made) &&
                       couldName(type, made));
             });
    };
    const auto byValue = [&](clang::QualType result) {
      return !result->isReferenceType() && takes(result);
    };
    const clang::QualType result = called->getReturnType();
    if (call.callee != nullptr &&
        CxxKinds::related(call.callee->getReturnType(), result) &&
        byValue(result))
      return true;
    llvm::SmallVector<clang::QualType, 2> elements;
    for (const Call::Argument &argument : call.arguments) {
      const clang::Expr *given = argument.expression;
      if (given == callable || llvm::isa<clang::CXXDefaultArgExpr>(given))
        continue;
      const clang::QualType type = given->getType().getNonReferenceType();
      if (const clang::LambdaExpr *other = lambdaOf(given)) {
        if (const clang::QualType made =
                other->getCallOperator()->getReturnType();
            made->isUndeducedType() || made->isDependentType() || byValue(made))
          return true;
        continue;
      }
      const clang::QualType pointed =
          type->isFunctionPointerType() ? type->getPointeeType() : type;
      if (const auto *signature = pointed->getAs<clang::FunctionType>()) {
        if (byValue(signature->getReturnType()))
          return true;
        continue;
      }
      const clang::QualType element = elementOf(type);
      if (element.isNull() ? rangeView(type) : byValue(element))
        return true;
      if (!element.isNull())
        elements.push_back(element.getNonReferenceType());
    }
    return !elements.empty() &&
           llvm::any_of(called->parameters(), [&](const auto *parameter) {
             const clang::QualType type = parameter->getType();
             return type->isReferenceType() &&
                    llvm::none_of(elements, [&](clang::QualType element) {
                      return CxxKinds::related(element,
                                               type.getNonReferenceType());
                    });
           });
  }

  /// RFC 0052 §5.1: a call of `lambda` with `given` stores views in the
  /// views it captured by reference, as an out parameter's callee does.
  void storesViews(Flow &flow, const clang::LambdaExpr &lambda,
                   const Call &call, const clang::Expr *callable) {
    llvm::SmallVector<ViewStored, 2> all;
    // (Only a call of the lambda itself is known to run it.)
    llvm::SmallPtrSet<const clang::Stmt *, 4> always;
    const auto bodies = bodiesOf(lambda);
    if (bodies.size() == 1 && callable != nullptr && callable == call.object)
      assignsAlways(bodies.front(), always);
    for (const clang::Stmt *instance : bodies)
      viewsStored(instance, all, always);
    if (all.empty())
      return;
    llvm::SmallVector<const clang::Expr *, 4> given;
    for (const Call::Argument &argument : call.arguments)
      if (argument.expression != callable)
        given.push_back(argument.expression);
    if (call.object != nullptr && call.object != callable)
      given.push_back(call.object);
    // A function of the program the lambda is passed to may give it a view of
    // a local of its own; one of the library gives it what it was given.
    const bool passed = callable != nullptr && callable != call.object &&
                        (call.callee == nullptr || !isLibrary(*call.callee) ||
                         handsTemporaries(call, callable, lambda));
    for (const ViewStored &each : all) {
      clang::QualType into = each.leaf;
      if (each.into != nullptr)
        into = each.out || each.pointed ? each.into->getType()->getPointeeType()
                                        : each.into->getType();
      // (A function object of the library, `std::ranges::for_each`, by its
      // name.)
      const std::string by =
          call.object != nullptr && call.object != callable &&
                  call.method != nullptr &&
                  call.method->getOverloadedOperator() == clang::OO_Call
              ? spell(call.object, ast)
              : called(call.callee);
      // (RFC 0068 §2: a pointer to an object of an aliased class may be kept.)
      if (passed && each.given && !each.out && each.into != nullptr &&
          !kinds.refersToAliased(each.leaf))
        error(call.at, rule::Escape,
              llvm::formatv("the lambda keeps what {0} gives it in {1}, and "
                            "{0} may end it before it returns",
                            by, nameOf(*each.into))
                  .str(),
              lambda.getBeginLoc(),
              "keep a copy that owns its data ('std::string') or an index, or "
              "let " +
                  by + " return what it finds");
      Value value;
      const auto add = [&](const Value &objects, clang::QualType type) {
        type = type.getNonReferenceType();
        if (kinds.tracked(type))
          value.add(viewOf(flow, objects));
        if (each.leaf.isNull() ||
            (couldName(each.leaf, type) && !copies(each.leaf, type)))
          value.add(objects.inside());
      };
      for (const clang::VarDecl *from : each.from) {
        // (A callable stored in a parameter is kept as one, which has errors
        // of its own.)
        if (each.out && CxxKinds::anyCallable(from->getType()))
          continue;
        if (from->getType()->isPointerType())
          value.add(borrowOf(flow, *from));
        else if (from->getType()->isReferenceType())
          add(borrowOf(flow, *from), from->getType());
        else
          add(at(*from), from->getType());
      }
      for (const clang::FieldDecl *member : each.members) {
        const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
        if (member == nullptr && (method == nullptr || method->isStatic()))
          continue;
        Value self;
        self.add(
            {.root = {.kind = RootKind::This, .field = member}, .depth = 0});
        add(self, member != nullptr ? member->getType()
                                    : method->getFunctionObjectParameterType());
      }
      if (each.given)
        for (const clang::Expr *argument : given) {
          if (kinds.tracked(argument->getType())) {
            Value inside = points(flow, argument);
            if (!each.leaf.isNull())
              ofElements(inside, argument->getType(), each.leaf);
            value.add(inside);
          } else if (argument->isGLValue() &&
                     (each.leaf.isNull() ||
                      couldName(each.leaf, argument->getType()))) {
            // Amendment 127: anywhere in it (`[&](const Node &node) {
            // names.push_back(node.tags[0]); }`).
            Value inside = object(flow, argument).inside();
            if (!each.leaf.isNull()) {
              if (elementOf(argument->getType()).isNull())
                ofOwner(inside, argument->getType(), each.leaf);
              else
                ofElements(inside, argument->getType(), each.leaf);
            }
            value.add(inside);
          }
        }
      if (each.into == nullptr && !each.self) {
        noteStored(value, call.at);
        continue;
      }
      if (each.into == nullptr) {
        Value self;
        self.add({.root = {.kind = RootKind::This, .field = each.member},
                  .depth = 0});
        if (!onlyPolymorphic(into) && !keepsCallables(into))
          storedOutside(self, value, call.at,
                        each.member == nullptr
                            ? std::string("this object")
                            : "'this->" + each.member->getNameAsString() + "'",
                        /*viewTarget=*/true, into);
        continue;
      }
      if (each.out) {
        storesGiven(flow, call, callable, *each.into, value);
        continue;
      }
      // (Into a local, or what a reference local names; `[q = &p]` and
      // `[&q = p]` name `p`.)
      Value targets = into->isReferenceType() || each.pointed
                          ? borrowOf(flow, *each.into)
                          : at(*each.into);
      if (each.into->isInitCapture() && each.into->hasInit()) {
        const clang::Expr *init = each.into->getInit();
        targets =
            into->isReferenceType() ? object(flow, init) : points(flow, init);
      }
      if (outside(targets) && !onlyPolymorphic(into) && !keepsCallables(into)) {
        // (A callable is kept as one, above.)
        Value views = value;
        llvm::erase_if(views.loans, [](const Loan &loan) {
          const clang::VarDecl *from = loan.root.variable();
          return from != nullptr && CxxKinds::anyCallable(from->getType());
        });
        storedOutside(targets, views, call.at,
                      each.pointed ? "what '" + each.into->getNameAsString() +
                                         "' points to"
                                   : "'" + each.into->getNameAsString() + "'",
                      /*viewTarget=*/false, into);
      }
      for (const Loan &target : targets.loans) {
        const clang::VarDecl *local = target.root.variable();
        if (local == nullptr || !kinds.tracked(local->getType()) ||
            CxxKinds::pointerLike(typeOf(*local)) !=
                into.getNonReferenceType()->isPointerType())
          continue;
        Borrow &borrow = flow.borrows[local];
        if (each.whole && local == each.into)
          borrow = {.loans = {}, .reference = false, .end = {}};
        for (const Loan &loan : value.loans)
          if (loan.root.variable() != local &&
              !llvm::is_contained(borrow.loans, loan))
            borrow.loans.push_back(loan);
      }
    }
  }

  /// `lambda`, which `callable` names, copied a view or a pointer that the
  /// function gives another place to point to: where it points now is not
  /// where the copy does.
  [[nodiscard]] bool movedOn(const clang::LambdaExpr &lambda,
                             const clang::Expr &callable) {
    if (llvm::isa_and_nonnull<clang::LambdaExpr>(strip(&callable)))
      return false;
    return llvm::any_of(
        lambda.captures(), [&](const clang::LambdaCapture &capture) {
          if (!capture.capturesVariable() ||
              capture.getCaptureKind() != clang::LCK_ByCopy ||
              !kinds.tracked(capture.getCapturedVar()->getType()))
            return false;
          const auto *variable =
              llvm::dyn_cast<clang::VarDecl>(capture.getCapturedVar());
          return variable != nullptr &&
                 !everyUse(function.getBody(), *variable,
                           [&](const clang::DeclRefExpr &use) {
                             return onlyReadHere(use);
                           });
        });
  }

  /// `use` of a view or a pointer reads or copies it: it leaves where it
  /// points.
  [[nodiscard]] bool onlyReadHere(const clang::DeclRefExpr &use) const {
    const clang::Stmt *up = parents.getParentIgnoreParens(&use);
    if (up == nullptr || llvm::isa<clang::LambdaExpr>(up))
      return true;
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(up))
      return cast->getCastKind() == clang::CK_LValueToRValue ||
             cast->getType().isConstQualified();
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(up))
      return !llvm::isa<clang::FieldDecl>(member->getMemberDecl());
    return false;
  }

  /// Amendment 85: the lambda that a local callable holds changes the local
  /// while it runs, which destroys what the rest of its body reads.
  bool replacesItself(const Flow &flow, const clang::Expr *callable,
                      clang::SourceLocation at) {
    if (!callable->isGLValue() || !kinds.holdsErased(callable->getType()))
      return false;
    for (const Loan &loan : object(flow, callable).loans) {
      const clang::VarDecl *variable = loan.root.variable();
      if (variable == nullptr || loan.root.beyond)
        continue;
      llvm::SmallVector<const clang::LambdaExpr *, 4> lambdas;
      if (const auto found = keptLambdas.find(variable->getCanonicalDecl());
          found != keptLambdas.end())
        lambdas.append(found->second);
      Changes changed;
      for (const clang::LambdaExpr *lambda : lambdas)
        lambdaChanges(*lambda, changed);
      if (!changed.variables.contains(variable->getCanonicalDecl()))
        continue;
      error(at, rule::CallAlias,
            "what " + spell(callable, ast) + " holds may change " +
                nameOf(loan.root) + " while it runs",
            at,
            "a callable that is destroyed while it runs reads what it "
            "captured after that: change " +
                nameOf(loan.root) + " after the call");
      return true;
    }
    return false;
  }

  /// Amendment 85: one of the callables that `holder`, a container or an object
  /// a function is given, holds changes what another one points into.
  void endsOthers(const Flow &flow, const clang::Expr *holder,
                  clang::SourceLocation at) {
    if (!holder->isGLValue() || !kinds.holdsErased(holder->getType()))
      return;
    const Value held = viewOf(flow, object(flow, holder), /*byDefault=*/false);
    for (const clang::LambdaExpr *lambda : keptAt(flow, holder))
      for (const Loan &change : lambdaObjects(flow, *lambda).loans)
        for (const Loan &loan : held.loans)
          if (loan.root.overlaps(change.root) &&
              ended(loan, change, Ends::Into)) {
            error(at, rule::CallAlias,
                  spell(holder, ast) + " holds a callable that points into " +
                      nameOf(loan.root) + ", which another it holds may change",
                  lambda->getBeginLoc(),
                  "the callable that changes it is this one; let the other "
                  "find what it needs when it runs ('v[0]' for a reference "
                  "into 'v')");
            return;
          }
  }

  /// A call at `at` runs `callable`: the borrows into what it reaches end.
  /// Not those it reached it through: a call of a lambda that captures
  /// `engine` changes what the engine borrows as `engine->run()` does, and
  /// leaves the engine, and the lambda, as good for the next call. A borrow
  /// another capture holds of the same object ends.
  void runs(Flow &flow, const clang::Expr *callable, const Call &call) {
    const clang::SourceLocation at = call.at;
    const clang::NamedDecl *by = call.callee;
    replacesItself(flow, callable, at);
    const auto lambdas = lambdasOf(callable);
    if (lambdas.empty()) {
      if (ownOfOthers(flow, callable, at))
        return;
      invalidate(flow, changedBy(flow, callable), Ends::Into, End::Why::Runs,
                 at, by, callable);
      return;
    }
    const clang::VarDecl *self = viewLocal(callable);
    llvm::SmallVector<Reach, 4> reaches;
    for (const clang::LambdaExpr *lambda : lambdas) {
      storesViews(flow, *lambda, call, callable);
      reaches.append(lambdaReach(flow, *lambda));
      if (movedOn(*lambda, *callable)) {
        const Value held = points(flow, callable);
        reaches.push_back({.objects = held, .held = held});
      }
    }
    // Everything is read before anything is ended.
    llvm::SmallVector<std::pair<Value, Ends>, 4> changes;
    for (const Reach &each : reaches) {
      const auto through = each.objects.through;
      Value objects = each.objects;
      objects.through.clear();
      if (!each.itself && !each.moves)
        objects = deepen(flow, std::move(objects));
      objects.through = through;
      const auto found =
          self == nullptr ? flow.borrows.end() : flow.borrows.find(self);
      if (found != flow.borrows.end() &&
          llvm::all_of(found->second.loans, [&](const Loan &loan) {
            return llvm::is_contained(each.held.loans, loan) &&
                   llvm::none_of(reaches, [&](const Reach &other) {
                     return &other != &each &&
                            llvm::is_contained(other.held.loans, loan);
                   });
          }))
        objects.through.push_back(self);
      changes.emplace_back(std::move(objects),
                           each.moves ? Ends::Iterators : Ends::Into);
    }
    for (const auto &[objects, ends] : changes)
      invalidate(flow, objects, ends, End::Why::Runs, at, by, callable);
  }

  /// Amendment 83: a callable that may change the object it is kept in, which
  /// is reached through a pointer kept in memory, or a shared one: borrows
  /// into the object may be anywhere, as for a call that changes it. Whether
  /// it was reported.
  bool ownOfOthers(const Flow &flow, const clang::Expr *callable,
                   clang::SourceLocation at) {
    Value kept = callable->getType()->isPointerType() ? pointee(flow, callable)
                                                      : points(flow, callable);
    if (callable->isGLValue() && !callable->getType()->isPointerType()) {
      const Value place = object(flow, callable);
      kept.add(place);
      kept.reference |= place.reference;
      kept.shared |= place.shared;
    }
    // (A copy of one, in a local, says no more than where it is from.)
    const bool copied = llvm::any_of(kept.loans, [](const Loan &loan) {
      return loan.root.except != nullptr &&
             loan.root.kind == RootKind::Global && loan.root.base == nullptr;
    });
    if (!copied && (!(kept.reference || kept.shared) || globalBase(callable) ||
                    keepersOf(kept).loans.empty()))
      return false;
    error(at, rule::OwnerPath,
          callableName(callable) +
              (kept.shared ? " is reached through a 'std::shared_ptr'"
                           : " is reached through a pointer kept in memory") +
              ", and may change the object it is kept in",
          at,
          "call it from what owns the object, or take the object as a "
          "parameter");
    return true;
  }

  /// Amendment 100: an object of `type` keeps nothing of `given`, an argument
  /// of `call`, of a member function through a pointer to it: a view, which it
  /// has no place for (amendment 89), or a callable taken by reference.
  [[nodiscard]] bool nowhereIn(clang::QualType type, const clang::Expr &given,
                               const std::optional<Call> &call) {
    const clang::ParmVarDecl *parameter = nullptr;
    if (call.has_value())
      for (const Call::Argument &each : call->arguments)
        if (each.expression == &given)
          parameter = each.parameter;
    if (keeps(parameter))
      return false;
    const clang::QualType view =
        parameter != nullptr && !parameter->getType()->isReferenceType()
            ? parameter->getType()
            : given.getType();
    if (CxxKinds::anyCallable(view))
      return parameter != nullptr && parameter->getType()->isReferenceType();
    return kinds.pureView(view) && !kinds.erased(view) &&
           !kinds.writesThrough(view) && !kinds.keepsSomewhere(type, view);
  }

  /// Amendment 68: a member function of the program called through a pointer to
  /// it, on `target`, an object of `type`, may store the views it is `given`
  /// there (or those made from an owner that the library `forwards` to it).
  void storesByMember(Flow &flow, const Value &target, clang::QualType type,
                      llvm::ArrayRef<const clang::Expr *> given,
                      clang::SourceLocation at, const std::string &where,
                      bool forwards, const std::optional<Call> &call) {
    if (!kinds.tracked(type) || onlyPolymorphic(type))
      return;
    Value lent;
    for (const clang::Expr *each : given)
      if (nowhereIn(type, *each, call))
        continue;
      else if (kinds.tracked(each->getType()))
        lent.add(points(flow, each));
      else if (forwards && each->isGLValue() &&
               couldName(type, each->getType()))
        lent.add(object(flow, each).inside());
    if (lent.loans.empty())
      return;
    keepWithin(flow, target, lent);
    if (outside(target))
      storedOutside(target, lent, at, where, /*viewTarget=*/false, type);
  }

  /// Amendment 99: `call`, of a member function through a pointer to it, may
  /// change what its object owns.
  [[nodiscard]] bool throughMember(const Call &call) {
    if (call.object == nullptr || call.method != nullptr ||
        call.type == nullptr)
      return false;
    return call.type->isConst() ? kinds.mutableOwners(objectType(call))
                                : kinds.holdsOwners(objectType(call));
  }

  /// Amendment 99: the call that a call of the library makes with what it is
  /// given, where a type says which: `std::invoke(f, a, b)`, of a pointer to a
  /// function or a member function or of a callable with one call operator, and
  /// a call of what `std::mem_fn` made.
  [[nodiscard]] std::optional<Call> passedOn(const Call &call) {
    if (call.callee == nullptr || !isLibrary(*call.callee) ||
        call.functionObject != nullptr ||
        llvm::isa<clang::CXXConstructorDecl>(call.callee))
      return std::nullopt;
    const llvm::ArrayRef<Call::Argument> given = call.arguments;
    const auto made =
        [&](const clang::FunctionProtoType *type, bool member,
            llvm::ArrayRef<Call::Argument> with) -> std::optional<Call> {
      if (type == nullptr || with.empty())
        return std::nullopt;
      Call inner;
      inner.at = call.at;
      inner.type = type;
      if (member) {
        inner.object = with.front().expression;
        const clang::CXXRecordDecl *record =
            objectType(inner)->getAsCXXRecordDecl();
        // (Not a `std::reference_wrapper`, or a smart pointer.)
        if (record == nullptr || isLibrary(*record))
          return std::nullopt;
        with = with.drop_front();
      }
      for (std::size_t i = 0; i < with.size(); ++i)
        inner.arguments.push_back(
            {.expression = with[i].expression,
             .parameter = kinds.parameterOf(ast, *type, i)});
      return inner;
    };
    if (call.object != nullptr) {
      const auto *held =
          llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
              objectType(call)->getAsCXXRecordDecl());
      if (held == nullptr || !isLibrary(*held) || call.method == nullptr ||
          call.method->getOverloadedOperator() != clang::OO_Call)
        return std::nullopt;
      const llvm::SmallVector<clang::QualType, 4> parts =
          CxxKinds::typeArguments(*held);
      const auto *member =
          parts.size() == 1 ? parts.front()->getAs<clang::MemberPointerType>()
                            : nullptr;
      return member == nullptr ? std::nullopt
                               : made(member->getPointeeType()
                                          ->getAs<clang::FunctionProtoType>(),
                                      /*member=*/true, given);
    }
    for (std::size_t i = 0; i < given.size(); ++i) {
      const clang::QualType type = given[i].expression->getType();
      const auto *member = type->getAs<clang::MemberPointerType>();
      const clang::FunctionProtoType *called = nullptr;
      if (member != nullptr)
        called = member->getPointeeType()->getAs<clang::FunctionProtoType>();
      else if (type->isFunctionPointerType())
        called = type->getPointeeType()->getAs<clang::FunctionProtoType>();
      else if (type->isFunctionType())
        called = type->getAs<clang::FunctionProtoType>();
      else if (const clang::CXXMethodDecl *only = onlyCallOperator(type))
        called = only->getType()->getAs<clang::FunctionProtoType>();
      else
        continue;
      const auto rest = given.drop_front(i + 1);
      if (!llvm::all_of(rest, [](const Call::Argument &each) {
            return each.parameter != nullptr && forwards(*each.parameter);
          }))
        return std::nullopt;
      return made(called, member != nullptr, rest);
    }
    return std::nullopt;
  }

  /// What `call`, of the library, may change of `argument`, which it gives to
  /// the call `inner`; of that one's object, `effects` says it.
  [[nodiscard]] Change changedWithin(const Call &call, const Call &inner,
                                     const Call::Argument &argument) {
    if (argument.expression == inner.object)
      return Change::Nothing;
    const auto *given =
        llvm::find_if(inner.arguments, [&](const Call::Argument &each) {
          return each.expression == argument.expression;
        });
    return given == inner.arguments.end() ? changedBy(call, argument)
                                          : changedBy(inner, *given);
  }

  /// The call operator of a class that has one, which is no template.
  [[nodiscard]] static const clang::CXXMethodDecl *
  onlyCallOperator(clang::QualType type) {
    const clang::CXXRecordDecl *record =
        type.getNonReferenceType()->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition())
      return nullptr;
    const auto found = record->lookup(
        record->getASTContext().DeclarationNames.getCXXOperatorName(
            clang::OO_Call));
    return found.isSingleResult()
               ? llvm::dyn_cast<clang::CXXMethodDecl>(found.front())
               : nullptr;
  }

  /// The class whose member function, not `const`, a library type calls: a
  /// pointer to one (`std::invoke`'s argument), or what holds one
  /// (`std::mem_fn`'s result).
  [[nodiscard]] static clang::QualType memberCalled(clang::QualType type,
                                                    unsigned depth = 0) {
    type = type.getNonReferenceType();
    // (libstdc++'s `_Bind<R (P::*(P *, _Placeholder<1>))(T)>`.)
    if (const auto *function = type->getAs<clang::FunctionProtoType>())
      type = function->getReturnType();
    if (const auto *member = type->getAs<clang::MemberPointerType>()) {
      const auto *prototype =
          member->getPointeeType()->getAs<clang::FunctionProtoType>();
      const clang::CXXRecordDecl *of = member->getMostRecentCXXRecordDecl();
      return prototype == nullptr || prototype->isConst() || of == nullptr
                 ? clang::QualType()
                 : of->getASTContext().getCanonicalTagType(of);
    }
    const auto *specialization =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type->getAsCXXRecordDecl());
    if (specialization != nullptr && isLibrary(*specialization) && depth < 4 &&
        CxxKinds::hasCallOperator(specialization))
      for (const clang::QualType each :
           CxxKinds::typeArguments(*specialization))
        if (const clang::QualType found = memberCalled(each, depth + 1);
            !found.isNull())
          return found;
    return {};
  }

  /// Amendment 68: a library call that calls a member function of the program
  /// through a pointer to it: `std::invoke(&P::keep, p, text)`, a call of
  /// what `std::mem_fn` or `std::bind_front` made.
  void runsMember(Flow &flow, const Call &call) {
    const auto on = [](const clang::Expr *object, clang::QualType type) {
      const clang::QualType given = object->getType();
      const auto *record =
          (given->isPointerType() ? given->getPointeeType() : given)
              ->getAsCXXRecordDecl();
      const auto *of = type->getAsCXXRecordDecl();
      return record != nullptr && of != nullptr && record->hasDefinition() &&
             (record->getCanonicalDecl() == of->getCanonicalDecl() ||
              record->isDerivedFrom(of));
    };
    llvm::SmallVector<const clang::Expr *, 4> given;
    for (const Call::Argument &argument : call.arguments)
      given.push_back(argument.expression);
    const std::optional<Call> passes = passedOn(call);
    const auto store = [&](llvm::ArrayRef<const clang::Expr *> rest,
                           clang::QualType type) {
      if (rest.empty() || !on(rest.front(), type))
        return false;
      const clang::Expr *object = rest.front();
      const Value target = object->getType()->isPointerType()
                               ? pointee(flow, object)
                               : this->object(flow, object);
      storesByMember(flow, target, type, rest.drop_front(), call.at,
                     spell(object, ast), /*forwards=*/true, passes);
      return true;
    };
    if (call.object != nullptr && call.method != nullptr &&
        call.method->getOverloadedOperator() == clang::OO_Call) {
      const clang::QualType type = memberCalled(objectType(call));
      if (!type.isNull() && !store(given, type))
        storesByMember(flow, points(flow, call.object), type, given, call.at,
                       spell(call.object, ast), /*forwards=*/true, passes);
      return;
    }
    for (std::size_t i = 0; i + 1 < given.size(); ++i)
      if (const clang::QualType type = memberCalled(given[i]->getType());
          !type.isNull()) {
        // (Where it says which function, its body says what it stores.)
        const auto *address = llvm::dyn_cast<clang::UnaryOperator>(
            strip(given[i])->IgnoreParenImpCasts());
        const auto *named = address == nullptr
                                ? nullptr
                                : llvm::dyn_cast<clang::DeclRefExpr>(
                                      address->getSubExpr()->IgnoreParens());
        const auto *method =
            named == nullptr
                ? nullptr
                : llvm::dyn_cast<clang::CXXMethodDecl>(named->getDecl());
        if (const std::optional<MemberFacts> facts =
                method == nullptr || method->isVirtual() ? std::nullopt
                                                         : factsOf(*method);
            facts.has_value() && facts->stored.empty())
          return;
        (void)store(llvm::ArrayRef(given).drop_front(i + 1), type);
        return;
      }
  }

  /// Amendment 94: `statement` uses the parameter `callable` only to call it,
  /// or passes it to a function of the library; or such a function is given a
  /// lambda that calls it, and keeps no iterator of its own while it does.
  [[nodiscard]] bool onlyCalls(const clang::Stmt *statement,
                               const clang::ParmVarDecl &callable,
                               bool within) {
    if (statement == nullptr)
      return true;
    const auto given = [&](const clang::Expr &use) {
      const clang::Stmt *up = parents.getParentIgnoreParens(&use);
      while (
          up != nullptr &&
          (llvm::isa<clang::ImplicitCastExpr, clang::MaterializeTemporaryExpr,
                     clang::CXXBindTemporaryExpr>(up) ||
           (llvm::isa<clang::CallExpr>(up) &&
            passesThrough(*llvm::cast<clang::CallExpr>(up)))))
        up = parents.getParentIgnoreParens(up);
      const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(up);
      return call != nullptr ? std::optional(describe(*call)) : std::nullopt;
    };
    if (const auto *lambda = llvm::dyn_cast<clang::LambdaExpr>(statement)) {
      bool captures = false;
      for (const auto &[capture, init] :
           llvm::zip(lambda->captures(), lambda->capture_inits()))
        if (capture.capturesVariable() && !lambda->isInitCapture(&capture) &&
            capture.getCapturedVar()->getCanonicalDecl() ==
                callable.getCanonicalDecl())
          captures = true;
        else if (!onlyCalls(init, callable, within))
          return false;
      if (!captures)
        return true;
      const std::optional<Call> call = given(*lambda);
      return !within && call.has_value() && call->callee != nullptr &&
             isLibrary(*call->callee) &&
             llvm::all_of(bodiesOf(*lambda), [&](const clang::Stmt *instance) {
               return onlyCalls(instance, callable, /*within=*/true);
             });
    }
    if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(statement);
        within && declaration != nullptr &&
        llvm::any_of(declaration->decls(), [&](const clang::Decl *each) {
          const auto *local = llvm::dyn_cast<clang::VarDecl>(each);
          return local == nullptr || !plainReference(local->getType());
        }))
      return false;
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement);
        named != nullptr &&
        named->getDecl()->getCanonicalDecl() == callable.getCanonicalDecl()) {
      const std::optional<Call> call = given(*named);
      return call.has_value() && call->callee != nullptr &&
             ((call->method != nullptr && callsParameter(*call, callable)) ||
              (!within && isLibrary(*call->callee)));
    }
    return llvm::all_of(statement->children(), [&](const clang::Stmt *child) {
      return onlyCalls(child, callable, within);
    });
  }

  /// The variable `expression` names, through `std::forward` and
  /// `std::move`.
  [[nodiscard]] static const clang::ValueDecl *
  forwarded(const clang::Expr *expression) {
    while (expression != nullptr) {
      expression = strip(expression)->IgnoreParenImpCasts();
      const auto *call = llvm::dyn_cast<clang::CallExpr>(expression);
      if (call == nullptr || !passesThrough(*call))
        break;
      expression = call->getArg(0);
    }
    const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(expression);
    return named == nullptr ? nullptr
                            : llvm::cast<clang::ValueDecl>(
                                  named->getDecl()->getCanonicalDecl());
  }

  /// `call` is one of the callable `parameter`.
  [[nodiscard]] static bool callsParameter(const Call &call,
                                           const clang::ParmVarDecl &callable) {
    return call.object != nullptr && call.method != nullptr &&
           call.method->getOverloadedOperator() == clang::OO_Call &&
           forwarded(call.object) == callable.getCanonicalDecl();
  }

  /// `standsMoves`: what `call` does if it calls the callable, or is given it.
  void callMoves(Flow &flow, const Call &call) {
    const clang::LambdaExpr *lambda = nullptr;
    bool calls = callsParameter(call, *movedBy);
    const bool passes =
        !calls &&
        llvm::any_of(call.arguments, [&](const Call::Argument &argument) {
          if (forwarded(argument.expression) == movedBy->getCanonicalDecl())
            return true;
          const clang::LambdaExpr *given = lambdaOf(argument.expression);
          if (given == nullptr ||
              llvm::none_of(
                  given->captures(), [&](const clang::LambdaCapture &each) {
                    return each.capturesVariable() &&
                           each.getCapturedVar()->getCanonicalDecl() ==
                               movedBy->getCanonicalDecl();
                  }))
            return false;
          lambda = given;
          return true;
        });
    if (!calls && !passes)
      return;
    Value place;
    if (movingPlace == nullptr) {
      place.add({.root = {.kind = RootKind::This}, .depth = 0});
    } else {
      const Root root{.kind = RootKind::Var,
                      .base = movingPlace->getCanonicalDecl()};
      place.add({.root = root, .depth = 0});
      Root beyond = root;
      beyond.beyond = true;
      place.add({.root = beyond, .depth = 0});
    }
    // (What the function called uses while it runs: the iterators it is given,
    // and those a lambda captured.)
    const auto uses = [&](const Value &value) {
      return llvm::any_of(value.loans, [&](const Loan &loan) {
        return llvm::any_of(place.loans, [&](const Loan &into) {
          return loan.root.overlaps(into.root) &&
                 ended(loan, into, Ends::Iterators);
        });
      });
    };
    if (passes)
      for (const Call::Argument &argument : call.arguments)
        disturbed |=
            !plainReference(argument.expression->getType()) &&
            lambdaOf(argument.expression) == nullptr &&
            forwarded(argument.expression) != movedBy->getCanonicalDecl() &&
            uses(points(flow, argument.expression));
    if (lambda != nullptr)
      for (const clang::LambdaCapture &capture : lambda->captures())
        if (const auto *variable = llvm::dyn_cast_or_null<clang::VarDecl>(
                capture.capturesVariable() ? capture.getCapturedVar()
                                           : nullptr);
            variable != nullptr && !plainReference(typeOf(*variable)) &&
            variable->getCanonicalDecl() != movedBy->getCanonicalDecl())
          disturbed |= uses(borrowOf(flow, *variable));
    invalidate(flow, place, Ends::Iterators, End::Why::Runs, call.at,
               call.callee);
  }

  /// Amendment 94: the function `call` calls is as good if each call of the
  /// callable it is given as `callable` adds to a map that it reaches by
  /// `place`, another parameter or (null) its object; and so is what it gives
  /// the callable, `given`.
  [[nodiscard]] bool outlasts(const Call &call,
                              const clang::ParmVarDecl *callable,
                              const clang::Expr &given,
                              const clang::ParmVarDecl *place) {
    const clang::FunctionDecl *definition = nullptr;
    if (call.callee == nullptr || callable == nullptr ||
        isLibrary(*call.callee) || !call.callee->hasBody(definition) ||
        definition->isDefaulted() || definition->isDependentContext() ||
        llvm::isa<clang::CXXConstructorDecl>(definition) ||
        llvm::isa<clang::CoroutineBodyStmt>(definition->getBody()) ||
        !kinds.checked || !kinds.checked(*definition))
      return false;
    if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(definition);
        method != nullptr &&
        ((method->isVirtual() && !method->hasAttr<clang::FinalAttr>() &&
          !method->getParent()->hasAttr<clang::FinalAttr>()) ||
         method->getParent()->isLambda()))
      return false;
    const auto lambdas = lambdasOf(&given);
    if (lambdas.empty())
      return false;
    const auto stands = [&](const clang::FunctionDecl *run) {
      return llvm::all_of(run->parameters(),
                          [&](const clang::ParmVarDecl *each) {
                            return plainReference(each->getType());
                          });
    };
    for (const clang::LambdaExpr *lambda : lambdas) {
      if (const clang::FunctionTemplateDecl *generic =
              lambda->getDependentCallOperator()) {
        if (!llvm::all_of(generic->specializations(), stands))
          return false;
      } else if (!stands(lambda->getCallOperator())) {
        return false;
      }
    }
    const auto of = [&](const clang::ParmVarDecl *parameter) {
      return parameter == nullptr
                 ? nullptr
                 : definition->getParamDecl(parameter->getFunctionScopeIndex());
    };
    if (kinds.callees == nullptr)
      kinds.callees = std::make_shared<CalleeFacts>();
    // (One that comes back to itself is not known to be.)
    const auto [found, inserted] =
        kinds.callees->outlasts.try_emplace({of(callable), of(place)}, false);
    if (!inserted)
      return found->second;
    bool errors = false;
    const RuleReport counts = [&](clang::SourceLocation, llvm::StringRef,
                                  llvm::StringRef, clang::SourceLocation,
                                  llvm::StringRef) { errors = true; };
    FixPlanner *const fixes = std::exchange(kinds.fixes, nullptr);
    const bool holds = CxxFlow(ast, kinds, *definition, *definition->getBody(),
                               nullptr, counts)
                           .standsMoves(*of(callable), of(place));
    kinds.fixes = fixes;
    return kinds.callees->outlasts[{of(callable), of(place)}] =
               holds && !errors;
  }

  /// RFC 0052 §5.1, RFC 0053 §1 (D1): a call of a callable value, or a call
  /// it is passed to, ends the borrows into what its loans reach. A
  /// callable the function was lent is believed (§5.2); one that is kept
  /// holds no borrow (§5.3).
  void closures(Flow &flow, const Call &call, const clang::Expr &expression) {
    if (movedBy != nullptr)
      callMoves(flow, call);
    if (call.method != nullptr && call.object != nullptr &&
        call.method->getOverloadedOperator() == clang::OO_Call &&
        CxxKinds::anyCallable(objectType(call))) {
      runs(flow, call.object, call);
    }
    // A call through a pointer to a member function reaches what its object
    // points to, as a member function of a view does, and changes its
    // object as a call of the member function does (RFC 0044 §6, rule 2;
    // RFC 0053 §7 for one that is `const`).
    if (const auto *plain = llvm::dyn_cast<clang::CallExpr>(&expression))
      if (const auto *member = llvm::dyn_cast<clang::BinaryOperator>(
              plain->getCallee()->IgnoreParens());
          member != nullptr && member->isPtrMemOp()) {
        const clang::Expr *of = member->getLHS();
        const bool pointer = of->getType()->isPointerType();
        const Value target = pointer ? pointee(flow, of) : object(flow, of);
        const clang::QualType type =
            pointer ? of->getType()->getPointeeType() : of->getType();
        const auto *to =
            member->getRHS()->getType()->getAs<clang::MemberPointerType>();
        const auto *prototype =
            to == nullptr
                ? nullptr
                : to->getPointeeType()->getAs<clang::FunctionProtoType>();
        const bool constant = prototype != nullptr && prototype->isConst();
        const bool changes =
            constant ? kinds.mutableOwners(type) : kinds.holdsOwners(type);
        const Value reached = deepen(flow, viewOf(flow, target));
        if (!constant) {
          llvm::SmallVector<const clang::Expr *, 4> given;
          for (const Call::Argument &argument : call.arguments)
            given.push_back(argument.expression);
          storesByMember(flow, target, type, given, call.at, spell(of, ast),
                         /*forwards=*/false, call);
        }
        if (changes && !constant)
          owners(target, call.at, spell(of, ast), nullptr, of, type);
        if (changes)
          invalidate(flow, target, Ends::Into, End::Why::Changed, call.at,
                     nullptr);
        invalidate(flow, reached, Ends::Into, End::Why::Reached, call.at,
                   nullptr, of);
      }
    if (call.callee != nullptr && isLibrary(*call.callee))
      runsMember(flow, call);
    // RFC 0053 §1, §4: a library object that holds a callable (a range
    // adaptor, `std::views::transform`'s view and its iterators) runs it
    // when a library call is given it or is called on it.
    // (Access to an element, which has a `const` twin, runs nothing: a
    // vector of lambdas gives one, an adaptor's iterator runs it.)
    if (call.callee != nullptr && isLibrary(*call.callee)) {
      if (call.object != nullptr && !CxxKinds::anyCallable(objectType(call)) &&
          (call.method == nullptr || !kinds.accessor(*call.method)) &&
          holdsCallable(objectType(call), /*stored=*/false))
        steps(flow, call, *call.object);
      // (Iterators and containers are compared without a call of what the
      // container holds.)
      for (const Call::Argument &argument : call.arguments)
        if (!comparison(call.callee->getOverloadedOperator()) &&
            !CxxKinds::anyCallable(argument.expression->getType()) &&
            holdsCallable(argument.expression->getType(), /*stored=*/false) &&
            !keeps(argument.parameter) &&
            (argument.parameter == nullptr ||
             !CxxKinds::accessorParameter(*argument.parameter)))
          steps(flow, call, *argument.expression);
    }
    // §5.3: a local that keeps lambdas the function sees.
    // (A container of callables of the library runs none of them.)
    if (call.method == nullptr || !isLibrary(*call.method) ||
        !keepsCallables(objectType(call)) ||
        call.method->getOverloadedOperator() == clang::OO_Call)
      for (const clang::LambdaExpr *lambda : keptAt(flow, call.object)) {
        storesViews(flow, *lambda, call, call.object);
        invalidate(flow, lambdaObjects(flow, *lambda), Ends::Into,
                   End::Why::Runs, call.at, call.callee, lambda);
      }
    // A callable the callee keeps captures nothing (§5.3); the library's
    // callable made from one wraps it, and runs it when it is called.
    if (llvm::isa_and_nonnull<clang::CXXConstructorDecl>(call.callee) &&
        isLibrary(*call.callee) &&
        kinds.erased(llvm::cast<clang::CXXConstructorDecl>(call.callee)
                         ->getFunctionObjectParameterType()))
      return;
    // A copy or a move of a callable runs nothing. (Any other constructor
    // given one may call it, as a function may: RFC 0053 §1.)
    if (const auto *constructor =
            llvm::dyn_cast_or_null<clang::CXXConstructorDecl>(call.callee);
        constructor != nullptr && constructor->isCopyOrMoveConstructor())
      return;
    for (const Call::Argument &argument : call.arguments)
      if (CxxKinds::anyCallable(argument.expression->getType()) &&
          !keeps(argument.parameter) && !keepsArgument(call, argument) &&
          !swapsArgument(call, argument) &&
          ownSink(argument.expression) == nullptr)
        runs(flow, argument.expression, call);
    // §5.3: those in a local that is passed. (The library runs what it is
    // given itself, or gives it to a callable it is given.)
    const bool gives =
        call.callee == nullptr || !isLibrary(*call.callee) ||
        llvm::any_of(call.arguments, [](const Call::Argument &argument) {
          return CxxKinds::anyCallable(argument.expression->getType());
        });
    for (const Call::Argument &argument : call.arguments)
      if (gives && !keepsArgument(call, argument) &&
          !swapsArgument(call, argument)) {
        if (!CxxKinds::anyCallable(argument.expression->getType()) &&
            !replacesItself(flow, argument.expression, call.at))
          endsOthers(flow, argument.expression, call.at);
        for (const clang::LambdaExpr *lambda :
             keptAt(flow, argument.expression)) {
          storesViews(flow, *lambda, call, argument.expression);
          invalidate(flow, lambdaObjects(flow, *lambda), Ends::Into,
                     End::Why::Runs, call.at, call.callee, lambda);
        }
      }
    // Amendment 83: callables in what the call is given, or in its object.
    if (!mayCallHeld(call)) {
      if (call.object == nullptr || !isLibrary(*call.callee) ||
          !rangeOrIterator(objectType(call)) ||
          !callsElements(objectType(call)))
        return;
      const Value objects = points(flow, call.object);
      Value reached = viewOf(flow, objects);
      reached.add(keepersOf(objects));
      invalidate(flow, deepen(flow, reachedByOwn(std::move(reached))),
                 Ends::Into, End::Why::Runs, call.at, call.callee, call.object);
      return;
    }
    const auto held = [&](const clang::Expr *given) {
      if (!carriesCallables(given->getType()) ||
          kinds.ownsCallables(given->getType()))
        return;
      const Value reached = reachedIn(flow, given);
      if (!reached.loans.empty())
        invalidate(flow, reached, Ends::Into, End::Why::Runs, call.at,
                   call.callee, given);
    };
    if (call.object != nullptr)
      held(call.object);
    for (const Call::Argument &argument : call.arguments)
      held(argument.expression);
  }

  [[nodiscard]] static bool comparison(clang::OverloadedOperatorKind kind) {
    return kind == clang::OO_EqualEqual || kind == clang::OO_ExclaimEqual ||
           kind == clang::OO_Less || kind == clang::OO_Greater ||
           kind == clang::OO_LessEqual || kind == clang::OO_GreaterEqual ||
           kind == clang::OO_Spaceship;
  }

  /// A library class one of whose type arguments (or its enclosing
  /// class's, for an iterator) is a callable, or holds one. Not `stored`:
  /// one that it may call itself, as a range adaptor does its predicate, and a
  /// container, or a plain iterator or a span, does none of its elements.
  /// With `found`, the callables that it may call are listed there, and the
  /// ranges and iterators of the program that it uses; the answer is then only
  /// whether one of the library erases what it holds.
  [[nodiscard]] bool
  holdsCallable(clang::QualType type, bool stored = true, unsigned depth = 0,
                llvm::SmallVectorImpl<clang::QualType> *found = nullptr) {
    type = type.getNonReferenceType();
    if (type->isPointerType())
      type = type->getPointeeType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || depth > 8 || !isLibrary(*record))
      return false;
    if (kinds.erased(type) && CxxKinds::anyCallable(type))
      return true;
    const auto has = [&](llvm::StringRef member) {
      return record->hasDefinition() &&
             !record->lookup(&ast.Idents.get(member)).empty();
    };
    const bool stores =
        !stored && (has("allocator_type") || has("container_type"));
    if (!stored && !stores && viewsCallables(type) && !rangeView(type) &&
        !rangeIterator(type))
      return false;
    for (const clang::DeclContext *context = record; context != nullptr;
         context = context->getParent())
      if (const auto *specialization =
              llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(context);
          specialization != nullptr &&
          llvm::any_of(
              CxxKinds::typeArguments(*specialization),
              [&](clang::QualType argument) {
                // A lambda or a functor of the program; a
                // callable of the library only through what it
                // holds (`std::reference_wrapper<V>` has a call
                // operator for every `V`), or by erasing it. (A
                // deleter, a comparator or a hash with no state
                // holds no loan.)
                const clang::CXXRecordDecl *of = argument->getAsCXXRecordDecl();
                if (of != nullptr && of->hasDefinition() && !isLibrary(*of)) {
                  const bool calls = CxxKinds::anyCallable(argument);
                  if (found == nullptr)
                    return calls && !of->getDefinition()->isEmpty();
                  if (calls || stepped(*of->getDefinition()))
                    found->push_back(argument);
                  return false;
                }
                return !stores &&
                       holdsCallable(argument, stored, depth + 1, found);
              }))
        return true;
    return false;
  }

  /// A range or an iterator, by its members.
  [[nodiscard]] bool stepped(const clang::CXXRecordDecl &record) const {
    return !record.lookup(&ast.Idents.get("begin")).empty() ||
           !record
                .lookup(ast.DeclarationNames.getCXXOperatorName(clang::OO_Star))
                .empty();
  }

  /// RFC 0053, amendment 101: what the callables that an object of the
  /// library's `type` holds (a range adaptor, its iterator) may change when it
  /// is stepped: what they hold themselves (`[&rows](int) { rows.clear(); }`),
  /// and what they are given, or hold in what the library erased.
  struct Steps {
    bool held = false;
    bool given = false;
  };
  [[nodiscard]] Steps stepsOf(clang::QualType type) {
    llvm::SmallVector<clang::QualType, 4> found;
    Steps steps;
    steps.given = holdsCallable(type, /*stored=*/false, 0, &found);
    for (const clang::QualType each : found) {
      const llvm::SmallVector<const clang::FunctionDecl *, 4> calls =
          callOperators(*each->getAsCXXRecordDecl());
      steps.held |= !readsHeld(each, calls);
      steps.given |=
          calls.empty() ||
          llvm::any_of(calls, [&](const clang::FunctionDecl *call) {
            return llvm::any_of(call->parameters(),
                                [&](const clang::ParmVarDecl *parameter) {
                                  return !leavesGiven(parameter->getType());
                                });
          });
    }
    return steps;
  }

  [[nodiscard]] llvm::SmallVector<const clang::FunctionDecl *, 4>
  callOperators(const clang::CXXRecordDecl &record) const {
    llvm::SmallVector<const clang::FunctionDecl *, 4> calls;
    for (const clang::NamedDecl *each : record.getDefinition()->lookup(
             ast.DeclarationNames.getCXXOperatorName(clang::OO_Call)))
      if (const auto *generic =
              llvm::dyn_cast<clang::FunctionTemplateDecl>(each))
        calls.append(generic->spec_begin(), generic->spec_end());
      else if (const auto *call = llvm::dyn_cast<clang::FunctionDecl>(each))
        calls.push_back(call);
    return calls;
  }

  /// A call of `type`, a lambda or another class with `calls`, changes nothing
  /// that it holds: what it names is `const` or owns nothing, or it is a
  /// lambda whose body only reads.
  [[nodiscard]] bool
  readsHeld(clang::QualType type,
            llvm::ArrayRef<const clang::FunctionDecl *> calls) {
    if (calls.empty() || kinds.holdsErased(type) || kinds.mutableOwners(type) ||
        !llvm::all_of(calls, [](const clang::FunctionDecl *call) {
          const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(call);
          return method != nullptr && (method->isConst() || method->isStatic());
        }))
      return false;
    llvm::SmallVector<clang::QualType, 4> named;
    if (kinds.pointees(type, named, /*all=*/true) &&
        llvm::none_of(named,
                      [&](clang::QualType each) { return mayChange(each); }))
      return true;
    // (`[&](const Row &row) { return row.size() > least; }`)
    const clang::CXXRecordDecl *record =
        type->getAsCXXRecordDecl()->getDefinition();
    if (!record->isLambda() ||
        llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
          clang::QualType held = field->getType().getNonReferenceType();
          if (held->isPointerType())
            held = held->getPointeeType();
          if (kinds.holdsErased(held))
            return true;
          if (!CxxKinds::anyCallable(held))
            return false;
          // (Another it calls, `[f](int i) { return f(i); }`, or an object of
          // a class with a call operator, as itself: its type says it, unless
          // another class may have the call.)
          const clang::CXXRecordDecl *called = held->getAsCXXRecordDecl();
          return called == nullptr || !called->hasDefinition() ||
                 called->isPolymorphic() ||
                 !readsHeld(held, callOperators(*called));
        }))
      return false;
    if (kinds.callees == nullptr)
      kinds.callees = std::make_shared<CalleeFacts>();
    const auto [found, inserted] =
        kinds.callees->reads.try_emplace(record, false);
    if (!inserted)
      return found->second;
    const clang::DeclContext *context = record->getDeclContext();
    while (context != nullptr && !llvm::isa<clang::FunctionDecl>(context))
      context = context->getParent();
    const auto *within = llvm::dyn_cast_or_null<clang::FunctionDecl>(context);
    if (within == nullptr || !within->hasBody(within))
      return false;
    const bool reads =
        within == &function
            ? leavesCaptures(calls)
            : CxxFlow(ast, kinds, *within, *within->getBody(), nullptr, report)
                  .leavesCaptures(calls);
    return kinds.callees->reads[record] = reads;
  }

  /// The bodies of `calls`, lambdas' of this function, change nothing of it.
  [[nodiscard]] bool
  leavesCaptures(llvm::ArrayRef<const clang::FunctionDecl *> calls) {
    Changes changed;
    for (const clang::FunctionDecl *call : calls) {
      if (!call->hasBody())
        return false;
      lambdaChanges(call->getBody(), changed);
    }
    return changed.members.empty() && !changed.self && !changed.others &&
           llvm::none_of(
               changed.variables, [&](const clang::VarDecl *variable) {
                 return mayChange(variable->getType().getNonReferenceType());
               });
  }

  /// What a callable names as a `named` may be changed by a call of it.
  [[nodiscard]] bool mayChange(clang::QualType named) {
    return kinds.mutableOwners(named) || kinds.writesThrough(named) ||
           kinds.holdsErased(named) || CxxKinds::anyCallable(named) ||
           (!named.isConstQualified() && kinds.holdsOwners(named));
  }

  /// What is passed as a `type` stays as it is.
  [[nodiscard]] bool leavesGiven(clang::QualType type) {
    const clang::QualType given = type.getNonReferenceType();
    if (kinds.mutableOwners(given) || kinds.writesThrough(given) ||
        CxxKinds::anyCallable(given))
      return false;
    return !type->isReferenceType() || given.isConstQualified() ||
           (!kinds.holdsOwners(given) && !kinds.tracked(given));
  }

  /// The library's `given`, which holds callables, is stepped by `call`.
  void steps(Flow &flow, const Call &call, const clang::Expr &given) {
    const clang::QualType type = given.getType();
    const Steps steps = stepsOf(type);
    if (!steps.held && !steps.given)
      return;
    const Value reached = deepen(flow, points(flow, &given));
    if (steps.given)
      invalidate(flow, reached, Ends::Into, End::Why::Runs, call.at,
                 call.callee, &given);
    if (!steps.held)
      return;
    // (An iterator points into what the callables hold as into the range:
    // what they hold is not deeper in it.)
    Value held;
    held.through = reached.through;
    for (Loan loan : reached.loans) {
      if (rangeIterator(type)) {
        loan.root = loan.root.whole();
        loan.depth = 0;
        loan.deeper = false;
      }
      held.add(loan);
    }
    invalidate(flow, held, Ends::Into, End::Why::Runs, call.at, call.callee,
               &given, [&](const clang::VarDecl &variable) {
                 return !rangeOrIterator(typeOf(variable));
               });
  }

  /// How a callable is named in a message: a lambda written in place is
  /// "the lambda", anything else as it is spelled.
  [[nodiscard]] std::string callableName(const clang::Expr *expression) const {
    if (CxxKinds::lambdaIn(expression) != nullptr)
      return "the lambda";
    return spell(expression, ast);
  }

  /// Amendment 65: a library view (a `std::span`, an iterator) of callables
  /// is a borrow of where they are, and keeps none.
  [[nodiscard]] bool viewsCallables(clang::QualType type) {
    type = type.getNonReferenceType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    return record != nullptr && isLibrary(*record) && kinds.pureView(type) &&
           !CxxKinds::anyCallable(type);
  }

  /// A callable that erases what it holds (`std::function`), or a library
  /// container of them; a thread object runs what it is given (RFC 0046).
  [[nodiscard]] bool keepsCallables(clang::QualType type, unsigned depth = 0) {
    type = type.getNonReferenceType();
    if (viewsCallables(type))
      return false;
    if (callableType(type) && !type->getAsCXXRecordDecl()->isLambda())
      return true;
    const auto *specialization =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type->getAsCXXRecordDecl());
    return depth < 4 && specialization != nullptr &&
           isLibrary(*specialization) && !kinds.holdsThread(type) &&
           llvm::any_of(
               CxxKinds::typeArguments(*specialization),
               [&](clang::QualType argument) {
                 return keepsCallables(argument, depth + 1);
               });
  }

  /// `expression` names a parameter that is a reference to a callable.
  [[nodiscard]] bool receivedCallable(const clang::Expr *expression) const {
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(strip(expression)->IgnoreImpCasts());
    const auto *parameter =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::ParmVarDecl>(named->getDecl());
    return parameter != nullptr && ownLocal(*parameter) &&
           CxxKinds::anyCallable(parameter->getType()) &&
           parameter->getType()->isReferenceType();
  }

  /// A lambda, or a class with a call operator that erases
  /// (`std::function`).
  [[nodiscard]] bool callableType(clang::QualType type) {
    type = type.getNonReferenceType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr)
      return false;
    if (record->isLambda())
      return true;
    if (!kinds.erased(type))
      return false;
    record = record->getDefinition();
    return record != nullptr &&
           llvm::any_of(record->methods(), [](const clang::CXXMethodDecl *m) {
             return m->getOverloadedOperator() == clang::OO_Call;
           });
  }

  /// §7, received: a callable that a parameter was handed in a type that hides
  /// what it captured, which `where` would keep. Whether it was reported.
  bool keepsReceived(const Loan &loan, clang::SourceLocation at,
                     const std::string &where) {
    const auto *parameter =
        llvm::dyn_cast_or_null<clang::ParmVarDecl>(loan.root.variable());
    if (parameter == nullptr || !loan.root.beyond ||
        !kinds.erased(parameter->getType()) || !ownLocal(*parameter) ||
        viewsCallables(parameter->getType()) || keeps(parameter))
      return false;
    error(at, rule::Escape,
          where + " would keep " + nameOf(loan.root) +
              ", which may hold borrows of its caller's locals",
          parameter->getLocation(),
          "take the callable by value, which says it is kept, or declare the "
          "parameter WEAVEC_ESCAPES, so that callers pass a callable that "
          "captures by value");
    return true;
  }
  bool keepsReceived(const Value &held, clang::SourceLocation at,
                     const std::string &where) {
    return llvm::any_of(held.loans, [&](const Loan &loan) {
      return keepsReceived(loan, at, where);
    });
  }

  /// RFC 0052 §5.3 (D6): a callable that is kept (in a member, an element,
  /// a global or a `static`; by a parameter that keeps it) captures no
  /// reference, no `this` and no pointer or view. Whether it was reported.
  /// `into` is the keeper's own object, where a call on it stores what it
  /// is given: what points into the keeper itself (the position of
  /// `erase(it)` or `insert(it, f)`) brings it no borrow. `place` is the
  /// keeper as it is written.
  bool keptCallable(const Flow &flow, const clang::Expr *given,
                    clang::SourceLocation at, const std::string &keeper,
                    const Value *into = nullptr,
                    const clang::Expr *place = nullptr) {
    const clang::LambdaExpr *lambda = lambdaOf(given);
    if (lambda == nullptr) {
      // RFC 0053 §3 (D2): any other callable, by its loans: a binder, a
      // functor, a factory's result.
      if (given == nullptr)
        return false;
      const clang::Expr *source = strip(given);
      // A copy holds what the callable it copies does, but one of a
      // reference parameter, whose caller did not see it kept.
      if (const auto *copy = llvm::dyn_cast<clang::CXXConstructExpr>(source);
          copy != nullptr && copy->getNumArgs() == 1 &&
          copy->getConstructor()->isCopyOrMoveConstructor()) {
        const clang::Expr *copied =
            strip(copy->getArg(0)->IgnoreParenImpCasts());
        const clang::VarDecl *variable = movedName(copied);
        if (variable == nullptr || !ownLocal(*variable) ||
            !variable->getType()->isReferenceType())
          source = copied;
      }
      if (const auto *plain = llvm::dyn_cast<clang::CallExpr>(source);
          plain != nullptr && passesThrough(*plain))
        source = plain->getArg(0);
      source = source->IgnoreParenImpCasts();
      const bool named =
          llvm::isa<clang::DeclRefExpr, clang::MemberExpr>(source);
      // (The keeper copies the elements of a list, not the list.)
      const auto *list =
          llvm::dyn_cast<clang::CXXStdInitializerListExpr>(source);
      Value held;
      if (named)
        held = viewOf(flow, object(flow, source));
      else
        held = points(flow, list != nullptr ? list->getSubExpr() : given);
      if (named)
        held.add(keepersOf(object(flow, source)));
      if (settleOwn(flow, given, held))
        return true;
      // What a parameter or a member was handed is its giver's to check;
      // an owner shared by a `std::shared_ptr` is kept by it.
      const auto *const loan = llvm::find_if(held.loans, [&](const Loan &each) {
        const bool own =
            into != nullptr &&
            llvm::any_of(into->loans, [&](const Loan &object) {
              return each.root.same(object.root) && each.depth > object.depth;
            });
        if (each.root.except != nullptr)
          return into == nullptr || !staysInOwn(*into, each);
        return !own && !each.root.beyond &&
               each.root.kind != RootKind::Global &&
               (each.root.variable() == nullptr ||
                !CxxKinds::shared(
                    each.root.variable()->getType()->getAsCXXRecordDecl()));
      });
      if (loan == held.loans.end())
        return false;
      error(at, rule::Escape,
            spell(given, ast) + " is kept by " + keeper +
                " and holds a borrow of " + nameOf(loan->root),
            at,
            CxxKinds::keptFix(false, loan->root.variable() == nullptr
                                         ? std::string()
                                         : shownType(loan->root.variable()
                                                         ->getType()
                                                         .getNonReferenceType()
                                                         .getUnqualifiedType(),
                                                     ast)));
      return true;
    }
    // RFC 0053 amendment 83: one that captures the object it is kept in, with
    // which it ends.
    const clang::FieldDecl *inside = ownSink(given);
    const std::string what =
        kinds.keptCapture(*lambda, /*own=*/inside != nullptr);
    if (what.empty()) {
      // (Copies of callables that hold a borrow: `[f = other] { f(); }`.)
      for (const auto &[capture, copied] :
           llvm::zip(lambda->captures(), lambda->capture_inits()))
        if (capture.capturesVariable() &&
            capture.getCaptureKind() == clang::LCK_ByCopy &&
            copied != nullptr && kinds.holdsErased(copied->getType()) &&
            (keptCallable(flow, copied, at, keeper, into, place) ||
             keepsReceived(points(flow, copied), at, keeper)))
          return true;
      return inside != nullptr && changesOwn(*lambda, *inside);
    }
    const bool self = what == "'this'";
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
    const bool sharedClass = self && method != nullptr &&
                             CxxKinds::sharesFromThis(method->getParent());
    // (A table of them; a single callback is the class user's to give.)
    const bool own =
        self && !sharedClass && method != nullptr && into != nullptr &&
        !(llvm::isa<clang::MemberExpr>(place->IgnoreParenImpCasts()) &&
          CxxKinds::anyCallable(place->getType())) &&
        !into->loans.empty() && llvm::all_of(into->loans, [](const Loan &loan) {
          return loan.root.kind == RootKind::This && !loan.root.beyond;
        });
    const bool pins = self &&
                      kinds.keptCapture(*lambda, /*own=*/true).empty() &&
                      couldPin(given);
    if (pins) {
      error(at, rule::Escape,
            callableName(given) + " is kept by " + keeper + " and captures " +
                what,
            lambda->getBeginLoc(), kinds.pin(*thisClass(), at));
      return true;
    }
    error(at, rule::Escape,
          callableName(given) + " is kept by " + keeper + " and captures " +
              what,
          lambda->getBeginLoc(),
          own ? CxxKinds::ownTableFix(*method->getParent())
              : CxxKinds::keptFix(sharedClass,
                                  self && method != nullptr
                                      ? method->getParent()->getNameAsString()
                                      : std::string()));
    return true;
  }

  /// The locals of the function that hold views and that `target` names a
  /// place in keep the loans of `source`, which is stored there. (So does a
  /// pointer that a reference names: `const char *&at = p; at = s.data();`.)
  void keepWithin(Flow &flow, const Value &target, const Value &source) {
    for (const Loan &into : target.loans) {
      const clang::VarDecl *variable = into.root.variable();
      if (variable == nullptr || into.root.beyond || !localRoot(into.root) ||
          (CxxKinds::pointerLike(typeOf(*variable)) &&
           (typeOf(*variable)->isReferenceType() || into.depth != 0)) ||
          !(kinds.tracked(typeOf(*variable)) ||
            kinds.holdsErased(typeOf(*variable))))
        continue;
      Borrow &borrow = flow.borrows[variable];
      for (const Loan &loan : source.loans)
        if (loan.root.variable() != variable &&
            !llvm::is_contained(borrow.loans, loan))
          borrow.loans.push_back(loan);
    }
  }

  /// A borrow of what a moved pointer owns, and where the pointer went.
  struct Rehomed {
    const clang::VarDecl *borrow = nullptr;
    Loan loan;
  };

  /// Amendment 17: `method` of a container whose class is `type` moves its
  /// elements to other storage, or adds some, and destroys none.
  [[nodiscard]] bool onlyMoves(const clang::CXXMethodDecl &method,
                               clang::QualType type) {
    return CxxKinds::memberIs(method, type, "moves") &&
           kinds.movesPlainly(type);
  }

  /// A pointer of type `to` made from one of type `from` owns the same.
  [[nodiscard]] static bool takesOver(clang::QualType to,
                                      clang::QualType from) {
    return CxxKinds::apart(to) && CxxKinds::apart(from);
  }

  /// Where what `argument` of `call` moves is afterwards: in the local it
  /// initializes, the object it is assigned to, or the container it is an
  /// element of. Nothing, where the function does not see it.
  [[nodiscard]] Value destination(const Flow &flow, const Call &call,
                                  const clang::Expr &expression,
                                  const Call::Argument &argument) {
    const clang::QualType given = argument.expression->getType();
    const auto same = [&](clang::QualType to) {
      return CxxKinds::related(to, given) || takesOver(to, given);
    };
    if (llvm::isa<clang::CXXConstructExpr>(expression)) {
      if (!same(expression.getType()))
        return {};
      // (Converted to another pointer's type where it is given to a
      // container: `shapes.push_back(std::move(circle))`.)
      const clang::Expr *made = &expression;
      const clang::Stmt *parent = parents.getParent(made);
      while (llvm::isa_and_nonnull<
             clang::ImplicitCastExpr, clang::ExprWithCleanups,
             clang::CXXBindTemporaryExpr, clang::MaterializeTemporaryExpr,
             clang::ParenExpr>(parent)) {
        made = llvm::cast<clang::Expr>(parent);
        parent = parents.getParent(parent);
      }
      if (const auto *declaration =
              llvm::dyn_cast_or_null<clang::DeclStmt>(parent))
        for (const clang::Decl *each : declaration->decls())
          if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
              variable != nullptr && variable->getInit() == made &&
              variable->hasLocalStorage() &&
              !variable->getType()->isReferenceType())
            return at(*variable);
      const auto *outer =
          llvm::dyn_cast_or_null<clang::CXXMemberCallExpr>(parent);
      if (outer == nullptr)
        return {};
      const Call into = describe(*outer);
      for (const Call::Argument &each : into.arguments)
        if (each.expression == made)
          return element(flow, into, each);
      return {};
    }
    if (call.object == nullptr || call.method == nullptr)
      return {};
    if (call.method->getOverloadedOperator() == clang::OO_Equal)
      return same(pointerType(call)) ? objectOf(flow, call) : Value{};
    return element(flow, call, argument);
  }

  /// The elements of the container `call` makes `argument` one of.
  [[nodiscard]] Value element(const Flow &flow, const Call &call,
                              const Call::Argument &argument) {
    if (call.method == nullptr || call.object == nullptr ||
        !CxxKinds::memberIs(*call.method, pointerType(call), "takes"))
      return {};
    const auto *container =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            pointerType(call)->getAsCXXRecordDecl());
    if (container == nullptr)
      return {};
    const llvm::SmallVector<clang::QualType, 4> parts =
        CxxKinds::typeArguments(*container);
    const clang::QualType given = argument.expression->getType();
    if (parts.empty() ||
        !(CxxKinds::related(parts[0], given) || takesOver(parts[0], given)))
      return {};
    return objectOf(flow, call).inside();
  }

  /// Amendment 17: a borrow of what a pointer in the object at `place` owns
  /// is one of what it owns in `into`, where the object is moved to: the
  /// loans that go through one are taken off, and added again once the call
  /// has had its effects (`rehomed`).
  void rehome(Flow &flow, const Place &place, const Value &into,
              llvm::SmallVectorImpl<Rehomed> &rehomed) {
    const Loan from = rootOf(place).loans.front();
    if (!into.loans.empty() && rehomes(rootType(from.root)))
      follow(flow, from, into, /*whole=*/true, rehomed);
  }

  [[nodiscard]] bool rehomes(clang::QualType moved) {
    return !moved.isNull() && moved->getAsCXXRecordDecl() != nullptr &&
           isLibrary(*moved->getAsCXXRecordDecl()) && kinds.movesPlainly(moved);
  }

  /// Whether all that is borrowed through a pointer in the object at `from` is
  /// so in `into`. If `from` is not the `whole` of what the name says (an
  /// element, of which it may be another), it stays borrowed there too.
  static bool follow(Flow &flow, const Loan &from, const Value &into,
                     bool whole, llvm::SmallVectorImpl<Rehomed> &rehomed) {
    bool all = true;
    for (auto &[variable, borrow] : flow.borrows) {
      if (borrow.end.why != End::Why::None)
        continue;
      Loans kept;
      for (const Loan &loan : borrow.loans) {
        const bool through =
            loan.root.same(from.root) && loan.apartBelow(from.depth, 1);
        const bool fits =
            through && llvm::all_of(into.loans, [&](const Loan &to) {
              return to.depth + loan.depth - from.depth <= Loan::Deepest;
            });
        all &= fits || !through;
        if (!fits || !whole)
          kept.push_back(loan);
        if (!fits)
          continue;
        for (const Loan &to : into.loans)
          rehomed.push_back(
              {.borrow = variable,
               .loan = {.root = to.root,
                        .depth = to.depth + loan.depth - from.depth,
                        .apart = static_cast<std::uint8_t>(
                            to.apart | (static_cast<unsigned>(loan.apart) >>
                                        (from.depth + 1) << (to.depth + 1)))}});
      }
      borrow.loans = std::move(kept);
    }
    return all;
  }

  void call(Flow &flow, const clang::Expr *expression) {
    llvm::SmallVector<Rehomed, 2> rehomed;
    effects(flow, expression, rehomed);
    for (const Rehomed &each : rehomed) {
      const auto found = flow.borrows.find(each.borrow);
      if (found != flow.borrows.end() &&
          !llvm::is_contained(found->second.loans, each.loan))
        found->second.loans.push_back(each.loan);
    }
  }

  void effects(Flow &flow, const clang::Expr *expression,
               llvm::SmallVectorImpl<Rehomed> &rehomed) {
    if (const auto *plain = llvm::dyn_cast<clang::CallExpr>(expression);
        plain != nullptr && passesThrough(*plain))
      return;
    const Call call = describe(*expression);
    if (kinds.threadRules)
      threads(flow, call, *expression);
    // RFC 0052 §5: what a thread start gives a thread is RFC 0046's.
    const bool starts = kinds.startOf(*expression).has_value();
    // (What the lambdas it runs had captured, before they store more there.)
    std::optional<Flow> before;
    if (!starts &&
        ((call.object != nullptr && !lambdasOf(call.object).empty()) ||
         llvm::any_of(call.arguments, [&](const Call::Argument &argument) {
           return !lambdasOf(argument.expression).empty();
         })))
      before = flow;
    if (!starts)
      closures(flow, call, *expression);
    const bool constructs = llvm::isa<clang::CXXConstructExpr>(expression);
    const bool assigns =
        call.method != nullptr &&
        (call.method->getOverloadedOperator() == clang::OO_Equal ||
         CxxKinds::resets(*call.method,
                          call.object != nullptr
                              ? call.object->IgnoreParenImpCasts()->getType()
                              : clang::QualType()));
    // Everything is evaluated before anything is changed.
    Value target;
    bool targetChanges = false;
    if (call.object != nullptr) {
      target = objectOf(flow, call);
      targetChanges = changing(call) && kinds.holdsOwners(objectType(call));
    }
    const std::optional<MemberFacts> facts =
        targetChanges ? factsOf(call) : std::nullopt;
    if (facts.has_value() && facts->changes.empty())
      targetChanges = false;
    Value taken;
    for (const Call::Argument &argument : call.arguments)
      // (Of a parameter taken by value `stored` does not say that what it owns
      // is kept.)
      // (Of a view taken by reference, `void exec(Writer &)`, and a lambda, the
      // body says it.)
      if (!onlyLent(call, argument) &&
          (argument.parameter == nullptr ||
           !argument.parameter->getType()->isReferenceType() ||
           !(CxxKinds::anyLambda(argument.expression->getType()) ||
             kinds.pureView(argument.expression->getType())) ||
           !lentByBody(call, argument)))
        taken.add(stored(flow, argument, &call));
    // (A local that writes through what it holds, `Adds to{&words_}`, may
    // store what it is given there.)
    // (`map.find(name)` finds it, whatever the elements lead to.)
    if (call.object != nullptr && kinds.writesThrough(objectType(call)) &&
        (call.method == nullptr || changing(call) || !isLibrary(*call.method) ||
         CxxKinds::anyCallable(objectType(call))))
      noteStored(taken, call.at, &target);
    // RFC 0053 §5: an assignment of a library object of references (a
    // `std::tuple<V &>`, `std::tie`'s) changes what they refer to; a call
    // that runs a destructor the program wrote (`reset` of an optional of
    // a view) reaches what the object's views point to. (Read before the
    // assignment rebinds the object.)
    Value referred;
    if (call.object != nullptr && call.method != nullptr &&
        isLibrary(*call.method) &&
        ((assigns && referencesIn(objectType(call))) ||
         (changing(call) &&
          (CxxKinds::libraryOwner(call.method->getParent())
               ? makesElement(call)
               : kinds.runsProgram(objectType(call))) &&
          !kinds.onlySteps(objectType(call)))))
      referred = deepen(flow, viewOf(flow, target));
    bool conflicts =
        alias(flow, call, call.object != nullptr ? &target : nullptr,
              targetChanges || throughMember(call), starts, facts, before);
    const std::optional<Call> passes = starts ? std::nullopt : passedOn(call);
    const Value passesObject = passes.has_value() && passes->object != nullptr
                                   ? objectOf(flow, *passes)
                                   : Value{};
    if (!conflicts && passes.has_value())
      conflicts = alias(flow, *passes,
                        passes->object != nullptr ? &passesObject : nullptr,
                        throughMember(*passes), starts, std::nullopt, before);
    // (What was just reported, a loop that keeps a callback that names it, is
    // not reported again where the loop is used.)
    const auto alreadySaid = [&](const Loan &loan) {
      return conflicts && llvm::any_of(target.loans, [&](const Loan &object) {
               return loan.root.overlaps(object.root);
             });
    };
    llvm::erase_if(taken.loans, alreadySaid);
    endCharacters(flow, call,
                  targetChanges && (target.reference || target.shared ||
                                    throughShared(target, call.object)));

    // §5: moves.
    for (const Call::Argument &argument : call.arguments) {
      if (!takes(argument.parameter))
        continue;
      if (const std::optional<Place> place = movedFrom(argument.expression)) {
        rehome(flow, *place, destination(flow, call, *expression, argument),
               rehomed);
        move(flow, *place, argument.expression->getExprLoc());
      } else {
        movesPart(flow, argument.expression,
                  destination(flow, call, *expression, argument), rehomed);
      }
    }
    consumes(flow, call);
    closes(flow, call);

    // RFC 0052 §5.3: a callable stored in what erases its contents (a
    // `std::function`, a container of them) is kept.
    bool keptReported = false;
    if (call.object != nullptr && call.method != nullptr &&
        !call.method->isConst() && keepsCallables(objectType(call))) {
      const clang::VarDecl *local = localKeeper(flow, target);
      for (const Call::Argument &argument : call.arguments)
        if (local != nullptr)
          keepLambdas(flow, *local, argument.expression);
        else
          keptReported |= keptCallable(
              flow, argument.expression, argument.expression->getExprLoc(),
              spell(call.object, ast), &target, call.object);
    }
    storesThrough(flow, call);
    // §7: a view that is assigned, or that may store what it is passed.
    const clang::VarDecl *view =
        call.object != nullptr ? viewLocal(call.object) : nullptr;
    // A member of a local view that is assigned or changed: the local
    // takes the borrows too.
    const clang::VarDecl *holder = call.object != nullptr && view == nullptr
                                       ? memberOfLocal(call.object)
                                       : nullptr;
    if (holder != nullptr && changing(call) && !taken.loans.empty() &&
        kinds.tracked(objectType(call))) {
      Borrow &borrow = flow.borrows[holder];
      for (const Loan &loan : taken.loans)
        if (!llvm::is_contained(borrow.loans, loan))
          borrow.loans.push_back(loan);
      intoCapture(*holder, taken, call.at);
    }
    // A view of a range that keeps the position its `begin()` found holds a
    // borrow of what the range owns from then on.
    if (call.object != nullptr && call.method != nullptr &&
        !call.method->isConst() && !assigns && rangeView(objectType(call)) &&
        kinds.cachesPosition(objectType(call)))
      for (const Loan &loan : objectOf(flow, call).loans)
        if (const clang::VarDecl *cached = loan.root.variable();
            cached != nullptr && !loan.root.beyond && loan.depth == 0 &&
            flow.borrows.contains(cached)) {
          Value found;
          found.loans = uncached(flow.borrows[cached].loans);
          for (const Loan &inner : found.inside().loans)
            if (!llvm::is_contained(flow.borrows[cached].loans, inner))
              flow.borrows[cached].loans.push_back(inner);
        }
    // So does a local container, through a reference or an iterator into it
    // (`views["a"] = s`).
    if (call.object != nullptr && view == nullptr && holder == nullptr &&
        changing(call) && kinds.tracked(objectType(call)))
      keepWithin(flow, target, taken);
    if (assigns && call.object != nullptr) {
      if (const std::optional<Place> place = placeOf(call.object))
        unmove(flow, *place);
      if (view != nullptr) {
        intoCapture(*view, taken, call.at);
        Borrow &borrow = flow.borrows[view];
        borrow = {.loans = taken.loans,
                  .reference = taken.reference,
                  .shared = taken.shared,
                  .end = {}};
      } else if (const clang::VarDecl *keeper = ownObject(call.object);
                 keeper != nullptr && call.arguments.size() == 1 &&
                 !kinds.tracked(keeper->getType())) {
        // RFC 0053 §5: a local assigned what keeps a borrow (a shared
        // pointer the aliasing constructor made) holds that borrow, and
        // no longer the one it held.
        const clang::Expr *given = strip(call.arguments[0].expression);
        if (const auto *temporary =
                llvm::dyn_cast_or_null<clang::MaterializeTemporaryExpr>(given))
          given = temporary->getSubExpr();
        const Value kept = keptBy(flow, given);
        if (!kept.loans.empty())
          flow.borrows[keeper] = {.loans = kept.loans, .end = {}};
        else if (const auto found = flow.borrows.find(keeper);
                 found != flow.borrows.end() && !found->second.loans.empty())
          flow.borrows.erase(found);
      }
    } else if (view != nullptr && changing(call)) {
      intoCapture(*view, taken, call.at);
      Borrow &borrow = flow.borrows[view];
      for (const Loan &loan : taken.loans)
        if (!llvm::is_contained(borrow.loans, loan))
          borrow.loans.push_back(loan);
    }
    // (What a parameter that keeps its argument stores is reported as kept
    // by the callee, below.)
    const bool keptByCallee =
        llvm::any_of(call.arguments, [&](const Call::Argument &argument) {
          return keeps(argument.parameter) &&
                 (argument.expression->getType()->isPointerType() ||
                  kinds.tracked(argument.expression->getType()));
        });
    const bool itself =
        call.object != nullptr && changing(call) && !keptReported &&
        !keptByCallee && kinds.tracked(objectType(call)) &&
        (viewOrErased(objectType(call)) || onlyPolymorphic(objectType(call))) &&
        pointsIntoItself(target, taken, objectType(call), call.at,
                         spell(call.object, ast));
    if (call.object != nullptr && view == nullptr && changing(call) &&
        !keptReported && !keptByCallee && !itself &&
        kinds.tracked(objectType(call)) && outside(target)) {
      keepsGiven(flow, target, taken, objectType(call));
      if (global(call.object) && !taken.loans.empty())
        error(call.at, rule::Escape,
              "a borrow is stored in the global " + spell(call.object, ast) +
                  ", which outlives every function",
              call.at,
              "keep in a global only what owns its data (a 'std::string', "
              "not a 'std::string_view')");
      else
        // RFC 0052 §6: a class that borrows only through raw pointer
        // members keeps references (RFC 0044 §8), stored as a pointer is.
        storedOutside(
            target, taken, call.at, spell(call.object, ast),
            /*viewTarget=*/viewOrErased(objectType(call)) ||
                onlyPolymorphic(objectType(call)),
            objectType(call), lentFix(call), /*pointer=*/
            !makesOfProgram(objectType(call)) &&
                llvm::all_of(call.arguments, [](const auto &argument) {
                  const clang::QualType given = argument.expression->getType();
                  return given->isPointerType() || given->isArithmeticType();
                }));
    }
    // §7, received: a callable of a reference parameter kept inside a class
    // of the program (`entries.push_back({1, task})`).
    if (call.object != nullptr && view == nullptr && changing(call) &&
        !keptReported && !keptByCallee && !kinds.tracked(objectType(call)) &&
        kinds.holdsErased(objectType(call))) {
      Value lent;
      bool stops = false;
      for (const Call::Argument &argument : call.arguments) {
        Value given = lentCallables(flow, argument.expression);
        // (An element of the container's own, or where it is, `erase(it)`,
        // brings it nothing.)
        llvm::erase_if(given.loans, [&](const Loan &loan) {
          return llvm::any_of(target.loans, [&](const Loan &object) {
            return loan.root.except == nullptr && !loan.root.beyond &&
                   loan.root.same(object.root) && loan.depth > object.depth;
          });
        });
        stops |= settleOwn(flow, argument.expression, given);
        if (stops)
          break;
        lent.add(given);
        noteLent(flow, argument.expression, &target);
      }
      if (stops)
        lent = {};
      // (What a function of the program keeps, its parameters say.)
      if (call.callee == nullptr ||
          !(isLibrary(*call.callee) || call.callee->isDefaulted()))
        llvm::erase_if(lent.loans,
                       [](const Loan &loan) { return !loan.root.beyond; });
      if (outside(target))
        storeCallables(target, lent, call.at, spell(call.object, ast),
                       objectType(call));
      // (A local that holds them ends with what they hold.)
      for (const Loan &into : target.loans)
        if (const clang::VarDecl *local = into.root.variable();
            local != nullptr && localRoot(into.root))
          for (const Loan &loan : lent.loans)
            if (Borrow &borrow = flow.borrows[local->getCanonicalDecl()];
                loan.root.variable() != local &&
                !llvm::is_contained(borrow.loans, loan))
              borrow.loans.push_back(loan);
    }
    mixesOwn(flow, call);
    mixesHeld(flow, call);
    otherPosition(flow, call);
    // RFC 0045 §7: a pointer kept by a container that outlives the call.
    if (call.object != nullptr && changing(call) && outside(target))
      for (const Call::Argument &argument : call.arguments)
        if (argument.expression->getType()->isPointerType())
          // (A pointer passed by reference is a temporary bound to it.)
          switchingStore(pointee(flow, argument.expression->IgnoreImplicit()),
                         argument.expression->getExprLoc(),
                         spell(call.object, ast),
                         argument.expression->getType()->getPointeeType());

    // RFC 0053 §7 (D7): a `const` member function of a class with
    // `mutable` owners may change them: the caller's borrows into its
    // object end (`owner-path` is not asked of it).
    if (call.object != nullptr && call.method != nullptr &&
        call.method->isConst() && !call.method->isStatic() &&
        kinds.mutableOwners(objectType(call)) && !runsNoElement(call)) {
      // (What runs callables that captured the object, its body says.)
      const std::optional<MemberFacts> own =
          runsOwn(call) ? factsOf(call) : std::nullopt;
      if (own.has_value()) {
        for (const MemberFacts::Change &change : own->changes)
          changeObject(flow, placed(target, change.object), change.ends, call,
                       change.type);
      } else {
        changeObject(flow, target, Ends::Into, call, objectType(call));
      }
      if (runsOwn(call) && (target.reference || target.shared) &&
          (!own.has_value() || !own->changes.empty()))
        owners(target, call.at, spell(call.object, ast), call.method,
               call.object, objectType(call));
    }
    // §6, rule 2: the object of a member function that is not const and
    // not an accessor.
    if (targetChanges) {
      const Value own = memberItself(call, target);
      // RFC 0043 §9: a global is assigned as a whole, moved out and back.
      if (!(assigns && global(call.object)))
        owners(target, call.at, spell(call.object, ast), call.method,
               call.object, objectType(call));
      const bool rehashes =
          CxxKinds::memberIs(*call.method, pointerType(call), "rehashes");
      if (facts.has_value()) {
        for (const MemberFacts::Change &change : facts->changes)
          changeObject(flow, placed(own, change.object), change.ends, call,
                       change.type);
      } else if (rehashes ||
                 CxxKinds::memberIs(*call.method, pointerType(call), "adds")) {
        invalidate(flow, own, rehashes ? Ends::Iterators : Ends::Nothing,
                   End::Why::Changed, call.at, call.method, nullptr, nullptr,
                   objectType(call));
      } else if (!knownEmpty(call, *expression)) {
        changeObject(flow, own,
                     onlyMoves(*call.method, pointerType(call)) ? Ends::Elements
                                                                : Ends::Into,
                     call, objectType(call));
      }
    }
    if (!referred.loans.empty())
      invalidate(flow, referred, Ends::Into, End::Why::Changed, call.at,
                 call.method);
    mayFill(flow, call, target);
    empties(flow, call, target);
    // An iterator that adds what it is given to a container, assigned or
    // passed to an algorithm, changes the container it was made from.
    if (call.callee != nullptr && isLibrary(*call.callee)) {
      if (assigns && inserts(objectType(call)))
        insert(flow, call, *call.object, call.object);
      else if (!constructs)
        for (const Call::Argument &argument : call.arguments)
          if (inserts(argument.expression->getType()))
            insert(flow, call, *argument.expression, argument.expression);
    }
    lendsCallables(flow, call);
    // Amendment 99: a member function that the library calls changes its
    // object.
    if (passes.has_value() && throughMember(*passes)) {
      if (!passes->type->isConst())
        owners(passesObject, call.at, spell(passes->object, ast), call.callee,
               passes->object, objectType(*passes));
      invalidate(flow, passesObject, Ends::Into, End::Why::Called, call.at,
                 call.callee, nullptr, nullptr, objectType(*passes));
    }
    // §6, rule 3: what a call may change through its parameters.
    for (const Call::Argument &argument : call.arguments) {
      const clang::Expr *given = argument.expression;
      if (!(given->getType()->isPointerType() ||
            kinds.tracked(given->getType())) ||
          !keeps(argument.parameter)) {
        // Nothing is kept, but the callable in an object a function of the
        // program takes by value (`add({1, task})`), as one itself is.
        if (call.callee != nullptr && argument.parameter != nullptr &&
            !isLibrary(*call.callee) &&
            !argument.parameter->getType()->isReferenceType() &&
            !kinds.tracked(given->getType()) &&
            !(constructs && declaresLocal(expression))) {
          const clang::VarDecl *keeper =
              call.object != nullptr && CxxKinds::anyLambda(objectType(call))
                  ? nullptr
                  : keeperOf(flow, call, target);
          noteLent(flow, given);
          Value lent = lentCallables(flow, given);
          // (A local that keeps it holds its borrows, as below.)
          if (keeper != nullptr && !kinds.tracked(typeOf(*keeper))) {
            Borrow &borrow = flow.borrows[keeper];
            for (const Loan &loan : lent.loans)
              if (loan.root.variable() != keeper &&
                  !llvm::is_contained(borrow.loans, loan))
                borrow.loans.push_back(loan);
            keepLambdas(flow, *keeper, given);
          } else if (call.object != nullptr &&
                     CxxKinds::anyLambda(objectType(call)) &&
                     !lambdasOf(call.object).empty()) {
            lentToLambda(flow, call, lent, *given);
          } else if (!settleOwn(flow, given, lent)) {
            storeCallables({}, lent, given->getExprLoc(),
                           "what " + called(call.callee) + " keeps",
                           given->getType());
          }
        }
      } else if (const clang::VarDecl *keeper = keeperOf(flow, call, target)) {
        // A local that keeps what it is passed holds its borrows.
        Borrow &borrow = flow.borrows[keeper];
        for (const Loan &loan : stored(flow, argument).loans)
          if (!llvm::is_contained(borrow.loans, loan) && !alreadySaid(loan))
            borrow.loans.push_back(loan);
        if (!conflicts)
          keepLambda(keeper, given);
      } else if (constructs && declaresLocal(expression)) {
        // RFC 0052 §5.3: a local made with a callable it keeps keeps one
        // the function sees.
        keepLambda(declaredBy(expression), given);
      } else if (sends(argument.parameter) ||
                 !keepsCallables(argument.parameter->getType()) ||
                 !keptCallable(flow, given, given->getExprLoc(),
                               "what " + called(call.callee) + " keeps")) {
        // RFC 0052 §5.3: a kept callable is reported as one, else as a view.
        if (given->getType()->isPointerType())
          switchingStore(stored(flow, argument), given->getExprLoc(),
                         "what " + called(call.callee) + " keeps",
                         given->getType()->getPointeeType());
        const Value source = stored(flow, argument);
        if (call.object != nullptr && !given->getType()->isPointerType() &&
            hasAnnotation(annotationsOf(argument.parameter->getType(), ast),
                          EscapesAnnotation) &&
            pointsIntoItself(target, source, objectType(call), call.at,
                             spell(call.object, ast)))
          continue;
        storedOutside(
            {}, source, given->getExprLoc(),
            "what " + called(call.callee) + " keeps",
            /*viewTarget=*/!given->getType()->isPointerType(), given->getType(),
            !CxxKinds::anyCallable(given->getType())
                ? ""
                : "capture by value what the callable needs ('[count]', "
                  "'[p = std::move(p)]', a 'std::shared_ptr'); a callee that "
                  "only calls it takes it by reference to const");
      }
      // §7: a view passed where the callee may store the other borrows;
      // RFC 0053 §5: one the callee may assign, owners or not (an out
      // parameter of a `std::optional` of a reference wrapper).
      outInto(flow, call, argument);
      const Change change = passes.has_value()
                                ? changedWithin(call, *passes, argument)
                                : changedBy(call, argument);
      if (change == Change::Nothing || movedFrom(given).has_value())
        continue;
      Value objects = given->getType()->isPointerType() ? pointee(flow, given)
                                                        : object(flow, given);
      if (change == Change::Elements) {
        const llvm::SmallVector<const clang::VarDecl *, 2> through =
            objects.through;
        objects = objects.inside();
        objects.through = through;
      }
      // RFC 0053 §7 (D7): what is changed only through a `mutable` member
      // ends the caller's borrows, and asks nothing of `owner-path`.
      if (!argument.parameter->getType()->getPointeeType().isConstQualified())
        owners(objects, given->getExprLoc(), spell(given, ast), call.callee,
               given, argument.parameter->getType()->getPointeeType());
      Ends ends = Ends::Into;
      if (standardFunction(call, "moves") &&
          kinds.movesPlainly(given->getType()))
        ends = change == Change::Elements ? Ends::Itself : Ends::Elements;
      const clang::QualType place = given->getType()->isPointerType()
                                        ? given->getType()->getPointeeType()
                                        : given->getType();
      invalidate(
          flow, objects, ends, End::Why::Called, call.at, call.callee, nullptr,
          [&](const clang::VarDecl &variable) {
            const auto held = flow.borrows.find(&variable);
            return held == flow.borrows.end() ||
                   !llvm::all_of(held->second.loans, [&](const Loan &theirs) {
                     return llvm::all_of(objects.loans, [&](const Loan &mine) {
                       return !theirs.root.overlaps(mine.root) ||
                              leavesMember(call, argument.parameter, place,
                                           mine, theirs);
                     });
                   });
          },
          change == Change::Elements ? clang::QualType() : place);
    }
    // RFC 0052 §4.1 (D4): a view a function of the program is given may
    // change what it points to, whatever the view's own `const`; so may a
    // member function of the program's own view class, through its
    // object. The library's functions are trusted with what their
    // specification allows (X-A4).
    // RFC 0053 §4 (D3): but a library function given a callable, or the
    // library's callable itself, calls it with the rest.
    const bool givenCallable =
        llvm::any_of(call.arguments,
                     [](const Call::Argument &argument) {
                       const clang::QualType given =
                           argument.expression->getType();
                       return CxxKinds::anyCallable(given) ||
                              given->isFunctionPointerType() ||
                              given->isFunctionType();
                     }) ||
        (call.method != nullptr && call.object != nullptr &&
         call.method->getOverloadedOperator() == clang::OO_Call &&
         !standardFunction(call, "reaches") &&
         CxxKinds::anyCallable(objectType(call)));
    // RFC 0053 §7 (D6): a call of a function of the program may change any
    // global: a function or constructor it wrote, a call through a pointer
    // to a function, a library function that is given a callable or makes,
    // copies or destroys objects whose class the program wrote.
    const bool program =
        call.callee == nullptr
            ? !constructs
            : !onlyCopies(*call.callee) &&
                  (!isLibrary(*call.callee) || givenCallable ||
                   rangeOfProgram(call) ||
                   (!onlyReaches(call) && !onlyMovesObjects(call) &&
                    ((call.object != nullptr &&
                      kinds.runsProgram(objectType(call))) ||
                     llvm::any_of(call.arguments, [&](const Call::Argument &a) {
                       const clang::QualType given = a.expression->getType();
                       return kinds.runsProgram(given) ||
                              (changesElements(call) &&
                               kinds.leadsToProgram(given));
                     }))));
    const bool changes =
        program && (call.callee == nullptr || !onlyLooks(*call.callee));
    if (changes)
      changesGlobals(flow, call.at, call.callee);
    if (emit)
      waitsFor(flow, call, changes);
    const bool made = constructorChanges(call, constructs);
    const bool runsViews = !constructs && mayRunNamed(call);
    if (observed != nullptr && !observed->runs &&
        (made || runsViews || (!constructs && runsHeld(call))))
      observed->runs = true;
    if (constructs && !made)
      return;
    if (!constructs) {
      fillsViews(flow, call);
      elements(flow, call);
    }
    // Amendment 121: an assignment that the compiler wrote reaches nothing
    // through what it copies.
    if (!made && !constructs && call.callee != nullptr &&
        onlyCopies(*call.callee))
      return;
    if (call.callee != nullptr && isLibrary(*call.callee) && !made &&
        (!givenCallable || onlyMakesView(call) ||
         (algorithm(call) && passesConst(call))))
      return;
    for (const Call::Argument &argument : call.arguments)
      if (writable(argument.expression->getType()) &&
          (made || !onlyPolymorphic(argument.expression->getType()) ||
           !leavesGiven(call)))
        reachedThrough(
            flow,
            deepen(flow,
                   onlyPolymorphic(argument.expression->getType()) &&
                           !(constructs && argument.expression->isPRValue())
                       ? known(flow, argument.expression)
                       : points(flow, argument.expression)),
            argument.expression->getType(), call, argument.expression);
      else if (runsViews)
        invalidate(flow, deepen(flow, namedObjects(flow, argument.expression)),
                   Ends::Into, End::Why::Object, call.at, call.callee,
                   argument.expression);
    if (runsViews && call.object != nullptr)
      invalidate(flow, deepen(flow, namedObjects(flow, call.object)),
                 Ends::Into, End::Why::Object, call.at, call.callee,
                 call.object);
    if (writesThroughObject(call) && !leavesHeld(call) &&
        !leavesPointees(call)) {
      Value reached;
      if (llvm::isa<clang::CXXThisExpr>(call.object->IgnoreParenImpCasts())) {
        // (Amendment 118: `const` or not, what its reference members name.)
        if (!onlyPolymorphic(objectType(call)))
          reached.add(
              {.root = {.kind = RootKind::This, .beyond = true}, .depth = 0});
      } else {
        reached = deepen(flow, onlyPolymorphic(objectType(call))
                                   ? known(flow, call.object)
                                   : viewOf(flow, objectOf(flow, call)));
      }
      // (A virtual call names the object it reaches through.)
      reachedThrough(flow, reached, objectType(call), call,
                     call.method->isVirtual() ? call.object : nullptr);
    }
  }

  /// `call` may change what it reaches through a view (or a polymorphic object)
  /// of type `view`, `reached`: a borrow ends if an object that the view leads
  /// to may own what the borrow points to. Amendment 107: of an object that the
  /// function was handed it knows no more than its class says; what it was made
  /// from is the caller's to keep apart (`alias`).
  void reachedThrough(Flow &flow, const Value &reached, clang::QualType view,
                      const Call &call, const clang::Expr *with) {
    // (Through a pointer kept in memory: what it names is not known here.)
    if (observed != nullptr && reached.reference)
      observed->changesGiven = observed->changesHeld = true;
    for (const bool beyond : {false, true}) {
      Value part = reached;
      llvm::erase_if(part.loans, [&](const Loan &loan) {
        return loan.root.beyond != beyond;
      });
      if (!part.loans.empty())
        invalidate(flow, part, Ends::Into, End::Why::Reached, call.at,
                   call.callee, with, [&](const clang::VarDecl &borrow) {
                     return kinds.endsThrough(view, borrow.getType(), beyond);
                   });
    }
  }

  /// The table's row says an object of the class adds what it is assigned
  /// to the container it was made from (`std::back_insert_iterator`).
  [[nodiscard]] static bool inserts(clang::QualType type) {
    return CxxKinds::tableIs(type, "inserts");
  }

  /// `call` adds elements through the inserter `through`, made from any of
  /// its other arguments.
  void insert(Flow &flow, const Call &call, const clang::Expr &through,
              const clang::Expr *with) {
    Value into = points(flow, &through);
    into.through.clear();
    const clang::QualType container = insertedInto(through.getType());
    // (The type of its elements: what it is made of first.)
    const auto *of =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            container.isNull() ? nullptr : container->getAsCXXRecordDecl());
    const llvm::SmallVector<clang::QualType, 4> parts =
        of == nullptr ? llvm::SmallVector<clang::QualType, 4>()
                      : CxxKinds::typeArguments(*of);
    Value source;
    for (const Call::Argument &argument : call.arguments) {
      const clang::QualType given = argument.expression->getType();
      if (argument.expression == &through || inserts(given))
        continue;
      // Amendment 67: views copied from a range (`copy(w.begin(), w.end(),
      // back_inserter(v))`) point where the elements do, not into the range.
      if (llvm::SmallVector<clang::QualType, 4> from;
          !parts.empty() && kinds.pureView(parts.front()) &&
          (given->isPointerType() || kinds.pureView(given)) &&
          kinds.pointsTo(given, from) && !from.empty() &&
          clang::ASTContext::hasSameUnqualifiedType(from.front(),
                                                    parts.front())) {
        source.add(viewOf(flow, points(flow, argument.expression)));
        continue;
      }
      if (kinds.tracked(given))
        source.add(points(flow, argument.expression));
      else if (argument.expression->isGLValue() && given->isRecordType() &&
               !CxxKinds::anyCallable(given))
        source.add(object(flow, argument.expression).inside());
      if (!container.isNull())
        ofElements(source, given, container);
    }
    // (Only a container of views keeps where they point.)
    llvm::erase_if(into.loans, [](const Loan &loan) {
      return loan.root.kind == RootKind::Guard;
    });
    if (!container.isNull() && kinds.tracked(container) &&
        !CxxKinds::tableIs(container, "context")) {
      keepWithin(flow, into, source);
      if (!pointsIntoItself(into, source, container, call.at,
                            spell(&through, ast)) &&
          outside(into))
        storedOutside(into, source, call.at, spell(&through, ast),
                      /*viewTarget=*/viewOrErased(container), container);
    }
    into = points(flow, &through);
    into.through.clear();
    invalidate(flow, into, Ends::Into, End::Why::Reached, call.at, call.callee,
               with);
  }

  /// The container an inserter's type names.
  [[nodiscard]] static clang::QualType insertedInto(clang::QualType type) {
    const auto *specialization =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type.getNonReferenceType()->getAsCXXRecordDecl());
    if (specialization == nullptr)
      return {};
    const llvm::SmallVector<clang::QualType, 4> arguments =
        CxxKinds::typeArguments(*specialization);
    return arguments.empty() ? clang::QualType() : arguments.front();
  }

  /// A library template with a reference among its type arguments.
  [[nodiscard]] static bool referencesIn(clang::QualType type) {
    const auto *specialization =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type.getNonReferenceType()->getAsCXXRecordDecl());
    return specialization != nullptr &&
           llvm::any_of(CxxKinds::typeArguments(*specialization),
                        [](clang::QualType argument) {
                          return argument->isReferenceType();
                        });
  }

  /// RFC 0068, amendment 5: the borrow is into what an object of an aliased
  /// class owns.
  [[nodiscard]] bool inAliasedObject(llvm::ArrayRef<Loan> loans,
                                     const Reference &reference) {
    return llvm::any_of(
        reachedBy(loans, reference, /*own=*/true), [&](const Reached &place) {
          return place.depth != 0 &&
                 (place.direct() ||
                  (place.depth > 1 && kinds.ownsAliased(place.type)));
        });
  }

  /// Amendment 5: what a borrow of type `type` is into waits, if it is
  /// released, for a sweep, while this function runs: the borrow is used after
  /// a call that no rule follows, or by it.
  void waits(clang::QualType type) {
    llvm::SmallVector<clang::QualType, 4> named;
    // (A pointer to bytes, or a span of them, may be into any object: a text's
    // own type says that it is of characters.)
    const bool text = isText(type);
    if (!kinds.namedBy(type, named) ||
        llvm::any_of(named, [&](clang::QualType each) {
          return each->isStdByteType() || (each->isCharType() && !text);
        }))
      kinds.waiting = TypeSet::All ^ TypeSet::HoldsAliased;
    for (const clang::QualType each : named)
      kinds.waiting |= ownedTypes(each, ast);
  }
  /// `std::string_view`, a string or an iterator of one.
  [[nodiscard]] static bool isText(clang::QualType type) {
    const auto *specialization =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type.getNonReferenceType()->getAsCXXRecordDecl());
    return specialization != nullptr && isLibrary(*specialization) &&
           llvm::any_of(CxxKinds::typeArguments(*specialization),
                        [](clang::QualType argument) {
                          const auto *traits = llvm::dyn_cast_or_null<
                              clang::ClassTemplateSpecializationDecl>(
                              argument->getAsCXXRecordDecl());
                          return traits != nullptr && traits->isEmpty() &&
                                 isLibrary(*traits);
                        });
  }

  /// Amendment 5: `call` is given a borrow into what an aliased object owns,
  /// and runs, or its other arguments do, what no rule follows.
  void waitsFor(const Flow &flow, const Call &call, bool runs) {
    if (!runs &&
        llvm::none_of(call.arguments, [&](const Call::Argument &argument) {
          return runsProgram(argument.expression);
        }))
      return;
    for (const Call::Argument &argument : call.arguments) {
      const clang::QualType type = argument.parameter != nullptr
                                       ? argument.parameter->getType()
                                       : argument.expression->getType();
      if (!kinds.tracked(type) || kinds.refersToAliased(type))
        continue;
      if (const Value given = held(flow, type, argument.expression);
          inAliasedObject(given.loans, given.reference))
        waits(type);
    }
    if (call.object == nullptr ||
        (call.callee != nullptr && isLibrary(*call.callee) && runs))
      return;
    // (The object itself, and what a view that is one borrows.)
    const clang::QualType type = objectType(call);
    if (type.isNull() || CxxKinds::aliased(type->getAsCXXRecordDecl()))
      return;
    const Value object = this->object(flow, call.object);
    if (inAliasedObject(object.loans, object.reference))
      waits(ast.getLValueReferenceType(type));
    if (kinds.tracked(type) && !kinds.refersToAliased(type))
      if (const Value given = points(flow, call.object);
          inAliasedObject(given.loans, given.reference))
        waits(type);
  }

  /// Whether `expression` calls code of the program that does not only look.
  [[nodiscard]] bool runsProgram(const clang::Stmt *expression) {
    if (expression == nullptr || llvm::isa<clang::LambdaExpr>(expression))
      return false;
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(expression)) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      if (callee == nullptr || (!isLibrary(*callee) && !onlyLooks(*callee)))
        return true;
    } else if (const auto *made =
                   llvm::dyn_cast<clang::CXXConstructExpr>(expression);
               made != nullptr && !isLibrary(*made->getConstructor()) &&
               made->getConstructor()->isUserProvided()) {
      return true;
    }
    return llvm::any_of(expression->children(), [&](const clang::Stmt *child) {
      return runsProgram(child);
    });
  }

  /// RFC 0053 §7 (D6): code of the program runs, which may change any
  /// global.
  void changesGlobals(Flow &flow, clang::SourceLocation at,
                      const clang::NamedDecl *by) {
    Value globals;
    globals.loans.push_back({.root = {.kind = RootKind::Global}, .depth = 0});
    invalidate(flow, globals, Ends::Into, End::Why::Called, at, by);
    for (auto &[variable, borrow] : flow.borrows)
      borrow.crossed =
          borrow.crossed || (borrow.end.why == End::Why::None &&
                             !kinds.refersToAliased(typeOf(*variable)) &&
                             inAliasedObject(borrow.loans, borrow.reference));
    // RFC 0046, amendment 25: it may lock a `std::recursive_mutex` this
    // thread holds, and change what it guards.
    for (const HeldGuard &held : flow.guards)
      if (held.lock != nullptr &&
          CxxKinds::tableIs(held.lock->getType(), "reenters")) {
        Value guarded;
        guarded.loans.push_back(
            {.root = {.kind = RootKind::Guard, .base = held.guard},
             .depth = 0});
        invalidate(flow, guarded, Ends::Into, End::Why::Called, at, by);
      }
  }

  [[nodiscard]] static std::optional<Place>
  placeOf(const clang::Expr *expression) {
    expression = expression->IgnoreParenImpCasts();
    const clang::FieldDecl *field = nullptr;
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(expression)) {
      field = llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
      if (field == nullptr)
        return std::nullopt;
      expression = member->getBase()->IgnoreParenImpCasts();
      if (llvm::isa<clang::CXXThisExpr>(expression))
        return Place{nullptr, field};
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(expression);
    const clang::VarDecl *variable =
        named == nullptr ? nullptr : variableOf(*named);
    if (variable == nullptr)
      return std::nullopt;
    return Place{variable->getCanonicalDecl(), field};
  }

  void move(Flow &flow, const Place &place, clang::SourceLocation at) {
    flow.moved.emplace(place, at);
    invalidate(flow, rootOf(place), Ends::All, End::Why::Moved, at, nullptr);
  }

  /// RFC 0052, amendment 21: an owner that no name says (an element, what a
  /// pointer points to) is moved from where a call takes `std::move` of it:
  /// what it owned is another's.
  /// Amendment 134: what is borrowed of it is borrowed there from then on, if
  /// `into` says where that is, and else ends: nothing says that the other
  /// owner outlives the borrow.
  void movesPart(Flow &flow, const clang::Expr *given, const Value &into,
                 llvm::SmallVectorImpl<Rehomed> &rehomed) {
    given = strip(given);
    while (const auto *temporary =
               llvm::dyn_cast_or_null<clang::MaterializeTemporaryExpr>(given))
      given = strip(temporary->getSubExpr());
    const auto *moves = llvm::dyn_cast_or_null<clang::CallExpr>(given);
    if (moves == nullptr || !moves->isCallToStdMove())
      return;
    const clang::Expr *part = moves->getArg(0);
    if (!kinds.holdsOwners(part->getType()) ||
        part->getType().isConstQualified())
      return;
    const Value from = object(flow, part);
    const bool follows =
        !into.loans.empty() && rehomes(part->getType()) &&
        llvm::all_of(from.loans, [&](const Loan &loan) {
          return follow(flow, loan, into, /*whole=*/false, rehomed);
        });
    invalidate(flow, from, follows ? Ends::Itself : Ends::Into, End::Why::Moved,
               given->getExprLoc(), nullptr, part, nullptr, part->getType());
  }

  /// RFC 0044 amendment 22: `fclose(f)`: what `f` names is gone, as if it were
  /// moved.
  void closes(Flow &flow, const Call &call) {
    if (call.callee == nullptr || call.method != nullptr)
      return;
    const auto count = static_cast<unsigned>(call.arguments.size());
    for (unsigned i = 0; i < count; ++i) {
      if (!releasesHandle(*call.callee, i, count, ast))
        continue;
      if (const std::optional<Place> place =
              placeOf(call.arguments[i].expression)) {
        flow.moved.emplace(*place, call.at);
        closedBy.try_emplace(call.at.getRawEncoding(),
                             call.callee->getNameAsString());
      }
    }
  }
  /// The function that released what is `moved` since a call of it, by where.
  std::map<unsigned, std::string> closedBy;

  /// Amendment 21: reading through an iterator that moves its elements (the
  /// table's `consumes`: `std::move_iterator`), or a call that is given one,
  /// moves the elements from where they are.
  void consumes(Flow &flow, const Call &call) {
    const auto moving = [&](const clang::Expr *given) {
      const clang::QualType type = given->getType();
      llvm::SmallVector<clang::QualType, 4> named;
      if (!CxxKinds::tableIs(type, "consumes") ||
          !kinds.pointsTo(type, named) || named.empty() ||
          !kinds.holdsOwners(named.front()))
        return;
      invalidate(flow, fit(points(flow, given), named.front()),
                 kinds.movesPlainly(named.front()) ? Ends::Itself : Ends::Into,
                 End::Why::Moved, call.at, nullptr, given, nullptr,
                 named.front());
    };
    if (call.object != nullptr && call.method != nullptr &&
        (call.method->getOverloadedOperator() == clang::OO_Star ||
         call.method->getOverloadedOperator() == clang::OO_Subscript))
      moving(call.object);
    // (Not where it is copied or compared.)
    if (call.callee == nullptr || call.callee->isOverloadedOperator() ||
        (call.method != nullptr &&
         CxxKinds::tableIs(ast.getCanonicalTagType(call.method->getParent()),
                           "consumes")))
      return;
    if (const auto *made =
            llvm::dyn_cast<clang::CXXConstructorDecl>(call.callee);
        made != nullptr &&
        CxxKinds::tableIs(ast.getCanonicalTagType(made->getParent()),
                          "consumes"))
      return;
    for (const Call::Argument &argument : call.arguments)
      moving(argument.expression);
  }

  static void unmove(Flow &flow, const Place &place) {
    for (auto entry = flow.moved.begin(); entry != flow.moved.end();)
      if (entry->first.first == place.first &&
          (place.second == nullptr || entry->first.second == place.second))
        entry = flow.moved.erase(entry);
      else
        ++entry;
  }

  //===--------------------------------------------------------------------===//
  // Statements
  //===--------------------------------------------------------------------===//

  void collectAssigned(const clang::Stmt *statement) {
    if (statement == nullptr)
      return;
    const clang::Expr *target = nullptr;
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(statement);
        binary != nullptr && binary->getOpcode() == clang::BO_Assign)
      target = binary->getLHS();
    else if (const auto *operation =
                 llvm::dyn_cast<clang::CXXOperatorCallExpr>(statement);
             operation != nullptr &&
             operation->getOperator() == clang::OO_Equal &&
             operation->getNumArgs() == 2)
      target = operation->getArg(0);
    // §5: a member function that resets its object is as good.
    if (const auto *member =
            llvm::dyn_cast<clang::CXXMemberCallExpr>(statement);
        member != nullptr && member->getMethodDecl() != nullptr &&
        CxxKinds::resets(*member->getMethodDecl(),
                         member->getImplicitObjectArgument()
                             ->IgnoreParenImpCasts()
                             ->getType()))
      target = member->getImplicitObjectArgument();
    if (target != nullptr) {
      assigned.insert(target->IgnoreParenImpCasts());
      if (const auto *named =
              llvm::dyn_cast<clang::DeclRefExpr>(target->IgnoreParenImpCasts()))
        if (const clang::VarDecl *variable = variableOf(*named))
          assignedLocals.insert(variable->getCanonicalDecl());
    }
    // RFC 0046 §6: a pointer used as an lvalue but by an assignment (its
    // address taken, bound to a reference) may change where the flow does
    // not see.
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement))
      if (const clang::VarDecl *variable = variableOf(*named);
          variable != nullptr && variable->getType()->isPointerType() &&
          !assigned.contains(named)) {
        const auto *cast = llvm::dyn_cast_or_null<clang::ImplicitCastExpr>(
            parents.getParent(named));
        if (cast == nullptr || cast->getCastKind() != clang::CK_LValueToRValue)
          reseated.insert(variable->getCanonicalDecl());
      }
    for (const clang::Stmt *child : statement->children())
      collectAssigned(child);
  }

  void use(Flow &flow, const clang::DeclRefExpr &named) {
    const clang::VarDecl *variable = variableOf(named);
    if (variable == nullptr)
      return;
    // RFC 0046 §5: a lent local, or a borrow of one, used against the loan.
    if (!flow.lends.empty()) {
      // A range-for's hidden variables read the range unless the loop
      // variable is a reference to what is not `const`.
      const std::optional<bool> reads = rangeReads(*variable);
      lentUse(flow, *variable, named, false, reads);
      if (const auto found = flow.borrows.find(variable->getCanonicalDecl());
          found != flow.borrows.end() && kinds.view(variable->getType()))
        for (const Loan &loan : found->second.loans)
          if (const clang::VarDecl *root = loan.root.variable();
              root != nullptr && root != variable->getCanonicalDecl())
            lentUse(flow, *root, named, variable->getType()->isPointerType(),
                    reads);
    }
    // Assigning a reference writes what it names: a use of the borrow
    // (RFC 0047 amendment; RFC 0044's flow skipped it).
    const bool written = assigned.contains(&named);
    if (written && !typeOf(*variable)->isReferenceType())
      return;
    variable = variable->getCanonicalDecl();
    if (!written)
      usePlace(flow, {variable, nullptr}, named.getLocation(),
               variable->getNameAsString(), &named);
    const auto found = flow.borrows.find(variable);
    if (found == flow.borrows.end())
      return;
    // What was moved from may be assigned (X-A5).
    if (found->second.end.why != End::Why::None &&
        (!written || found->second.end.why != End::Why::Moved)) {
      reportStale(*variable, named.getLocation(), found->second.end);
      return;
    }
    if (emit && found->second.crossed)
      waits(typeOf(*variable));
    // A reference to a view is stale when the view is.
    for (const Loan &loan : found->second.loans) {
      const clang::VarDecl *root = loan.root.variable();
      const auto holder = root == nullptr || root == variable
                              ? flow.borrows.end()
                              : flow.borrows.find(root);
      if (holder != flow.borrows.end() &&
          holder->second.end.why != End::Why::None &&
          !CxxKinds::pointerLike(typeOf(*root))) {
        reportStale(*variable, named.getLocation(), holder->second.end);
        return;
      }
    }
  }

  void usePlace(Flow &flow, const Place &place, clang::SourceLocation at,
                const std::string &name, const clang::Expr *expression) {
    for (const auto &[moved, where] : flow.moved) {
      if (moved.first != place.first)
        continue;
      const bool whole = moved.second == nullptr;
      const bool same = moved.second == place.second;
      // A member of a moved object, the moved member itself, or the whole
      // object while a member is moved.
      bool partUse = false;
      if (!whole && place.second == nullptr && expression != nullptr) {
        const clang::Stmt *parent = parents.getParent(expression);
        while (parent != nullptr &&
               llvm::isa<clang::ParenExpr, clang::ImplicitCastExpr>(parent))
          parent = parents.getParent(parent);
        partUse = llvm::isa_and_nonnull<clang::MemberExpr>(parent);
      }
      if (!(whole || same) && (place.second != nullptr || partUse))
        continue;
      if (const auto closed = closedBy.find(where.getRawEncoding());
          closed != closedBy.end()) {
        if (emit && reportedMoves.emplace(moved, where.getRawEncoding()).second)
          report(at, rule::OwnerMoved,
                 "'" + name + "' is used after '" + closed->second +
                     "' released it",
                 where,
                 "released here; use it before this, or assign to it first");
        return;
      }
      if (emit && reportedMoves.emplace(moved, where.getRawEncoding()).second)
        report(
            at, rule::OwnerMoved,
            whole || same ? "'" + name + "' is used after it was moved"
                          : "'" + name + "' is used while its member '" +
                                moved.second->getNameAsString() + "' is moved",
            where, "moved here; use it before the move, or assign to it first");
      return;
    }
  }
  std::set<std::pair<Place, unsigned>> reportedMoves;

  void declare(Flow &flow, const clang::VarDecl &variable) {
    const clang::VarDecl *canonical = variable.getCanonicalDecl();
    unmove(flow, {canonical, nullptr});
    if (!variable.hasLocalStorage()) {
      // RFC 0052 §5.3: a `static` callable is kept.
      if (keepsCallables(variable.getType()))
        keptCallable(flow, variable.getInit(), variable.getLocation(),
                     "the static '" + variable.getNameAsString() + "'");
      else
        heldByStatic(flow, variable);
      return;
    }
    if (kinds.threadRules) {
      if (CxxKinds::guardClass(variable.getType()))
        declareGuard(flow, variable);
      // §5: a thread object moved into a new local brings its loans.
      if (kinds.holdsThread(variable.getType()) &&
          variable.getInit() != nullptr)
        moveLends(flow, variable.getInit(), canonical);
      const clang::QualType type = typeOf(variable);
      llvm::erase(flow.sent, canonical);
      const CxxKinds::Relying noted(kinds, variable.getLocation(), /*on=*/true,
                                    canonical);
      if (!type->isReferenceType() &&
          (kinds.hides(type) || CxxKinds::anyLambda(type)) &&
          (variable.getInit() == nullptr ||
           !unsent(flow, variable.getInit()).has_value()))
        flow.sent.push_back(canonical);
    }
    // RFC 0052 §5.3: a copy or a move of a local keeper keeps its lambdas.
    if (const clang::Expr *init = variable.getInit())
      for (const clang::LambdaExpr *lambda :
           llvm::SmallVector<const clang::LambdaExpr *, 1>(
               keptIn(returnedName(init))))
        if (!llvm::is_contained(keptLambdas[canonical], lambda))
          keptLambdas[canonical].push_back(lambda);
    // (One that is given something else later may still hold it.)
    if (erasesOne(variable.getType()) && !variable.getType()->isReferenceType())
      for (const clang::LambdaExpr *lambda : givenOf(variable).lambdas)
        if (!llvm::is_contained(keptLambdas[canonical], lambda))
          keptLambdas[canonical].push_back(lambda);
    // §7: what a constructor keeps of its arguments (a callable taken by
    // value, a WEAVEC_ESCAPES parameter) the new local holds.
    // (A reference to a local that holds some names the local.)
    const clang::Expr *bound =
        typeOf(variable)->isReferenceType() && variable.getInit() != nullptr
            ? strip(variable.getInit())
            : nullptr;
    const Value kept = bound != nullptr && bound->isGLValue() &&
                               !llvm::isa<clang::MaterializeTemporaryExpr>(
                                   bound->IgnoreParenImpCasts())
                           ? Value{}
                           : keptBy(flow, variable.getInit());
    if (!kinds.tracked(typeOf(variable))) {
      if (!kept.loans.empty())
        flow.borrows[canonical] = {.loans = kept.loans, .end = {}};
      return;
    }
    Borrow borrow;
    if (const clang::Expr *init = variable.getInit()) {
      const clang::QualType type = typeOf(variable);
      Value value = held(flow, type, init);
      if (const clang::VarDecl *moved = movedWhole(init))
        for (Loan &loan : value.loans)
          if (goesAlong(loan, *moved, type))
            loan.root.base = canonical;
      value.add(kept);
      borrow.loans = value.loans;
      borrow.reference = value.reference;
      borrow.shared = value.shared;
    }
    flow.borrows[canonical] = std::move(borrow);
  }

  /// What the callables a value is made from hold: borrows of the function's
  /// locals, and of its object, that a lambda captured; and the callables of
  /// its reference parameters, which may hold borrows of its caller's locals.
  /// In a copy of one, an aggregate or an object with a member that is, what
  /// the library makes from one, or a local made from one.
  [[nodiscard]] Value lentCallables(const Flow &flow,
                                    const clang::Expr *given) {
    Value lent;
    given = strip(given);
    if (given == nullptr)
      return lent;
    if (const auto *temporary =
            llvm::dyn_cast<clang::MaterializeTemporaryExpr>(given))
      return lentCallables(flow, temporary->getSubExpr());
    if (lambdaOf(given) != nullptr) {
      lent = points(flow, given);
      keepsOfCallers(lent);
      return lent;
    }
    const clang::QualType made = given->getType();
    if (!kinds.holdsErased(made->isPointerType() &&
                                   llvm::isa<clang::CXXNewExpr>(given)
                               ? made->getPointeeType()
                               : made))
      return lent;
    if (const auto *allocates = llvm::dyn_cast<clang::CXXNewExpr>(given))
      return allocates->getInitializer() == nullptr
                 ? lent
                 : lentCallables(flow, allocates->getInitializer());
    if (const auto *conditional =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(given)) {
      lent = lentCallables(flow, conditional->getTrueExpr());
      lent.add(lentCallables(flow, conditional->getFalseExpr()));
      return lent;
    }
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(given))
      return lentCallables(flow, cast->getSubExpr());
    if (const auto *plain = llvm::dyn_cast<clang::CallExpr>(given);
        plain != nullptr && passesThrough(*plain))
      return lentCallables(flow, plain->getArg(0));
    // (`std::make_unique<Command>("quit", [&] { … })`; `std::bind(run, 1)`.)
    if (const auto *plain = llvm::dyn_cast<clang::CallExpr>(given))
      if (const Call makes = describe(*plain);
          standardFunction(makes, "makes") ||
          (makes.callee != nullptr && isStandard(*makes.callee) &&
           makes.object == nullptr && plain->isPRValue() &&
           CxxKinds::anyCallable(made)))
        for (const Call::Argument &argument : makes.arguments)
          lent.add(lentCallables(flow, argument.expression));
    if (const auto *list =
            llvm::dyn_cast<clang::CXXStdInitializerListExpr>(given))
      return lentCallables(flow, list->getSubExpr());
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(given)) {
      // (A lambda that a member may not keep is reported there: `keptInList`.)
      const bool fields = made->isRecordType() && made->isAggregateType();
      for (const clang::Expr *init : list->inits())
        if (const clang::LambdaExpr *lambda = lambdaOf(init);
            !fields || lambda == nullptr ||
            kinds.keptCapture(*lambda).empty() || localSink(init) != nullptr)
          lent.add(lentCallables(flow, init));
      return lent;
    }
    if (const auto *list = llvm::dyn_cast<clang::CXXParenListInitExpr>(given)) {
      for (const clang::Expr *init : list->getInitExprs())
        lent.add(lentCallables(flow, init));
      return lent;
    }
    if (const auto *construct =
            llvm::dyn_cast<clang::CXXConstructExpr>(given)) {
      for (const clang::Expr *argument : construct->arguments())
        lent.add(lentCallables(flow, argument));
      return lent;
    }
    if (const clang::VarDecl *held =
            given->isGLValue() ? memberOrLocal(given) : nullptr) {
      if (const auto found = flow.borrows.find(held);
          found != flow.borrows.end() &&
          !CxxKinds::pointerLike(held->getType()))
        lent.loans = found->second.loans;
    }
    // (An element of a local, or an iterator over some.)
    if (given->isGLValue() || viewsCallables(given->getType())) {
      const Value objects =
          given->isGLValue() && !viewsCallables(given->getType())
              ? object(flow, given)
              : points(flow, given);
      lent.add(viewOf(flow, objects));
      lent.add(keepersOf(objects));
    }
    if (kinds.erased(given->getType()))
      lent.add(points(flow, given));
    // (A copy holds what the callable does, not the callable: in a lambda, one
    // of the function it is written in.)
    if (const clang::VarDecl *copied =
            given->isGLValue() ? memberOrLocal(given) : nullptr;
        copied != nullptr && kinds.erased(typeOf(*copied)))
      llvm::erase_if(lent.loans, [&](const Loan &loan) {
        return loan.root.variable() == copied && ofEnclosing(loan.root);
      });
    keepsOfCallers(lent);
    return lent;
  }

  /// `given`, a struct the caller lent or an iterator over some, is copied
  /// where `facts` cannot follow it: the caller is asked what the callables in
  /// it hold (`lendsCallables`).
  void noteLent(const Flow &flow, const clang::Expr *given,
                const Value *into = nullptr) {
    // (What a constructor keeps in its object, the caller follows there.)
    if (into != nullptr && llvm::isa<clang::CXXConstructorDecl>(&function) &&
        llvm::all_of(into->loans, [](const Loan &loan) {
          return loan.root.kind == RootKind::This;
        }))
      return;
    if (observed == nullptr || !kinds.holdsErased(given->getType()) ||
        CxxKinds::anyCallable(given->getType()))
      return;
    const clang::Expr *from = strip(given)->IgnoreImplicit();
    if (const auto *construct = llvm::dyn_cast<clang::CXXConstructExpr>(from);
        construct != nullptr && construct->getNumArgs() == 1)
      from = construct->getArg(0);
    for (const Loan &loan :
         (from->isGLValue() ? object(flow, from) : points(flow, from)).loans)
      if (const auto *parameter =
              llvm::dyn_cast_or_null<clang::ParmVarDecl>(loan.root.variable());
          parameter != nullptr && ownLocal(*parameter) &&
          !llvm::is_contained(observed->stored,
                              parameter->getFunctionScopeIndex()))
        observed->stored.push_back(parameter->getFunctionScopeIndex());
  }

  /// For what a callable changes, how it and the function may share it: a
  /// `std::shared_ptr` alone gives no right to change what it owns.
  [[nodiscard]] std::string sharedInstead(const Root &root) const {
    const clang::VarDecl *variable = root.variable();
    if (variable == nullptr || variable->getType()->isReferenceType() ||
        variable->getType().isConstQualified())
      return "";
    return ", or a 'std::shared_ptr<weavec::cell<" +
           shownType(variable->getType(), ast) +
           ">>' (weavec/cell.h) if it changes " + nameOf(root);
  }

  /// A struct, or a container of them, that holds a callable with a borrow of
  /// a local, given to a function of the program by reference: it may copy the
  /// callable where it outlives the local, which its body, if the unit has it,
  /// denies. (A `std::function` itself says it is lent.)
  void lendsCallables(const Flow &flow, const Call &call) {
    if (call.callee == nullptr || isLibrary(*call.callee) ||
        call.callee->isDefaulted())
      return;
    for (const Call::Argument &argument : call.arguments) {
      const clang::QualType given = argument.expression->getType();
      if (argument.parameter == nullptr ||
          !argument.parameter->getType()->isReferenceType() ||
          kinds.tracked(given) || CxxKinds::anyCallable(given) ||
          !kinds.holdsErased(given))
        continue;
      const Value lent = lentCallables(flow, argument.expression);
      const auto *const loan = llvm::find_if(lent.loans, [&](const Loan &each) {
        return localRoot(each.root) || each.root.except != nullptr ||
               (each.root.kind == RootKind::This && !each.root.beyond);
      });
      if (loan == lent.loans.end() && observed == nullptr)
        continue;
      const std::optional<MemberFacts> facts =
          call.object != nullptr ? factsOf(call) : factsOf(*call.callee);
      if (!facts.has_value() &&
          llvm::isa<clang::CXXConstructorDecl>(call.callee))
        continue;
      if (facts.has_value() &&
          !llvm::is_contained(facts->stored,
                              argument.parameter->getFunctionScopeIndex()))
        continue;
      noteLent(flow, argument.expression);
      if (loan == lent.loans.end())
        continue;
      error(argument.expression->getExprLoc(), rule::Escape,
            spell(argument.expression, ast) + " holds a callable that uses " +
                nameOf(loan->root) + ", and " + called(call.callee) +
                " may keep a copy of it",
            call.at,
            "capture by value what the callable needs ('[count]', "
            "'[p = std::move(p)]', a 'std::shared_ptr')" +
                sharedInstead(loan->root) +
                "; or pass the callable itself, by reference to const" +
                (call.callee->isDefined()
                     ? std::string()
                     : ", or define " + called(call.callee) +
                           " where this file sees that it keeps none"));
      return;
    }
  }

  /// In a lambda: a local of the function it is written in.
  [[nodiscard]] bool ofEnclosing(const Root &root) const {
    const clang::VarDecl *variable = root.variable();
    return variable != nullptr && !root.beyond && !ownLocal(*variable) &&
           variable->hasLocalStorage() &&
           !CxxKinds::pointerLike(variable->getType());
  }

  /// Leaves of what callables hold, `lent`, what one that is kept may not.
  void keepsOfCallers(Value &lent) {
    llvm::erase_if(lent.loans, [&](const Loan &loan) {
      // (What a capture made of its own holds is asked where it is made.)
      if (localRoot(loan.root))
        return loan.root.variable() != nullptr &&
               loan.root.variable()->isInitCapture();
      if (loan.root.except != nullptr ||
          (loan.root.kind == RootKind::This && !loan.root.beyond))
        return false;
      if (ofEnclosing(loan.root))
        return false;
      const auto *parameter =
          llvm::dyn_cast_or_null<clang::ParmVarDecl>(loan.root.variable());
      return parameter == nullptr || !loan.root.beyond ||
             !ownLocal(*parameter) || !kinds.erased(parameter->getType()) ||
             !parameter->getType()->isReferenceType() || keeps(parameter);
    });
  }

  /// Stores in `where`, which outlives the function, an object of `type` made
  /// from callables that hold `lent`.
  void storeCallables(const Value &target, const Value &lent,
                      clang::SourceLocation at, const std::string &where,
                      clang::QualType type) {
    if (llvm::any_of(lent.loans, [](const Loan &loan) {
          return loan.root.kind == RootKind::This && !loan.root.beyond &&
                 loan.root.except == nullptr;
        })) {
      const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
      error(at, rule::Escape,
            "a callable that captures 'this' is stored in " + where, at,
            CxxKinds::keptFix(false,
                              method == nullptr || writtenAs != nullptr
                                  ? std::string()
                                  : method->getParent()->getNameAsString()));
      return;
    }
    if (const auto *const own = llvm::find_if(
            lent.loans,
            [](const Loan &loan) { return loan.root.except != nullptr; });
        own != lent.loans.end()) {
      strayOwn(own->root, at, where + " would keep a copy of a callable");
      return;
    }
    if (llvm::none_of(target.loans,
                      [&](const Loan &loan) { return ofEnclosing(loan.root); }))
      if (const auto *const named = llvm::find_if(
              lent.loans,
              [&](const Loan &loan) { return ofEnclosing(loan.root); });
          named != lent.loans.end()) {
        error(at, rule::Escape,
              where + " would keep a callable that holds a borrow of " +
                  nameOf(named->root),
              at, CxxKinds::keptFix(false, std::string()));
        return;
      }
    storedOutside(target, lent, at, where, /*viewTarget=*/false, type);
  }

  /// Each of `loans` is a variable or a member of class `record`, at `depth`.
  [[nodiscard]] static bool eachIs(const Loans &loans, unsigned depth,
                                   const clang::CXXRecordDecl &record) {
    return !loans.empty() && llvm::all_of(loans, [&](const Loan &loan) {
      clang::QualType type;
      if (loan.root.field != nullptr)
        type = loan.root.field->getType();
      else if (loan.root.variable() != nullptr)
        type = loan.root.variable()->getType().getNonReferenceType();
      const clang::CXXRecordDecl *of =
          type.isNull() ? nullptr : type->getAsCXXRecordDecl();
      return loan.depth == depth && loan.root.except == nullptr &&
             of != nullptr &&
             of->getCanonicalDecl() == record.getCanonicalDecl();
    });
  }

  /// `iterator` names a local whose borrow has ended, which is reported there.
  [[nodiscard]] bool endedBefore(const clang::Expr *iterator) const {
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
        iterator->IgnoreUnlessSpelledInSource());
    const clang::VarDecl *variable =
        named == nullptr ? nullptr : variableOf(*named);
    return variable != nullptr && llvm::any_of(reported, [&](const auto &each) {
             return each.first == variable->getCanonicalDecl();
           });
  }

  /// Amendment 87: a container of the library is given a position in another
  /// one: `a.erase(b.begin())`. (A template's iterators may be of any.)
  void otherPosition(Flow &flow, const Call &call) {
    if (!emit || call.object == nullptr || call.method == nullptr ||
        !isLibrary(*call.method) || call.method->isConst())
      return;
    const clang::CXXRecordDecl *record = call.method->getParent();
    const auto position = [&](clang::QualType type) {
      type = type.getNonReferenceType().getCanonicalType();
      for (const llvm::StringRef name : {"iterator", "const_iterator"})
        for (const clang::NamedDecl *each :
             record->lookup(&ast.Idents.get(name)))
          if (const auto *named = llvm::dyn_cast<clang::TypedefNameDecl>(each);
              named != nullptr && clang::ASTContext::hasSameUnqualifiedType(
                                      named->getUnderlyingType(), type))
            return true;
      return false;
    };
    if (call.method->getPrimaryTemplate() != nullptr)
      if (const clang::FunctionDecl *pattern =
              call.method->getPrimaryTemplate()->getTemplatedDecl();
          llvm::any_of(pattern->parameters(),
                       [](const clang::ParmVarDecl *each) {
                         return each->getType()
                             .getNonReferenceType()
                             ->isTemplateTypeParmType();
                       }))
        return;
    const clang::Expr *container = call.object;
    for (const Call::Argument &argument : call.arguments) {
      if (argument.parameter == nullptr)
        return;
      const clang::QualType type = argument.parameter->getType();
      // (`a.splice(at, b, first)`: what follows a container is in it.)
      if (type->isReferenceType() &&
          type->getPointeeType()->getAsCXXRecordDecl() == record) {
        container = argument.expression;
        continue;
      }
      if (!position(type))
        continue;
      const Value into = object(flow, container);
      const Value at = points(flow, argument.expression);
      if (!eachIs(into.loans, 0, *record) || !eachIs(at.loans, 1, *record) ||
          llvm::any_of(at.loans,
                       [&](const Loan &loan) {
                         return llvm::any_of(into.loans,
                                             [&](const Loan &other) {
                                               Root root = other.root;
                                               root.beyond = loan.root.beyond;
                                               return loan.root.overlaps(root);
                                             });
                       }) ||
          endedBefore(argument.expression))
        continue;
      error(argument.expression->getExprLoc(), rule::CallArgs,
            spell(argument.expression, ast) + " is a position in " +
                nameOf(at.loans.front().root) + ", and " + called(call.callee) +
                " takes one in " + spell(container, ast),
            call.at, "give it a position in " + spell(container, ast));
      return;
    }
  }

  /// Amendment 85: what the callables in locals hold, for a lambda that names
  /// the locals.
  void noteHeld(const Flow &flow) {
    for (const auto &[variable, borrow] : flow.borrows) {
      if (borrow.loans.empty() || !ownLocal(*variable) ||
          !kinds.holdsErased(typeOf(*variable)))
        continue;
      if (kinds.callees == nullptr)
        kinds.callees = std::make_shared<CalleeFacts>();
      Loans &held = kinds.callees->held[variable];
      for (const Loan &loan : borrow.loans)
        if (!loan.root.beyond && loan.root.except == nullptr &&
            !llvm::is_contained(held, loan))
          held.push_back(loan);
    }
  }

  /// Amendment 85: the lambdas that `call` runs are given `lent`, held by an
  /// object that one takes by value: what one changes may keep it.
  void lentToLambda(Flow &flow, const Call &call, const Value &lent,
                    const clang::Expr &given) {
    if (lent.loans.empty())
      return;
    Changes changed;
    for (const clang::LambdaExpr *lambda : lambdasOf(call.object))
      lambdaChanges(*lambda, changed);
    for (const clang::VarDecl *variable : changed.variables)
      if (kinds.holdsErased(typeOf(*variable)))
        for (const Loan &loan : lent.loans)
          if (Loans &held = flow.borrows[variable].loans;
              !llvm::is_contained(held, loan))
            held.push_back(loan);
    const clang::CXXRecordDecl *self = thisClass();
    if (self == nullptr ||
        (llvm::none_of(changed.members,
                       [&](const clang::FieldDecl *member) {
                         return kinds.holdsErased(member->getType());
                       }) &&
         !((changed.self || changed.others) &&
           kinds.holdsErased(ast.getCanonicalTagType(self)))))
      return;
    Value target;
    target.add({.root = {.kind = RootKind::This}, .depth = 0});
    storeCallables(target, lent, given.getExprLoc(), "this object",
                   given.getType());
  }

  /// Amendment 85: a function of the library that gives one place, of a class
  /// of the program that keeps callables, what others hold: `std::swap(jobs_,
  /// jobs)`, `std::copy` to an inserter.
  void mixesHeld(Flow &flow, const Call &call) {
    if (call.callee == nullptr || !isLibrary(*call.callee) ||
        llvm::isa<clang::CXXConstructorDecl>(call.callee) ||
        comparison(call.callee->getOverloadedOperator()))
      return;
    const auto place = [&](const clang::Expr *given) {
      return given->isGLValue() && !kinds.pureView(given->getType())
                 ? object(flow, given)
                 : points(flow, given);
    };
    // (What an inserter, an iterator or a pointer gives a way to.)
    const auto within = [&](clang::QualType type) {
      if (inserts(type))
        return insertedInto(type);
      const clang::QualType element = steppedOver(type);
      return element.isNull() ? type.getNonReferenceType() : element;
    };
    const auto program = [&](const clang::Expr *given) {
      const clang::QualType type = within(given->getType());
      return !type.isNull() && !type->isPointerType() && !kinds.tracked(type) &&
             kinds.holdsErased(type);
    };
    for (const Call::Argument &argument : call.arguments) {
      const clang::Expr *into = argument.expression;
      const clang::QualType type = into->getType();
      const bool adds = inserts(type);
      const bool steps = !adds && !steppedOver(type).isNull();
      if (!program(into) ||
          (steps ? !(standardFunction(call, "writes") ||
                     standardFunction(call, "fills") ||
                     standardFunction(call, "swaps"))
                 : !adds && changedBy(call, argument) == Change::Nothing))
        continue;
      const Value target = place(into);
      Value lent;
      const auto from = [&](const clang::Expr *given) {
        if (given == into || !program(given))
          return;
        lent.add(viewOf(flow, place(given), /*byDefault=*/false));
        lent.add(lentCallables(flow, given));
      };
      if (call.object != nullptr)
        from(call.object);
      for (const Call::Argument &other : call.arguments)
        from(other.expression);
      const Value mine = viewOf(flow, target, /*byDefault=*/false);
      llvm::erase_if(lent.loans, [&](const Loan &loan) {
        return loan.root.beyond || loan.root.except != nullptr ||
               llvm::is_contained(mine.loans, loan) ||
               llvm::is_contained(target.loans, loan);
      });
      if (lent.loans.empty())
        continue;
      keepWithin(flow, target, lent);
      if (outside(target))
        storeCallables(target, lent, call.at, spell(into, ast), type);
    }
  }

  /// Amendment 83: a function of the library that gives one place callables
  /// of another (`std::swap(a.commands, b.commands)`, `std::copy` from one to
  /// the other): what captured the object the one is in may outlive it.
  void mixesOwn(Flow &flow, const Call &call) {
    if (call.callee == nullptr || !isLibrary(*call.callee) ||
        llvm::isa<clang::CXXConstructorDecl>(call.callee) ||
        comparison(call.callee->getOverloadedOperator()))
      return;
    for (const Call::Argument &argument : call.arguments) {
      const clang::Expr *into = argument.expression;
      const clang::QualType type = into->getType();
      const bool adds = inserts(type);
      if (!(adds || carriesCallables(type) || kinds.erased(type)) ||
          (!adds && !kinds.writesThrough(type) &&
           changedBy(call, argument) == Change::Nothing))
        continue;
      const Value target = !adds && into->isGLValue() && !kinds.pureView(type)
                               ? object(flow, into)
                               : points(flow, into);
      const Value mine = keepersOf(target);
      const auto from = [&](const clang::Expr *given) {
        if (given == into || !(carriesCallables(given->getType()) ||
                               kinds.erased(given->getType())))
          return false;
        for (const Loan &loan : lentCallables(flow, given).loans) {
          if (loan.root.except == nullptr || staysInOwn(target, loan) ||
              llvm::is_contained(mine.loans, loan))
            continue;
          if (outside(target)) {
            strayOwn(loan.root, call.at,
                     spell(into, ast) + " may be given a callable");
            return true;
          }
          for (const Loan &each : target.loans)
            if (const clang::VarDecl *local = each.root.variable();
                local != nullptr && localRoot(each.root) &&
                loan.root.variable() != local) {
              Borrow &borrow = flow.borrows[local->getCanonicalDecl()];
              if (!llvm::is_contained(borrow.loans, loan))
                borrow.loans.push_back(loan);
            }
        }
        return false;
      };
      if (call.object != nullptr && from(call.object))
        return;
      for (const Call::Argument &other : call.arguments)
        if (from(other.expression))
          return;
    }
  }

  /// A copy of a callable that may have captured the object it is kept in,
  /// `of`, outlives it.
  void strayOwn(const Root &of, clang::SourceLocation at,
                const std::string &what) {
    error(at, rule::Escape,
          what + " that may use " + nameOf(of) + ", in which it is kept", at,
          "a callable that captured the object it is kept in ends with it: "
          "call it there, or let it take the object as an argument");
  }

  /// The local whose object, or a member of it, `expression` names.
  [[nodiscard]] static const clang::VarDecl *
  memberOrLocal(const clang::Expr *expression) {
    expression = strip(expression);
    while (const auto *member =
               llvm::dyn_cast_or_null<clang::MemberExpr>(expression))
      expression = member->isArrow() ? nullptr : strip(member->getBase());
    const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(expression);
    const clang::VarDecl *variable =
        named == nullptr ? nullptr : variableOf(*named);
    return variable != nullptr && variable->hasLocalStorage()
               ? variable->getCanonicalDecl()
               : nullptr;
  }

  /// What the locals a call is given hold, when they can hold a callable
  /// that captured it (`Handler h([&x] {…}); h.callback()`).
  [[nodiscard]] Value givenLocals(const Flow &flow, const Call &call) {
    Value value;
    const auto add = [&](const clang::Expr *given) {
      const clang::QualType type = given->getType();
      if (!kinds.holdsErased(type->isPointerType()
                                 ? type->getPointeeType()
                                 : type.getNonReferenceType()))
        return;
      const Value named =
          type->isPointerType() ? pointee(flow, given) : object(flow, given);
      for (const Loan &loan : named.loans)
        if (const clang::VarDecl *variable = loan.root.variable();
            variable != nullptr && !loan.root.beyond && localRoot(loan.root) &&
            !CxxKinds::pointerLike(typeOf(*variable)))
          if (const auto found = flow.borrows.find(variable);
              found != flow.borrows.end())
            for (const Loan &inner : found->second.loans)
              value.add(inner);
    };
    if (call.object != nullptr)
      add(call.object);
    for (const Call::Argument &argument : call.arguments)
      add(argument.expression);
    return value;
  }

  /// The arguments a construction passes for parameters that keep them;
  /// a copy or a move of a local that kept some (`b = a`, `auto b =
  /// std::move(a)`) holds what that local holds.
  [[nodiscard]] Value keptBy(const Flow &flow, const clang::Expr *init) {
    Value kept;
    if (const clang::VarDecl *keeper = copiedKeeper(init))
      if (const auto found = flow.borrows.find(keeper);
          found != flow.borrows.end())
        kept.loans = found->second.loans;
    if (const auto *plain =
            llvm::dyn_cast_or_null<clang::CallExpr>(strip(init));
        plain != nullptr && plain->isPRValue() && !passesThrough(*plain) &&
        kinds.holdsErased(plain->getType()) &&
        !viewsCallables(plain->getType())) {
      const Call made = describe(*plain);
      kept.add(givenLocals(flow, made));
      // (`std::make_unique<Runner>([&] { … })`)
      if (standardFunction(made, "makes"))
        for (const Call::Argument &argument : made.arguments)
          if (lambdaOf(argument.expression) != nullptr)
            kept.add(stored(flow, argument));
    }
    if (init != nullptr && !kinds.tracked(init->getType()))
      kept.add(lentCallables(flow, init));
    const auto *construct =
        llvm::dyn_cast_or_null<clang::CXXConstructExpr>(strip(init));
    if (construct == nullptr)
      return kept;
    for (const Call::Argument &argument : describe(*construct).arguments)
      if (keeps(argument.parameter))
        kept.add(stored(flow, argument));
    // RFC 0052 §6: a shared pointer the aliasing constructor makes is a
    // view of what its second argument points into.
    if (CxxKinds::aliasing(*construct->getConstructor()))
      kept.add(pointee(flow, construct->getArg(1)));
    return kept;
  }

  /// The local keeper (a local of a type that is not followed, which holds
  /// what it was given to keep) that `init` copies or moves.
  [[nodiscard]] const clang::VarDecl *
  copiedKeeper(const clang::Expr *init) const {
    const clang::Expr *source = returnedName(init);
    if (source == nullptr)
      return nullptr;
    if (const auto *plain =
            llvm::dyn_cast<clang::CallExpr>(source->IgnoreParenImpCasts());
        plain != nullptr && passesThrough(*plain) && plain->getNumArgs() == 1)
      source = plain->getArg(0);
    const clang::VarDecl *keeper = ownObject(source);
    return keeper != nullptr && !kinds.tracked(keeper->getType()) ? keeper
                                                                  : nullptr;
  }

  /// RFC 0052 §5.3: the lambdas each local the function made keeps, which
  /// the function sees: a call on the local, or one it is passed to, may
  /// call them.
  llvm::DenseMap<const clang::VarDecl *,
                 llvm::SmallVector<const clang::LambdaExpr *, 1>>
      keptLambdas;

  /// Amendment 85: the local, a callable or what holds some, that all of
  /// `target` is (in): it holds the borrows of a callable that is assigned to
  /// or put in it, as one it is made from, and ends with them.
  [[nodiscard]] const clang::VarDecl *localKeeper(const Flow &flow,
                                                  const Value &target) {
    if (target.reference || target.shared)
      return nullptr;
    const auto *const into = llvm::find_if(target.loans, [&](const Loan &loan) {
      return loan.root.variable() != nullptr && localRoot(loan.root) &&
             kinds.holdsErased(typeOf(*loan.root.variable()));
    });
    if (into == target.loans.end())
      return nullptr;
    const clang::VarDecl *keeper = into->root.variable()->getCanonicalDecl();
    const auto held = flow.borrows.find(keeper);
    // (What an element of it holds is what it does.)
    if (!llvm::all_of(target.loans, [&](const Loan &loan) {
          return (loan.root.variable() == keeper && localRoot(loan.root)) ||
                 (held != flow.borrows.end() &&
                  llvm::any_of(held->second.loans, [&](const Loan &each) {
                    return each.root.same(loan.root);
                  }));
        }))
      return nullptr;
    return keeper;
  }

  /// Amendment 90: the local whose member function `call` is: the one it is
  /// called on, or the one that a chain of calls that each return a reference
  /// to a part of it leads to (`graph.add("a", f).add("b", g)`). Null for one
  /// from which a pointer, or a shared one, leads to another such object.
  [[nodiscard]] const clang::VarDecl *
  keeperOf(const Flow &flow, const Call &call, const Value &target) {
    if (call.method != nullptr && call.method->isStatic())
      return nullptr;
    if (const clang::VarDecl *own = ownObject(call.object)) {
      // (One that has no place for a callable puts it in what it refers to:
      // `struct Registrar { Bus &bus; void on(Callback f); }`.)
      const clang::QualType type = typeOf(*own);
      llvm::SmallVector<clang::QualType, 4> others;
      if (kinds.tracked(type) && !kinds.holdsErased(type) &&
          kinds.pointees(type, others, /*all=*/true) &&
          llvm::any_of(others, [&](clang::QualType to) {
            return !to.isConstQualified() && !to->isFunctionType() &&
                   kinds.holdsErased(to);
          })) {
        // (Nor in what it was given before.)
        Value places = viewOf(flow, target);
        llvm::erase_if(places.loans, [&](const Loan &loan) {
          return localRoot(loan.root) &&
                 (loan.root.variable() == nullptr ||
                  !kinds.holdsErased(typeOf(*loan.root.variable())));
        });
        return localKeeper(flow, places);
      }
      return own;
    }
    if (call.object != nullptr && loadsPointers(objectType(call)))
      if (const clang::VarDecl *owner = ownedBy(call.object))
        return owner;
    if (call.object == nullptr || !call.object->isGLValue() ||
        !llvm::isa<clang::CXXMemberCallExpr, clang::CXXOperatorCallExpr>(
            call.object->IgnoreParenImpCasts()))
      return nullptr;
    const clang::VarDecl *keeper = localKeeper(flow, target);
    if (keeper == nullptr)
      return nullptr;
    const clang::QualType type = objectType(call);
    llvm::SmallVector<clang::QualType, 4> others;
    if (!kinds.pointees(typeOf(*keeper), others, /*all=*/true) ||
        llvm::any_of(others,
                     [&](clang::QualType to) {
                       return kinds.reaches(to, type) ||
                              CxxKinds::related(to, type);
                     }) ||
        llvm::any_of(target.loans, [&](const Loan &loan) {
          const clang::VarDecl *from = loan.root.variable();
          return from == nullptr || (from->getCanonicalDecl() != keeper &&
                                     kinds.reaches(typeOf(*from), type));
        }))
      return nullptr;
    return keeper;
  }

  /// The local that `given`, a callable in an aggregate, ends up in: one made
  /// from the aggregate, or one that it is put in by the library or assigned
  /// to. Null for any other place.
  [[nodiscard]] const clang::VarDecl *localSink(const clang::Expr *given) {
    const clang::Stmt *at = given;
    while (const clang::Stmt *up = parents.getParent(at)) {
      if (llvm::isa<clang::ImplicitCastExpr, clang::CXXFunctionalCastExpr,
                    clang::ExprWithCleanups, clang::MaterializeTemporaryExpr,
                    clang::CXXBindTemporaryExpr, clang::ParenExpr,
                    clang::InitListExpr, clang::CXXStdInitializerListExpr>(
              up)) {
        at = up;
        continue;
      }
      if (const auto *made = llvm::dyn_cast<clang::CXXConstructExpr>(up)) {
        if (!kinds.holdsErased(made->getType()) ||
            !(isLibrary(*made->getConstructor()) ||
              made->getConstructor()->isCopyOrMoveConstructor()))
          return nullptr;
        at = up;
        continue;
      }
      if (llvm::isa<clang::DeclStmt>(up)) {
        const clang::VarDecl *made = declaredBy(llvm::cast<clang::Expr>(at));
        return made != nullptr && ownLocal(*made) ? made->getCanonicalDecl()
                                                  : nullptr;
      }
      const auto *plain = llvm::dyn_cast<clang::CallExpr>(up);
      if (plain == nullptr)
        return nullptr;
      const Call call = describe(*plain);
      const clang::CXXMethodDecl *method = call.method;
      if (call.object == nullptr || method == nullptr || at == call.object ||
          method->isStatic() || (isLibrary(*method) && !keepsArguments(call)))
        return nullptr;
      // (`graph.add({"a", f}).add({"b", g})`: `keeperOf` sees whether it is
      // the one local, where it is called.)
      const clang::Expr *object = call.object;
      if (!isLibrary(*method))
        while (const auto *before = llvm::dyn_cast<clang::CXXMemberCallExpr>(
                   object->IgnoreParenImpCasts())) {
          if (!before->isGLValue() ||
              !CxxKinds::related(before->getObjectType(), before->getType()))
            break;
          object = before->getImplicitObjectArgument();
        }
      const clang::VarDecl *local = localWith(object);
      return local != nullptr && ownLocal(*local) &&
                     !local->getType()->isReferenceType() &&
                     !CxxKinds::pointerLike(local->getType()) &&
                     kinds.holdsErased(local->getType())
                 ? local->getCanonicalDecl()
                 : nullptr;
    }
    return nullptr;
  }

  /// `keeper` keeps the lambdas `given` is, or holds.
  void keepLambdas(const Flow &flow, const clang::VarDecl &keeper,
                   const clang::Expr *given) {
    llvm::SmallVector<const clang::LambdaExpr *, 4> all = lambdasOf(given);
    llvm::append_range(all, keptAt(flow, given));
    auto &lambdas = keptLambdas[keeper.getCanonicalDecl()];
    for (const clang::LambdaExpr *lambda : all)
      if (!llvm::is_contained(lambdas, lambda))
        lambdas.push_back(lambda);
  }

  /// `member` is a function that may change another object of its class:
  /// `f.swap(g)`.
  [[nodiscard]] static bool takesAnother(const clang::ValueDecl &member) {
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&member);
    return method != nullptr &&
           llvm::any_of(method->parameters(),
                        [&](const clang::ParmVarDecl *parameter) {
                          const clang::QualType type = parameter->getType();
                          return type->isLValueReferenceType() &&
                                 !type->getPointeeType().isConstQualified() &&
                                 type->getPointeeType()->getAsCXXRecordDecl() ==
                                     method->getParent();
                        });
  }

  /// `variable`, a local callable or a container of them, is given by reference
  /// to what may put another's callable in it.
  [[nodiscard]] bool exchanged(const clang::VarDecl &variable) {
    if (!kinds.holdsErased(typeOf(variable)))
      return false;
    return !everyUse(
        function.getBody(), variable, [&](const clang::DeclRefExpr &use) {
          const clang::Stmt *up = parents.getParentIgnoreParens(&use);
          if (const auto *member =
                  llvm::dyn_cast_or_null<clang::MemberExpr>(up))
            return !takesAnother(*member->getMemberDecl());
          return !llvm::isa_and_nonnull<clang::CallExpr>(up) ||
                 llvm::isa<clang::CXXOperatorCallExpr>(up);
        });
  }

  /// The lambdas kept by the local that `expression` names, points to, or
  /// names an element of (`tasks[0]`; `task`, in a loop over `tasks`).
  [[nodiscard]] llvm::SmallVector<const clang::LambdaExpr *, 4>
  keptAt(const Flow &flow, const clang::Expr *expression) {
    llvm::SmallVector<const clang::LambdaExpr *, 4> lambdas(keptIn(expression));
    if (expression == nullptr)
      return lambdas;
    const clang::QualType type = expression->getType();
    const bool pointer = type->isPointerType() || iterator(type).has_value();
    if (!pointer && !(expression->isGLValue() && kinds.holdsErased(type)))
      return lambdas;
    const Value place =
        pointer ? points(flow, expression) : object(flow, expression);
    const auto add = [&](const clang::VarDecl *variable) {
      if (const auto found = keptLambdas.find(variable->getCanonicalDecl());
          found != keptLambdas.end())
        for (const clang::LambdaExpr *lambda : found->second)
          if (!llvm::is_contained(lambdas, lambda))
            lambdas.push_back(lambda);
    };
    for (const Loan &loan : place.loans)
      if (const clang::VarDecl *variable = loan.root.variable()) {
        add(variable);
        // (One that is swapped, or changed through a reference, may hold what
        // another one was given.)
        if (exchanged(*variable))
          for (const clang::VarDecl *other :
               llvm::to_vector(llvm::make_first_range(keptLambdas)))
            if (clang::ASTContext::hasSameUnqualifiedType(typeOf(*other),
                                                          typeOf(*variable)))
              add(other);
      }
    return lambdas;
  }

  void keepLambda(const clang::VarDecl *keeper, const clang::Expr *given) {
    const clang::LambdaExpr *lambda = lambdaOf(given);
    if (keeper == nullptr || lambda == nullptr)
      return;
    auto &lambdas = keptLambdas[keeper->getCanonicalDecl()];
    if (!llvm::is_contained(lambdas, lambda))
      lambdas.push_back(lambda);
  }

  /// The local a construction initializes where it is declared.
  [[nodiscard]] const clang::VarDecl *
  declaredBy(const clang::Expr *construct) const {
    const clang::Stmt *parent = parents.getParent(construct);
    while (parent != nullptr &&
           llvm::isa<clang::ExprWithCleanups, clang::CXXBindTemporaryExpr,
                     clang::ParenExpr>(parent))
      parent = parents.getParent(parent);
    const auto *declaration = llvm::dyn_cast_or_null<clang::DeclStmt>(parent);
    return declaration == nullptr || !declaration->isSingleDecl()
               ? nullptr
               : llvm::dyn_cast<clang::VarDecl>(declaration->getSingleDecl());
  }

  /// The lambdas a local keeper named by `expression` (or a pointer to
  /// one) keeps.
  [[nodiscard]] llvm::ArrayRef<const clang::LambdaExpr *>
  keptIn(const clang::Expr *expression) {
    if (expression == nullptr)
      return {};
    expression = strip(expression)->IgnoreParenImpCasts();
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(expression);
        unary != nullptr && unary->getOpcode() == clang::UO_AddrOf)
      expression = unary->getSubExpr()->IgnoreParenImpCasts();
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(expression);
    const clang::VarDecl *variable =
        named == nullptr ? nullptr : variableOf(*named);
    if (variable == nullptr)
      return {};
    const auto found = keptLambdas.find(variable->getCanonicalDecl());
    return found == keptLambdas.end()
               ? llvm::ArrayRef<const clang::LambdaExpr *>()
               : llvm::ArrayRef<const clang::LambdaExpr *>(found->second);
  }

  /// A local that is constructed where it is declared.
  [[nodiscard]] bool declaresLocal(const clang::Expr *construct) const {
    const clang::Stmt *parent = parents.getParent(construct);
    while (parent != nullptr &&
           llvm::isa<clang::ExprWithCleanups, clang::CXXBindTemporaryExpr,
                     clang::ParenExpr>(parent))
      parent = parents.getParent(parent);
    const auto *declaration = llvm::dyn_cast_or_null<clang::DeclStmt>(parent);
    if (declaration == nullptr || !declaration->isSingleDecl())
      return false;
    const auto *variable =
        llvm::dyn_cast<clang::VarDecl>(declaration->getSingleDecl());
    return variable != nullptr && variable->hasLocalStorage() &&
           strip(variable->getInit()) == construct;
  }

  void assign(Flow &flow, const clang::BinaryOperator &binary) {
    const clang::Expr *left = binary.getLHS()->IgnoreParens();
    if (!left->getType()->isPointerType() ||
        left->getType()->isFunctionPointerType())
      return;
    const Value value = pointee(flow, binary.getRHS());
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(left))
      if (const clang::VarDecl *variable = variableOf(*named);
          variable != nullptr && variable->hasLocalStorage() &&
          !typeOf(*variable)->isReferenceType()) {
        intoCapture(*variable, value, binary.getOperatorLoc());
        flow.borrows[variable->getCanonicalDecl()] = {.loans = value.loans,
                                                      .reference =
                                                          value.reference,
                                                      .shared = value.shared,
                                                      .end = {}};
        // RFC 0046 §6: the guards taken through it were on another object.
        llvm::erase_if(flow.guards, [&](const HeldGuard &held) {
          return held.object == variable->getCanonicalDecl();
        });
        // What was moved out through it was another object's.
        unmove(flow, {variable->getCanonicalDecl(), nullptr});
        return;
      }
    // (What a member pointed to was closed.)
    if (const std::optional<Place> place = placeOf(left))
      unmove(flow, *place);
    // RFC 0053 §5: a pointer member of a local the flow follows (a struct
    // of a pointer) that is assigned the address of a local: the struct
    // does not outlive it. (Its pointer is a reference otherwise, RFC 0044
    // §8, tested where it is loaded.)
    if (const clang::VarDecl *holder = memberOfLocal(left);
        holder != nullptr && kinds.tracked(holder->getType())) {
      noteStored(value, binary.getOperatorLoc());
      intoCapture(*holder, value, binary.getOperatorLoc());
      for (const Loan &loan : value.loans)
        if (localRoot(loan.root)) {
          Borrow &borrow = flow.borrows[holder];
          if (!llvm::is_contained(borrow.loans, loan))
            borrow.loans.push_back(loan);
        }
    }
    const Value target = object(flow, left);
    keepWithin(flow, target, value);
    if (outside(target)) {
      storedOutside(target, value, binary.getOperatorLoc(), spell(left, ast),
                    /*viewTarget=*/false, left->getType(), {},
                    /*pointer=*/true);
      switchingStore(value, binary.getOperatorLoc(), spell(left, ast),
                     left->getType()->getPointeeType());
      keepsGiven(flow, target, value, left->getType());
    }
  }

  /// Amendment 20: an exception is caught where the rules do not follow it.
  void thrown(const Flow &flow, const clang::CXXThrowExpr &expression) {
    const clang::Expr *operand = expression.getSubExpr();
    if (operand == nullptr || !kinds.tracked(operand->getType()))
      return;
    const Value value = held(flow, operand->getType(), operand);
    for (const Loan &loan : value.loans) {
      if (loan.root.kind == RootKind::Global && !ofThread(loan) &&
          loan.depth == 0)
        continue;
      error(expression.getThrowLoc(), rule::Escape,
            "the exception holds a borrow of " + nameOf(loan.root) +
                ", which may not live where it is caught",
            expression.getThrowLoc(),
            "throw what owns its data (a 'std::string')");
      return;
    }
  }

  /// `std::initializer_list`: a library view whose only members point at
  /// the array of `const` elements the compiler made for it.
  [[nodiscard]] static bool initializerList(clang::QualType type) {
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || !isLibrary(*record) || !record->hasDefinition())
      return false;
    return llvm::any_of(
               record->getDefinition()->fields(),
               [](const clang::FieldDecl *field) {
                 return field->getType()->isPointerType() &&
                        field->getType()->getPointeeType().isConstQualified();
               }) &&
           llvm::isa<clang::ClassTemplateSpecializationDecl>(record) &&
           record->getDefinition()->field_begin() !=
               record->getDefinition()->field_end() &&
           std::next(record->getDefinition()->field_begin(), 2) ==
               record->getDefinition()->field_end();
  }

  /// The local a `return` names, through the copy or move that returns it.
  [[nodiscard]] static const clang::Expr *
  returnedName(const clang::Expr *expression) {
    expression = strip(expression);
    while (const auto *construct =
               llvm::dyn_cast_or_null<clang::CXXConstructExpr>(expression)) {
      if (construct->getNumArgs() != 1)
        break;
      expression = strip(construct->getArg(0)->IgnoreParenImpCasts());
    }
    return expression;
  }

  /// The fix of an error at `statement`: `parameter` says that the result
  /// borrows from it.
  void wantBound(const clang::ReturnStmt &statement,
                 const clang::ParmVarDecl &parameter) {
    kinds.want(statement.getReturnLoc(), {.kind = Want::Kind::Lifetime,
                                          .declaration = &parameter,
                                          .expression = nullptr,
                                          .keeper = nullptr,
                                          .subjects = {},
                                          .into = true});
  }

  void returned(Flow &flow, const clang::ReturnStmt &statement) {
    const clang::Expr *expression = statement.getRetValue();
    const clang::QualType type = function.getReturnType();
    // (A number is no borrow, whatever it is a part of: `return added;`.)
    if (expression == nullptr || type->isArithmeticType() ||
        type->isEnumeralType())
      return;
    if (observed != nullptr && !type->isVoidType() && kinds.holdsErased(type))
      observed->hides = true;
    Value value;
    if (kinds.tracked(type)) {
      value = held(flow, type, expression);
      if (const clang::VarDecl *moved = movedWhole(expression))
        llvm::erase_if(value.loans, [&](const Loan &loan) {
          return goesAlong(loan, *moved, type);
        });
      if (observed != nullptr)
        observed->result.add(value);
      observeReturn(value, *expression);
      if (observed != nullptr)
        noteOwn(value, observed->given);
    } else if (const clang::VarDecl *keeper =
                   ownObject(returnedName(expression))) {
      // A local that kept what it was passed (§7).
      if (const auto found = flow.borrows.find(keeper);
          found != flow.borrows.end())
        value.loans = found->second.loans;
    } else {
      value = keptBy(flow, returnedName(expression));
    }
    llvm::erase_if(value.loans, [&](const Loan &loan) {
      return outlivesRoot(type, loan.root);
    });
    // Amendment 83: a copy of a callable of an object that may have captured
    // it.
    if (!CxxKinds::pointerLike(type) && !kinds.pureView(type))
      if (const auto *const own = llvm::find_if(
              value.loans,
              [](const Loan &loan) { return loan.root.except != nullptr; });
          own != value.loans.end()) {
        strayOwn(own->root, statement.getReturnLoc(),
                 "what is returned is a copy of a callable");
        return;
      }
    // §7: a callable returned in a type that hides its captures owns them.
    // (So does a copy of one that a parameter's object holds: a caller reads
    // the result as holding what its locals were given.)
    const clang::Expr *source = returnedName(expression);
    const bool copies = source != nullptr && source->isGLValue() &&
                        kinds.erased(source->getType()) &&
                        !kinds.view(source->getType()) &&
                        !llvm::isa<clang::DeclRefExpr>(source);
    if (!type->isReferenceType() && kinds.erased(type) && !kinds.view(type))
      for (const Loan &loan : value.loans) {
        // A callable the function was handed and passes on is the
        // caller's.
        const bool handed = loan.root.beyond &&
                            loan.root.variable() != nullptr &&
                            kinds.erased(loan.root.variable()->getType());
        if (localRoot(loan.root) || handed || copies)
          continue;
        // (A `std::future` is no callable, and shares what made it holds.)
        const bool callable = CxxKinds::anyCallable(type);
        const char *advice = "return a copy that owns its data, or a type that "
                             "shows the borrow";
        if (callable)
          advice = "capture by value what the callable needs ('[name]', "
                   "'[value = member_]', a 'std::shared_ptr'), so that it owns "
                   "what it uses";
        else if (const auto *given = llvm::dyn_cast_or_null<clang::ParmVarDecl>(
                     loan.root.variable());
                 given != nullptr && loan.root.beyond &&
                 CxxKinds::anyLambda(typeOf(*given).getNonReferenceType()))
          // (The template is right, and the lambda that it was given is not.)
          advice = "capture by value, in the lambda that is given for it, what "
                   "that needs ('[name]', a 'std::shared_ptr')";
        else if (CxxKinds::future(type))
          advice = "make it from an object of this function's own (a local "
                   "'std::packaged_task' or 'std::promise')";
        error(statement.getReturnLoc(), rule::Escape,
              callable
                  ? "the callable that is returned captures " +
                        nameOf(loan.root) +
                        " by reference, and its type does not show it"
                  : "what is returned may hold a borrow of " +
                        std::string(loan.root.beyond ? "what " : "") +
                        nameOf(loan.root) + (loan.root.beyond ? " holds" : "") +
                        ", and its type " + typeName(type.getCanonicalType()) +
                        " does not show it",
              statement.getReturnLoc(), advice);
        return;
      }
    // RFC 0053 §8: a function that marks a parameter `lifetimebound`
    // returns a borrow only of what it marks.
    if (llvm::any_of(function.parameters(), [](const clang::ParmVarDecl *each) {
          return each->hasAttr<clang::LifetimeBoundAttr>();
        }))
      for (const Loan &loan : value.loans) {
        const auto *parameter =
            llvm::dyn_cast_or_null<clang::ParmVarDecl>(loan.root.variable());
        // Amendment 129: nor of the object, unless it says that too.
        if (loan.root.kind == RootKind::This && writtenAs == nullptr &&
            !lifetimeBoundThis(function)) {
          error(statement.getReturnLoc(), rule::Escape,
                "what is returned points into " + nameOf(loan.root) +
                    ", and only a parameter is marked WEAVEC_LIFETIMEBOUND",
                statement.getReturnLoc(),
                "write [[clang::lifetimebound]] after the parameter list too");
          return;
        }
        if (parameter == nullptr ||
            parameter->hasAttr<clang::LifetimeBoundAttr>() ||
            !CxxKinds::pointerLike(parameter->getType()))
          continue;
        if (emit)
          wantBound(statement, *parameter);
        error(statement.getReturnLoc(), rule::Escape,
              "what is returned points into " + nameOf(loan.root) +
                  ", which is not marked WEAVEC_LIFETIMEBOUND",
              statement.getReturnLoc(),
              "mark the parameter it returns from WEAVEC_LIFETIMEBOUND, and "
              "only that one");
        return;
      }
    // RFC 0053 §6 (its Unresolved question 3): a value is returned with a
    // borrow of a parameter only if its type shows it (as its caller reads
    // the result: a member could name what the parameter reaches) or the
    // parameter is marked `lifetimebound` (a `std::unique_ptr<Base>` of a
    // derived class that holds a reference).
    if (const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
        record != nullptr && !type->isReferenceType() && !kinds.erased(type))
      for (const Loan &loan : value.loans) {
        const auto *parameter =
            llvm::dyn_cast_or_null<clang::ParmVarDecl>(loan.root.variable());
        if (parameter == nullptr || !ownLocal(*parameter) ||
            parameter->hasAttr<clang::LifetimeBoundAttr>() ||
            shows(record, *parameter, loan))
          continue;
        // Amendment 125: what a caller gives a parameter marked
        // `WEAVEC_ESCAPES` is one whose address may be kept, as a reference.
        const bool itself = loan.depth == 0 && !loan.deeper &&
                            !loan.root.beyond && loan.root.field == nullptr &&
                            CxxKinds::pointerLike(parameter->getType());
        if (itself && keeps(parameter))
          continue;
        const bool beside = unseen(record, *parameter);
        if (emit)
          wantBound(statement, *parameter);
        if (beside) {
          error(statement.getReturnLoc(), rule::Escape,
                "what is returned points into " + nameOf(loan.root) +
                    ", which the declaration of '" +
                    function.getNameAsString() + "' does not show",
                statement.getReturnLoc(),
                "mark the parameter WEAVEC_LIFETIMEBOUND, so that a caller in "
                "another file sees what the result borrows");
          return;
        }
        error(statement.getReturnLoc(), rule::Escape,
              "what is returned holds a borrow of " + nameOf(loan.root) +
                  ", which its type " + typeName(type) + " does not show",
              statement.getReturnLoc(),
              itself && kinds.refersToAliased(parameter->getType())
                  ? "mark the parameter WEAVEC_ESCAPES: what is returned "
                    "keeps a reference to an object of an aliased class"
                  : "mark the parameter WEAVEC_LIFETIMEBOUND, so that callers "
                    "see what the result borrows; or return a type whose "
                    "members show it");
        return;
      }
    // Amendment 124: nor does a caller see, in an object of a class with
    // virtual functions that a member function returns, a borrow of the object
    // or of what that refers to (`make_unique<Names>(scope_)`).
    if (const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
        record != nullptr && thisClass() != nullptr &&
        !type->isReferenceType() && !kinds.erased(type) &&
        onlyPolymorphic(type) && !lifetimeBoundThis(function) &&
        !kinds.mayBorrow(record, ast.getCanonicalTagType(thisClass())))
      for (const Loan &loan : value.loans) {
        if (loan.root.kind != RootKind::This)
          continue;
        const std::string held =
            loan.root.beyond ? "what " + nameOf(loan.root) + " refers to"
                             : nameOf(loan.root);
        error(statement.getReturnLoc(), rule::Escape,
              "what is returned holds a borrow of " + held +
                  ", which its type " + typeName(type) + " does not show",
              statement.getReturnLoc(),
              "write [[clang::lifetimebound]] after the parameter list of '" +
                  function.getNameAsString() +
                  "', so that callers see that the result borrows from its "
                  "object; or give what is returned a copy of what it needs");
        return;
      }
    // RFC 0053 §7 (D6): a caller reads a reference or pointer a function
    // of the program returns with nothing it could point into as at a
    // global, which a call of the program may assign but not destroy; so
    // one is not returned into a global, whose next value would not hold
    // it.
    if (CxxKinds::pointerLike(type))
      for (const Loan &loan : value.loans)
        if (loan.root.kind == RootKind::Global && loan.depth > 0) {
          error(statement.getReturnLoc(), rule::Escape,
                "what is returned points into " + nameOf(loan.root) +
                    ", which a call of the program may change",
                statement.getReturnLoc(),
                "return the global itself, or a copy of what is needed");
          return;
        }
    if (type->isLValueReferenceType() || type->isPointerType())
      for (const Loan &loan : value.loans) {
        const auto *parameter =
            llvm::dyn_cast_or_null<clang::ParmVarDecl>(loan.root.variable());
        if (parameter == nullptr || loan.root.beyond || !givenUp(*parameter))
          continue;
        error(statement.getReturnLoc(), rule::Escape,
              "what is returned points into " + nameOf(loan.root) +
                  ", which its caller gives up",
              statement.getReturnLoc(),
              "return a value that is moved out of it; or mark the parameter "
              "WEAVEC_LIFETIMEBOUND, so that callers see what the result "
              "borrows");
        return;
      }
    if (returnsThreads(value, type, statement.getReturnLoc()))
      return;
    // RFC 0046 §6: values leave a lock by copy or by move. (A copy of a struct
    // whose pointers are references, RFC 0058, is a value too.)
    const bool plain = ofPointers(type);
    for (const Loan &loan : value.loans)
      if (loan.root.kind == RootKind::Guard && !(plain && loan.root.beyond)) {
        const auto *const field =
            llvm::find_if(value.loans, [](const Loan &other) {
              return other.root.field != nullptr;
            });
        error(statement.getReturnLoc(), rule::Escape,
              "a reference into " +
                  (field != value.loans.end()
                       ? nameOf(field->root)
                       : std::string("a locked member")) +
                  " is returned past the lock that guards it",
              statement.getReturnLoc(),
              "return a copy: values leave a lock by copy or by move");
        return;
      }
    for (const Loan &loan : value.loans) {
      const clang::VarDecl *owner = loan.root.variable();
      if (!localRoot(loan.root) &&
          (owner == nullptr || loan.root.beyond || !soleOwner(*owner)))
        continue;
      // RFC 0052 §6: a value built from a borrow (a struct with a pointer
      // member, a list, an aliasing shared pointer, a range adaptor).
      const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
      if (record != nullptr && !kinds.viewClass(record) &&
          !kinds.erased(type)) {
        const bool list = initializerList(type);
        const std::string written = spell(expression, ast);
        error(
            statement.getReturnLoc(), rule::Escape,
            list ? "the 'std::initializer_list' that is returned points "
                   "into the array its braces made, which does not outlive "
                   "the function"
                 : (written.size() <= 40 ? written : std::string("the value")) +
                       " holds a borrow of " + nameOf(loan.root) +
                       " and is returned",
            statement.getReturnLoc(),
            list ? "return a container that owns its elements "
                   "('std::vector', 'std::array')"
                 : "return what owns its data, or take " + nameOf(loan.root) +
                       " as a parameter so that the caller keeps it" +
                       heldBy(type));
        return;
      }
      const bool whole = CxxKinds::pointerLike(type) && loan.depth == 0;
      error(statement.getReturnLoc(), rule::Escape,
            whole ? "a " +
                        std::string(type->isReferenceType() ? "reference"
                                                            : "pointer") +
                        " to " + nameOf(loan.root) +
                        " is returned, and it does not outlive the function"
                  : "what is returned points into " + nameOf(loan.root) +
                        ", which does not outlive the function",
            statement.getReturnLoc(),
            besidePart(*expression, loan, type)
                .value_or("return by value something that owns its data, or "
                          "take " +
                          nameOf(loan.root) +
                          " as a parameter so that the caller keeps it" +
                          (CxxKinds::pointerLike(type) ? "" : heldBy(type))));
      return;
    }
  }

  /// The note of a local that is returned with a view, in one of its members,
  /// of another: `parsed.first = parsed.text; return parsed;`.
  [[nodiscard]] std::optional<std::string>
  besidePart(const clang::Expr &returned, const Loan &part,
             clang::QualType type) {
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
        returned.IgnoreUnlessSpelledInSource());
    const clang::FieldDecl *member =
        part.root.field == nullptr || named == nullptr ||
                named->getDecl() != part.root.variable()
            ? nullptr
            : kinds.borrowingMember(type);
    if (member == nullptr || member->getParent()->isLambda())
      return std::nullopt;
    return besideNote(part, member->getType(), member->getNameAsString());
  }

  /// An object of class `record` could borrow what the views in one of type
  /// `given` point to, and nothing of that one itself.
  [[nodiscard]] bool onlyThrough(const clang::CXXRecordDecl *record,
                                 clang::QualType given) {
    return record != nullptr && !kinds.mayBorrow(record, given) &&
           kinds.mayBorrowThrough(record, given);
  }

  /// Amendment 129: `parameter`, a reference, is one that a caller in another
  /// file does not take a result of class `record` to point into: the function
  /// is a member, or was given a view that the result can be of.
  [[nodiscard]] bool unseen(const clang::CXXRecordDecl *record,
                            const clang::ParmVarDecl &parameter) {
    const clang::QualType given = parameter.getType().getNonReferenceType();
    if (!parameter.getType()->isReferenceType() || showsBody(function) ||
        (kinds.tracked(given) && onlyThrough(record, given)))
      return false;
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
    return (method != nullptr && !method->isStatic()) ||
           llvm::any_of(
               function.parameters(), [&](const clang::ParmVarDecl *other) {
                 const clang::QualType type = other->getType();
                 return !type->isReferenceType() &&
                        !type->isFunctionPointerType() &&
                        (type->isPointerType()
                             ? kinds.mayBorrow(record, type->getPointeeType())
                             : kinds.tracked(type) &&
                                   kinds.mayBorrowThrough(record, type));
               });
  }

  /// Whether a caller that reads a result of class `record` by its type
  /// (`result`) sees the borrow `loan` of `parameter` in it.
  [[nodiscard]] bool shows(const clang::CXXRecordDecl *record,
                           const clang::ParmVarDecl &parameter,
                           const Loan &loan) {
    const clang::QualType type = parameter.getType();
    if (kinds.hidesBorrows(record) || unseen(record, parameter))
      return false;
    // What a shared pointer owns, another made from it owns too.
    if (CxxKinds::shared(record) &&
        CxxKinds::shared(type.getNonReferenceType()->getAsCXXRecordDecl()))
      return true;
    if (type->isPointerType())
      return kinds.mayBorrow(record, type->getPointeeType());
    if (type->isReferenceType())
      return kinds.mayBorrow(record, type->getPointeeType()) ||
             (loan.root.beyond &&
              kinds.mayBorrowThrough(record, type->getPointeeType()));
    return !kinds.tracked(type) || kinds.mayBorrowThrough(record, type);
  }

  /// Amendment 85: a callable of an aggregate that a local is made from, or
  /// keeps, is one the function sees.
  bool keptByLocal(const Flow &flow, const clang::Expr *given) {
    const clang::VarDecl *local = localSink(given);
    if (local != nullptr)
      keepLambdas(flow, *local, given);
    return local != nullptr;
  }

  /// RFC 0052 §5.3: a callable that initializes a member or an element of
  /// an aggregate is kept by it.
  void keptInList(const Flow &flow, const clang::InitListExpr &list) {
    const clang::CXXRecordDecl *record = list.getType()->getAsCXXRecordDecl();
    if (record != nullptr && record->hasDefinition() &&
        list.getType()->isAggregateType() && !record->isUnion()) {
      auto field = record->field_begin();
      for (unsigned i = record->getNumBases();
           i < list.getNumInits() && field != record->field_end(); ++i, ++field)
        if (keepsCallables(field->getType()) &&
            !keptByLocal(flow, list.getInit(i)))
          keptCallable(flow, list.getInit(i), list.getInit(i)->getExprLoc(),
                       "'" + field->getNameAsString() + "'");
      const auto members = [&](llvm::function_ref<void(const clang::FieldDecl &,
                                                       const clang::Expr *)>
                                   visit) {
        unsigned at = record->getNumBases();
        for (const clang::FieldDecl *each : record->fields())
          if (at < list.getNumInits())
            visit(*each, list.getInit(at++));
      };
      members([&](const clang::FieldDecl &each, const clang::Expr *given) {
        checkApart(flow, *record, each, given, members);
      });
      return;
    }
    if (const clang::ArrayType *array = ast.getAsArrayType(list.getType());
        array != nullptr && keepsCallables(array->getElementType()))
      for (const clang::Expr *init : list.inits())
        if (!keptByLocal(flow, init))
          keptCallable(flow, init, init->getExprLoc(),
                       "an element of an array");
  }

  /// Amendment 107: a change of what `changer` refers to, a member of a struct,
  /// is taken in a function that is given the struct to leave what `other`
  /// refers to: a reference, which stays what it was made with, or a type
  /// that only a derived class could own.
  [[nodiscard]] bool heldApart(clang::QualType changer, clang::QualType other) {
    return other->isReferenceType() ||
           !endsThroughMember(changer, other, /*written=*/true);
  }
  [[nodiscard]] bool endsThroughMember(clang::QualType changer,
                                       clang::QualType other, bool written) {
    if (changer->isReferenceType())
      changer = ast.getPointerType(changer->getPointeeType());
    return kinds.endsThrough(changer, other, written);
  }

  /// What may change through a member of type `type` that is made from `made`:
  /// what it refers to, and what that does (a callable, an object of a class
  /// with reference members).
  [[nodiscard]] Value memberChanges(const Flow &flow, clang::QualType type,
                                    const clang::Expr *made) {
    if (CxxKinds::anyCallable(type)) {
      Value moved;
      Value changes = changedBy(flow, made, &moved);
      changes.add(moved);
      return changes;
    }
    Value changes = held(flow, type, made);
    if (type->isReferenceType() && writable(type))
      changes.add(onlyPolymorphic(type) ? known(flow, made)
                                        : viewOf(flow, object(flow, made)));
    return deepen(flow, std::move(changes));
  }

  /// Amendment 107: `given` makes the member `field` of an object of
  /// `record`, whose other members `each` visits: what one of those can change
  /// must not hold what this one refers to.
  void checkApart(
      const Flow &flow, const clang::CXXRecordDecl &record,
      const clang::FieldDecl &field, const clang::Expr *given,
      llvm::function_ref<void(llvm::function_ref<void(const clang::FieldDecl &,
                                                      const clang::Expr *)>)>
          each) {
    if (!emit || !field.getType()->isReferenceType() || isLibrary(record))
      return;
    const Value refers = held(flow, field.getType(), given);
    bool found = false;
    each([&](const clang::FieldDecl &other, const clang::Expr *made) {
      const clang::QualType type = other.getType();
      if (found || &other == &field || made == nullptr ||
          !(type->isReferenceType()
                ? !type->getPointeeType().isConstQualified()
                : (type->isPointerType() || kinds.tracked(type))))

        return;
      // (An object and what it owns; or the object, or a part of it, twice.)
      const bool callable = CxxKinds::anyCallable(type);
      const bool within = callable || endsThroughMember(type, field.getType(),
                                                        /*written=*/false);
      const bool twice =
          (type->isReferenceType() || callable) &&
          kinds.holdsOwners(field.getType()->getPointeeType()) &&
          (field.getType()->getPointeeType().isConstQualified() || callable ||
           field.getFieldIndex() > other.getFieldIndex());
      const Value changed = memberChanges(flow, type, made);
      for (const Loan &mine : changed.loans)
        for (const Loan &theirs : refers.loans)
          if (!found && mine.root.kind != RootKind::Guard &&
              (theirs.depth > mine.depth
                   ? within
                   : twice && theirs.depth == 0 && mine.depth == 0) &&
              mine.root.overlaps(theirs.root)) {
            found = true;
            const std::string name = other.getNameAsString();
            error(given->getExprLoc(), rule::CallAlias,
                  spell(given, ast) +
                      (theirs.depth > mine.depth
                           ? " points into " + nameOf(mine.root) + ", which"
                           : std::string(" is what, or a part of what,")) +
                      " '" + record.getNameAsString() +
                      "' may change through its member '" + name + "'",
                  other.getLocation(),
                  (llvm::Twine("a function that is given both takes them to be "
                               "apart: leave '") +
                   field.getName() + "' out, and find it through '" + name +
                   "' where it is used (by an index or a key); or let '" +
                   name + "' refer to what is 'const'")
                      .str());
          }
    });
  }

  /// The struct that a variable is, or refers to.
  [[nodiscard]] static const clang::CXXRecordDecl *
  recordOf(clang::QualType type) {
    type = type.getNonReferenceType();
    if (type->isPointerType())
      type = type->getPointeeType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    return record == nullptr ? nullptr : record->getDefinition();
  }

  /// Amendment 107: `loan` is of what one member refers to of a parameter that
  /// is a struct of references, and `object`, which changes, of what another
  /// one does. (`borrow`, which holds it, may be the struct or a copy, or a
  /// lambda that captured it: the loan is then of all it refers to.)
  [[nodiscard]] bool anotherMember(const clang::VarDecl &borrow,
                                   const Loan &loan, const Loan &object) {
    const clang::VarDecl *holder = loan.root.variable();
    if (!loan.root.beyond || !object.root.beyond || loan.deeper ||
        holder == nullptr || holder != object.root.variable() ||
        !llvm::isa<clang::ParmVarDecl>(holder))
      return false;
    const clang::CXXRecordDecl *record = recordOf(typeOf(*holder));
    if (record == nullptr || isLibrary(*record) || record->getNumBases() != 0)
      return false;
    const clang::FieldDecl *changed = object.root.field;
    const clang::FieldDecl *kept = loan.root.field;
    if ((changed != nullptr &&
         !llvm::is_contained(record->fields(), changed)) ||
        (kept != nullptr && !llvm::is_contained(record->fields(), kept)))
      return false;
    // (All that the struct may change, for a function that is given it: not
    // what a reference to `const` names.)
    if (changed == nullptr)
      return kept != nullptr && kept->getType()->isReferenceType() &&
             kept->getType()->getPointeeType().isConstQualified() &&
             !kinds.mutableOwners(kept->getType()->getPointeeType());
    const clang::CXXRecordDecl *of = recordOf(typeOf(borrow));
    return kept == nullptr && of != nullptr &&
           (of == record || of->isLambda()) &&
           llvm::all_of(record->fields(), [&](const clang::FieldDecl *other) {
             // (A plain pointer among them is a reference, RFC 0058.)
             return other == changed || !mayBorrowFrom(other->getType()) ||
                    (other->getType()->isPointerType() &&
                     !hasAnnotation(annotationsOf(other->getType(), ast),
                                    BorrowedAnnotation)) ||
                    heldApart(changed->getType(), other->getType());
           });
  }

  /// Amendment 109: `loan` is of what one parameter refers to, a struct or an
  /// object of a class, and `object`, which changes, of what another one does.
  /// Both may refer to one object that owns what `borrow` names (a parser and
  /// a checker with one list of errors), which their caller accepts.
  [[nodiscard]] bool shareOwner(const clang::VarDecl &borrow, const Loan &loan,
                                const Loan &object) {
    if (!loan.root.beyond || !object.root.beyond ||
        loan.root.variable() == &borrow || loan.root.overlaps(object.root))
      return false;
    clang::QualType keeper = holderOf(loan.root);
    clang::QualType changer = holderOf(object.root);
    if (keeper.isNull() || changer.isNull())
      return false;
    const bool members = loan.root.kind == object.root.kind &&
                         loan.root.base == object.root.base;
    if (members) {
      // (Two members of one object, which refer to what they were made from:
      // `checkApart` keeps that apart, but not what two of those share. One
      // of a member's own is what that refers to.)
      if (sameClass(loan.root.field, object.root.field)) {
        keeper = holderOf(keeper.getNonReferenceType());
        changer = holderOf(changer.getNonReferenceType());
      }
      if (keeper.isNull() || changer.isNull())
        return false;
    }
    return kinds.endsShared(keeper, changer, typeOf(borrow),
                            /*known=*/!members && loan.root.field != nullptr);
  }

  [[nodiscard]] static bool sameClass(const clang::FieldDecl *one,
                                      const clang::FieldDecl *other) {
    return one == nullptr || other == nullptr ||
           one->getParent()->getCanonicalDecl() ==
               other->getParent()->getCanonicalDecl();
  }

  /// The type of the parameter, or of the function's object, whose reference
  /// members lead to `root`; null for another root.
  [[nodiscard]] clang::QualType holderOf(const Root &root) {
    clang::QualType type;
    // (The member it is, where that is known.)
    if (root.field != nullptr) {
      const clang::QualType member = root.field->getType();
      return member->isReferenceType() || member->isPointerType()
                 ? member
                 : holderOf(member);
    }
    if (root.kind == RootKind::This && thisClass() != nullptr)
      type = ast.getCanonicalTagType(thisClass());
    else if (const auto *parameter =
                 llvm::dyn_cast_or_null<clang::ParmVarDecl>(root.variable()))
      type = typeOf(*parameter).getNonReferenceType();
    return type.isNull() ? type : holderOf(type);
  }
  [[nodiscard]] static clang::QualType holderOf(clang::QualType type) {
    if (type->isPointerType())
      type = type->getPointeeType();
    return type->isRecordType() && !isLibrary(*type->getAsCXXRecordDecl())
               ? type
               : clang::QualType();
  }

  /// Amendment 84: `init` makes an object that holds nothing: `{}`.
  [[nodiscard]] static bool makesEmpty(const clang::Expr *init) {
    init = strip(init);
    if (const auto *member =
            llvm::dyn_cast_or_null<clang::CXXDefaultInitExpr>(init))
      return makesEmpty(member->getExpr());
    if (init != nullptr)
      init = strip(init->IgnoreImplicit());
    if (const auto *list = llvm::dyn_cast_or_null<clang::InitListExpr>(init))
      return list->getNumInits() == 0;
    if (const auto *made =
            llvm::dyn_cast_or_null<clang::CXXConstructExpr>(init)) {
      if (made->getNumArgs() == 1 &&
          made->getConstructor()->isCopyOrMoveConstructor())
        return makesEmpty(made->getArg(0));
      return llvm::all_of(made->arguments(), [](const clang::Expr *each) {
        return llvm::isa<clang::CXXDefaultArgExpr>(each);
      });
    }
    return llvm::isa_and_nonnull<clang::ImplicitValueInitExpr,
                                 clang::CXXScalarValueInitExpr>(init);
  }

  /// Amendment 84: `call` may store in the members of `*this` it is given a
  /// way to change: its object, a view or a callable that reaches them, what
  /// it is passed by reference.
  void mayFill(Flow &flow, const Call &call, const Value &target) {
    if (flow.empty.empty())
      return;
    const auto all = [&](const Value &value) {
      for (const Loan &loan : value.loans)
        fills(flow, loan.root);
    };
    if (call.object != nullptr) {
      if (call.method == nullptr || !call.method->isConst())
        all(target);
      if (kinds.tracked(objectType(call)))
        all(points(flow, call.object));
    }
    for (const Call::Argument &argument : call.arguments) {
      const clang::QualType type = argument.expression->getType();
      const clang::ParmVarDecl *parameter = argument.parameter;
      if (argument.expression->isGLValue() &&
          (parameter == nullptr ||
           (parameter->getType()->isReferenceType() &&
            !parameter->getType()->getPointeeType().isConstQualified())))
        all(object(flow, argument.expression));
      if (CxxKinds::pointerLike(type) || kinds.tracked(type) ||
          CxxKinds::anyCallable(type))
        all(points(flow, argument.expression));
    }
  }

  /// Amendment 84: `call` leaves the member of `*this` that `target` is with
  /// no view in it.
  void empties(Flow &flow, const Call &call, const Value &target) {
    if (target.loans.size() != 1 || call.object == nullptr ||
        call.method == nullptr || !isLibrary(*call.method))
      return;
    const Loan &loan = target.loans.front();
    if (loan.root.kind != RootKind::This || loan.root.beyond ||
        loan.root.field == nullptr || loan.depth != 0 ||
        llvm::is_contained(flow.empty, loan.root.field) ||
        !kinds.tracked(loan.root.field->getType()) ||
        !clang::ASTContext::hasSameUnqualifiedType(loan.root.field->getType(),
                                                   objectType(call)))
      return;
    const bool resets =
        CxxKinds::memberIs(*call.method, pointerType(call), "resets") ||
        call.method->getOverloadedOperator() == clang::OO_Equal;
    if (resets && llvm::all_of(call.arguments, [](const Call::Argument &each) {
          return makesEmpty(each.expression);
        }))
      flow.empty.push_back(loan.root.field);
  }

  void initialize(Flow &flow, const clang::CXXCtorInitializer &initializer) {
    if (const auto *constructor =
            llvm::dyn_cast<clang::CXXConstructorDecl>(&function);
        constructor != nullptr && initializer.getMember() != nullptr)
      checkApart(flow, *constructor->getParent(), *initializer.getMember(),
                 initializer.getInit(), [&](auto visit) {
                   for (const clang::CXXCtorInitializer *each :
                        constructor->inits())
                     if (each->getMember() != nullptr)
                       visit(*each->getMember(), each->getInit());
                 });
    const clang::FieldDecl *field = initializer.getMember();
    if (field == nullptr || initializer.getInit() == nullptr)
      return;
    if (!makesEmpty(initializer.getInit()))
      fills(flow, {.kind = RootKind::This, .field = field});
    // (A view of a member that was not made yet, of no object.)
    if (observed != nullptr)
      if (const MemberFacts::Change change{
              .object = {.root = {.kind = RootKind::This, .field = field},
                         .depth = 0},
              .ends = Ends::Into,
              .empty = flow.empty,
              .type = field->getType()};
          llvm::any_of(field->getParent()->fields(),
                       [&](const clang::FieldDecl *before) {
                         return before->getFieldIndex() <
                                    field->getFieldIndex() &&
                                kinds.tracked(before->getType()) &&
                                !llvm::is_contained(flow.empty, before);
                       }))
        observed->changes.push_back(change);
    const clang::QualType type = field->getType();
    // RFC 0046 §8: a constructor stores in a member too.
    if (kinds.threadRules && kinds.hides(type))
      if (const LockedClass *info = lockedMember(*field);
          info != nullptr && info->locked.contains(field)) {
        const CxxKinds::Relying noted(kinds, initializer.getSourceLocation(),
                                      emit);
        if (const std::optional<Unsent> why =
                unsent(flow, initializer.getInit()))
          unsentValue(flow, *why, "'" + field->getNameAsString() + "'");
      }
    if (keepsCallables(type) &&
        keptCallable(flow, initializer.getInit(),
                     initializer.getSourceLocation(),
                     "'" + field->getNameAsString() + "'"))
      return;
    const bool encloses = !kinds.tracked(type) && kinds.holdsErased(type);
    if ((!kinds.tracked(type) && !encloses) || type->isFunctionPointerType())
      return;
    const clang::Expr *init = initializer.getInit();
    Value value = encloses ? lentCallables(flow, init) : held(flow, type, init);
    if (encloses && settleOwn(flow, init, value))
      return;
    Value target;
    target.loans.push_back(
        {.root = {.kind = RootKind::This, .field = field}, .depth = 0});
    const bool views =
        !type->isPointerType() && viewOrErased(type) &&
        (value.loans.empty() ||
         !llvm::all_of(value.loans, [&](const Loan &loan) {
           const clang::QualType place = rootType(loan.root);
           return loan.depth == 0 && !place.isNull() &&
                  kinds.keepsAsReference(type, place.getNonReferenceType());
         }));
    const std::string name = "'" + field->getNameAsString() + "'";
    if (encloses) {
      storeCallables(target, value, initializer.getSourceLocation(), name,
                     type);
      return;
    }
    if (!views || !pointsIntoItself(target, value, type,
                                    initializer.getSourceLocation(), name))
      storedOutside(target, value, initializer.getSourceLocation(), name,
                    /*viewTarget=*/views, type, {},
                    /*pointer=*/type->isPointerType());
    keepsGiven(flow, target, value, type);
    if (type->isPointerType())
      switchingStore(value, initializer.getSourceLocation(),
                     "'" + field->getNameAsString() + "'",
                     type->getPointeeType());
  }

  void transfer(Flow &flow, const clang::Stmt *statement) {
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement)) {
      use(flow, *named);
    } else if (const auto *member =
                   llvm::dyn_cast<clang::MemberExpr>(statement)) {
      if (kinds.threadRules)
        lockedUse(flow, *member);
      if (!assigned.contains(member))
        if (const std::optional<Place> place = placeOf(member);
            place.has_value() && place->second != nullptr)
          usePlace(flow, *place, member->getMemberLoc(),
                   place->second->getNameAsString(), nullptr);
    } else if (const auto *declaration =
                   llvm::dyn_cast<clang::DeclStmt>(statement)) {
      for (const clang::Decl *declared : declaration->decls())
        if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(declared))
          declare(flow, *variable);
      // RFC 0046 §5: a loop that only joins each thread of a container
      // ends them all before anything else runs.
      if (const auto *loop = llvm::dyn_cast_or_null<clang::CXXForRangeStmt>(
              parents.getParent(declaration));
          kinds.threadRules && loop != nullptr &&
          loop->getRangeStmt() == declaration)
        if (const clang::VarDecl *holder = joinsEach(*loop)) {
          llvm::erase_if(flow.lends, [&](const auto &entry) {
            return entry.first == holder;
          });
          flow.borrows[holder].loans.clear();
        }
    } else if (const auto *binary =
                   llvm::dyn_cast<clang::BinaryOperator>(statement)) {
      if (binary->getOpcode() == clang::BO_Assign) {
        if (!flow.empty.empty())
          for (const Loan &loan : object(flow, binary->getLHS()).loans)
            fills(flow, loan.root);
        assign(flow, *binary);
      }
    } else if (const auto *list =
                   llvm::dyn_cast<clang::InitListExpr>(statement)) {
      keptInList(flow, *list);
    } else if (const auto *throws =
                   llvm::dyn_cast<clang::CXXThrowExpr>(statement)) {
      thrown(flow, *throws);
    } else if (const auto *ret = llvm::dyn_cast<clang::ReturnStmt>(statement)) {
      returned(flow, *ret);
    } else if (llvm::isa<clang::CallExpr, clang::CXXConstructExpr>(statement)) {
      call(flow, llvm::cast<clang::Expr>(statement));
    }
  }

  /// The temporaries of default arguments, which end with the statement of
  /// their call: a local that points into one is stale when it is set.
  llvm::DenseSet<const void *> defaults;
  void endDefaults(Flow &flow, clang::SourceLocation at) const {
    for (auto &[variable, borrow] : flow.borrows)
      for (const Loan &loan : borrow.loans)
        if (borrow.end.why == End::Why::None &&
            loan.root.kind == RootKind::Temp &&
            defaults.contains(loan.root.base))
          borrow.end = {
              .why = End::Why::Destroyed, .at = at, .root = loan.root};
  }

  /// The lifetime of `variable`, a local, ends at `at`.
  void endsLocal(Flow &flow, const clang::VarDecl &variable,
                 clang::SourceLocation where) {
    if (kinds.threadRules)
      ended(flow, variable, where);
    invalidate(flow, at(variable), Ends::All, End::Why::Destroyed, where,
               nullptr);
    flow.borrows.erase(&variable);
    unmove(flow, {&variable, nullptr});
  }

  /// RFC 0053, amendment 128: the locals of the `try` blocks of the function,
  /// the last declared first.
  using Locals = llvm::SmallVector<const clang::VarDecl *, 4>;
  llvm::DenseMap<const clang::CXXTryStmt *, Locals> tried;
  static void localsOf(const clang::Stmt *statement, Locals &found) {
    if (statement == nullptr || llvm::isa<clang::LambdaExpr>(statement))
      return;
    if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(statement))
      for (const clang::Decl *each : declared->decls())
        if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
            variable != nullptr && variable->hasLocalStorage())
          found.push_back(variable->getCanonicalDecl());
    for (const clang::Stmt *child : statement->children())
      localsOf(child, found);
  }

  /// Amendment 128: `next`, which `flow` is on the way to, has the handlers of
  /// a `try` block: an exception ended what the block declared. (Clang's CFG
  /// does not say so on the edge.)
  void caught(Flow &flow, const clang::CFGBlock &next) {
    const auto *block =
        llvm::dyn_cast_or_null<clang::CXXTryStmt>(next.getTerminatorStmt());
    if (block == nullptr)
      return;
    const auto [found, isNew] = tried.try_emplace(block);
    if (isNew)
      localsOf(block->getTryBlock(), found->second);
    const clang::SourceLocation end = block->getTryBlock()->getEndLoc();
    for (const clang::VarDecl *variable : llvm::reverse(found->second)) {
      // (What a destructor that the program wrote may change.)
      const clang::QualType type = variable->getType();
      if (const auto held = flow.borrows.find(variable);
          held != flow.borrows.end() && kinds.endsInProgram(type))
        invalidate(flow, deepen(flow, borrowOf(flow, *variable)), Ends::Into,
                   End::Why::Reached, end, nullptr);
      endsLocal(flow, *variable, end);
    }
  }

  void transferBlock(const clang::CFGBlock &block, Flow &flow) {
    for (const clang::CFGElement &element : block) {
      if (const auto statement = element.getAs<clang::CFGStmt>()) {
        transfer(flow, statement->getStmt());
        if (!defaults.empty())
          endDefaults(flow, statement->getStmt()->getEndLoc());
        if (emit)
          noteHeld(flow);
      } else if (const auto initializer =
                     element.getAs<clang::CFGInitializer>()) {
        initialize(flow, *initializer->getInitializer());
      } else if (const auto lifetime =
                     element.getAs<clang::CFGLifetimeEnds>()) {
        endsLocal(flow, *lifetime->getVarDecl()->getCanonicalDecl(),
                  lifetime->getTriggerStmt()->getEndLoc());
      } else if (const auto destructor =
                     element.getAs<clang::CFGImplicitDtor>()) {
        // RFC 0053 §7 (D6): a destructor the program wrote may change any
        // global.
        // RFC 0053 §1, §5: and what the object's views point to.
        const auto automatic = element.getAs<clang::CFGAutomaticObjDtor>();
        const auto temporary = element.getAs<clang::CFGTemporaryDtor>();
        if (const clang::CXXDestructorDecl *run =
                destructor->getDestructorDecl(ast);
            run != nullptr &&
            kinds.endsInProgram(ast.getCanonicalTagType(run->getParent()))) {
          const clang::SourceLocation at =
              automatic ? automatic->getTriggerStmt()->getEndLoc()
                        : run->getLocation();
          changesGlobals(flow, at, run);
          // It uses what the object borrows.
          if (automatic)
            if (const auto found = flow.borrows.find(
                    automatic->getVarDecl()->getCanonicalDecl());
                found != flow.borrows.end() &&
                found->second.end.why != End::Why::None &&
                llvm::none_of(flow.moved, [&](const auto &moved) {
                  return moved.first.first == found->first;
                }))
              reportStale(*found->first, at, found->second.end);
          Value held;
          if (automatic && flow.borrows.contains(
                               automatic->getVarDecl()->getCanonicalDecl()))
            held = borrowOf(flow, *automatic->getVarDecl());
          else if (temporary && !emptied(*temporary->getBindTemporaryExpr()))
            held = points(flow, temporary->getBindTemporaryExpr());
          invalidate(flow, deepen(flow, held), Ends::Into, End::Why::Reached,
                     at, run);
        }
      } else if (const auto cleanup =
                     element.getAs<clang::CFGFullExprCleanup>()) {
        for (const clang::MaterializeTemporaryExpr *temporary :
             cleanup->getExpiringMTEs()) {
          Value value;
          value.loans.push_back(
              {.root = {.kind = RootKind::Temp, .base = temporary},
               .depth = 0});
          invalidate(flow, value, Ends::All, End::Why::Destroyed,
                     cleanup->getCleanupLoc(), nullptr);
        }
      }
    }
  }

  [[nodiscard]] Flow entryFlow() {
    Flow flow;
    flow.reached = true;
    if (kinds.threadRules)
      entryGuards(flow);
    llvm::SmallVector<const clang::VarDecl *, 8> given(function.param_begin(),
                                                       function.param_end());
    // (Amendment 126: of what a lambda captured, for what it returns.)
    if (writtenAs != nullptr && observed != nullptr)
      for (const clang::LambdaCapture &capture : writtenAs->captures())
        if (capture.capturesVariable())
          if (const auto *variable =
                  llvm::dyn_cast<clang::VarDecl>(capture.getCapturedVar()))
            given.push_back(variable);
    for (const clang::VarDecl *parameter : given) {
      const clang::QualType type = parameter->getType();
      if (!kinds.tracked(type))
        continue;
      const clang::VarDecl *canonical = parameter->getCanonicalDecl();
      Borrow borrow;
      if (CxxKinds::pointerLike(type))
        borrow.loans.push_back(
            {.root = {.kind = RootKind::Var, .base = canonical}, .depth = 0});
      // (Not a polymorphic object passed by value: RFC 0053 §6, what it was
      // made from is the caller's to follow.)
      if (CxxKinds::pointerLike(type) ? kinds.tracked(type->getPointeeType())
                                      : !onlyPolymorphic(type))
        borrow.loans.push_back(
            {.root = {.kind = RootKind::Var, .base = canonical, .beyond = true},
             .depth = 1});
      flow.borrows[parameter->getCanonicalDecl()] = std::move(borrow);
    }
    // (What the lambda's function put in the locals it captured.)
    if (writtenAs != nullptr && kinds.callees != nullptr)
      for (const auto &[variable, loans] : kinds.callees->held)
        if (!ownLocal(*variable) && !loans.empty())
          flow.borrows[variable] = {.loans = loans, .end = {}};
    // Amendment 84: (what an initializer stores, `initialize` sees).
    if (const auto *constructor =
            llvm::dyn_cast<clang::CXXConstructorDecl>(&function);
        constructor != nullptr && !constructor->isDelegatingConstructor())
      for (const clang::FieldDecl *field : constructor->getParent()->fields())
        if (kinds.tracked(field->getType()))
          flow.empty.push_back(field);
    return flow;
  }

  /// §5: a member moved out of `*this`, or out of a parameter taken by
  /// lvalue reference, is assigned again before the function returns.
  void exitChecks(const Flow &flow, clang::SourceLocation at) {
    leaves(flow);
    for (const auto &[field, borrow] : flow.kept)
      if (borrow.end.why != End::Why::None &&
          !llvm::is_contained(flow.empty, field)) {
        const std::string name = "'" + field->getNameAsString() + "'";
        const std::string given = nameOf(borrow.end.root);
        error(borrow.end.at, rule::StaleBorrow,
              (llvm::Twine(name) + " keeps a borrow of " + given + ", which " +
               (borrow.end.by == nullptr ? std::string("the assignment")
                                         : called(borrow.end.by)) +
               " may have changed")
                  .str(),
              borrow.end.at,
              (llvm::Twine("change ") + given + " first, and take " + name +
               " from it afterwards; or keep a copy")
                  .str());
      }
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
    const bool mayLeave =
        llvm::isa<clang::CXXDestructorDecl>(&function) ||
        (method != nullptr && method->getRefQualifier() == clang::RQ_RValue);
    for (const auto &[place, where] : flow.moved) {
      if (place.first == nullptr
              ? mayLeave
              : !place.first->getType()->isLValueReferenceType())
        continue;
      std::string name = "*this";
      if (place.second != nullptr)
        name = place.second->getNameAsString();
      else if (place.first != nullptr)
        name = place.first->getNameAsString();
      if (const auto closed = closedBy.find(where.getRawEncoding());
          closed != closedBy.end()) {
        if (emit && reportedMoves.emplace(place, where.getRawEncoding()).second)
          report(at, rule::OwnerMoved,
                 "'" + name + "' still points to what '" + closed->second +
                     "' released when the function returns",
                 where,
                 "released here; assign to it before returning ('" + name +
                     " = nullptr;'), and test it before each use");
        continue;
      }
      if (emit && reportedMoves.emplace(place, where.getRawEncoding()).second)
        report(at, rule::OwnerMoved,
               "'" + name + "' is left moved when the function returns", where,
               "moved here; assign to it before returning ('x = {}', or "
               "move with 'std::exchange(x, {})'), or take the object by "
               "value or by rvalue reference");
    }
  }

  bool solve() {
    if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
        method != nullptr && !isLambdaCallOperator(method) &&
        !method->isStatic())
      readOnlyThis = method->isConst() || kinds.accessor(*method);
    const unsigned count = graph->getNumBlockIDs();
    std::vector<Flow> in(count);
    std::vector<const clang::CFGBlock *> order;
    std::vector<unsigned> rank(count, 0);
    for (const clang::CFGBlock *block :
         llvm::ReversePostOrderTraversal<const clang::CFG *>(graph)) {
      rank[block->getBlockID()] = static_cast<unsigned>(order.size());
      order.push_back(block);
    }
    const clang::CFGBlock &entry = graph->getEntry();
    in[entry.getBlockID()] = entryFlow();
    std::set<unsigned> work;
    work.insert(rank[entry.getBlockID()]);
    unsigned steps = 0;
    const unsigned limit = 64 * (count + 4);
    while (!work.empty()) {
      if (++steps > limit)
        return false;
      const clang::CFGBlock *block = order[*work.begin()];
      work.erase(work.begin());
      Flow out = in[block->getBlockID()];
      transferBlock(*block, out);
      unsigned index = 0;
      for (const clang::CFGBlock::AdjacentBlock &adjacent : block->succs()) {
        const clang::CFGBlock *next = adjacent.getReachableBlock();
        const unsigned way = index++;
        if (next == nullptr)
          continue;
        Flow left = guardLocks.empty() ? out : leaving(*block, way, out);
        caught(left, *next);
        if (join(in[next->getBlockID()], left))
          work.insert(rank[next->getBlockID()]);
      }
    }
    if (observed != nullptr)
      return true;
    emit = true;
    const clang::CFGBlock &exit = graph->getExit();
    for (const clang::CFGBlock *block : order) {
      Flow flow = in[block->getBlockID()];
      if (!flow.reached)
        continue;
      transferBlock(*block, flow);
      if (block == &exit || block->hasNoReturnElement())
        continue;
      // The function returns from a block that ends in a `return`, or
      // whose every way on is the exit; a call that may throw has an edge
      // to the exit too, which is not a return.
      clang::SourceLocation at = body.getEndLoc();
      bool returns = false;
      bool throws = false;
      for (const clang::CFGElement &element : *block)
        if (const auto statement = element.getAs<clang::CFGStmt>()) {
          if (const auto *ret =
                  llvm::dyn_cast<clang::ReturnStmt>(statement->getStmt())) {
            at = ret->getReturnLoc();
            returns = true;
          }
          throws = llvm::isa<clang::CXXThrowExpr>(statement->getStmt());
        }
      const bool fallsOff =
          !throws && block->succ_size() != 0 &&
          llvm::all_of(block->succs(),
                       [&](const clang::CFGBlock::AdjacentBlock &adjacent) {
                         return adjacent.getReachableBlock() == &exit;
                       });
      if (!returns && !fallsOff)
        continue;
      exitChecks(flow, at);
    }
    return true;
  }
};

} // namespace

bool checkCxxFlow(clang::ASTContext &ast, CxxKinds &kinds,
                  const clang::FunctionDecl &function, const clang::Stmt &body,
                  const clang::LambdaExpr *lambda, const RuleReport &report) {
  return CxxFlow(ast, kinds, function, body, lambda, report).run();
}

void checkDefaultView(clang::ASTContext &ast, CxxKinds &kinds,
                      const clang::CXXRecordDecl &record,
                      const clang::FieldDecl &field, const RuleReport &report) {
  const clang::Expr *init = field.getInClassInitializer();
  if (init == nullptr || field.getType()->isPointerType() ||
      !kinds.tracked(field.getType()) || kinds.holdsErased(field.getType()))
    return;
  // (With no function of its own, not even one the compiler made, nothing
  // copies an object of the class.)
  if (record.method_begin() == record.method_end())
    return;
  CxxFlow(ast, kinds, **record.method_begin(), *init, nullptr, report)
      .checkDefault(field, *init);
}

bool keptInOwnMember(clang::ASTContext &ast, CxxKinds &kinds,
                     const clang::LambdaExpr &lambda,
                     const clang::FieldDecl &field, const RuleReport &report) {
  if (!kinds.ownCallable(field) ||
      !kinds.keptCapture(lambda, /*own=*/true).empty())
    return false;
  CxxFlow(ast, kinds, *lambda.getCallOperator(), *lambda.getBody(), &lambda,
          report)
      .checkOwn(lambda, field);
  return true;
}

} // namespace weavec::frontend

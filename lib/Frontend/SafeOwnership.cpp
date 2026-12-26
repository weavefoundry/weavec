//===- SafeOwnership.cpp - Ownership's rules ------------------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0043 §2–§10. A pointer declared `WEAVEC_OWNED` is the one responsible
// for releasing its block. For each safe function, one forward dataflow
// over Clang's CFG (every expression an element, in evaluation order, and
// the ends of locals' lifetimes) follows:
//
//   - the owners the function names exactly (§4): a local or a parameter,
//     and a path of field selections and of dereferences of owners from
//     one, each _null_, _holds_, _moved_ or waiting for `realloc`'s result
//     to be tested, or a mix of these where paths joined;
//   - its local borrows (§5): the owners each points below, and whether one
//     of them was moved, released or replaced since, by the function or by
//     a call that could.
//
// Errors are reported in a last pass over the converged states. Nothing
// here is load-bearing at run time: no guard and no quarantine is removed
// on its strength. Rules local to one function, written to be satisfied by
// rewriting; an expression the checker does not model for owners is
// rejected, not guessed at.
//
//===----------------------------------------------------------------------===//

#include "SafeChanges.h"
#include "SafeCheckImpl.h"
#include "SafePaths.h"
#include "SafeRefills.h"
#include "SafeTags.h"
#include "SafeTypes.h"
#include "weavec/Core/LibrarySpec.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Attr.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ParentMap.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/Stmt.h"
#include "clang/Analysis/CFG.h"
#include "clang/Basic/Builtins.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Lex/Lexer.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/SaveAndRestore.h"

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <utility>

namespace weavec::frontend {

// RFC 0043 G7: measures the rules' compile time (`-mllvm
// -weavec-ownership-rules=0`); not a user's switch.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static llvm::cl::opt<bool> ownershipRules("weavec-ownership-rules",
                                          llvm::cl::init(true),
                                          llvm::cl::Hidden);

static std::uintptr_t stepOf(const clang::FieldDecl *field) {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
  return reinterpret_cast<std::uintptr_t>(field);
}

static const clang::FieldDecl *fieldOf(std::uintptr_t step) {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast,performance-no-int-to-ptr)
  return reinterpret_cast<const clang::FieldDecl *>(step);
}

/// Concatenates strings without temporaries.
template <typename... Parts>
static std::string cat(const Parts &...parts) {
  std::string out;
  ((out += parts), ...);
  return out;
}

template <typename T>
static void addUnique(llvm::SmallVectorImpl<T> &to, const T &value) {
  if (llvm::find(to, value) == to.end())
    to.push_back(value);
}

namespace {

namespace rule {
constexpr llvm::StringLiteral OwnerMoved = "owner-moved";
constexpr llvm::StringLiteral OwnerLeak = "owner-leak";
constexpr llvm::StringLiteral OwnerSource = "owner-source";
constexpr llvm::StringLiteral OwnerPath = "owner-path";
constexpr llvm::StringLiteral OwnerSlot = "owner-slot";
constexpr llvm::StringLiteral OwnerCount = "owner-count";
constexpr llvm::StringLiteral StaleBorrow = "stale-borrow";
constexpr llvm::StringLiteral CallAlias = "call-alias";
constexpr llvm::StringLiteral Escape = "escape";
} // namespace rule

/// A step of a place's path: a field (its `FieldDecl *`), or one of these.
constexpr std::uintptr_t StepDeref = 1;
/// An element at an index (a dereference too): what follows is not named.
constexpr std::uintptr_t StepIndex = 2;

/// §4: an implementation limit on the fields of a named place.
constexpr unsigned MaxFields = 4;

/// A place in memory: a variable and a path from it.
struct Place {
  const clang::VarDecl *root = nullptr;
  // NOLINTNEXTLINE(readability-redundant-member-init): designated-init default
  llvm::SmallVector<std::uintptr_t, 6> path = {};

  bool operator<(const Place &other) const {
    if (root != other.root)
      return std::less<>()(root, other.root);
    return std::ranges::lexicographical_compare(path, other.path);
  }
  bool operator==(const Place &other) const {
    return root == other.root && path == other.path;
  }
  /// Whether `other` is this place or below it.
  [[nodiscard]] bool covers(const Place &other) const {
    return root == other.root && path.size() <= other.path.size() &&
           std::equal(path.begin(), path.end(), other.path.begin());
  }
  [[nodiscard]] Place with(std::uintptr_t step) const {
    Place next = *this;
    next.path.push_back(step);
    return next;
  }
};

/// Somewhere a borrow may point: into the block `place` owns, or, with
/// `below`, anywhere below `place`.
struct Anchor {
  Place place;
  bool below = false;
  bool operator==(const Anchor &other) const {
    return place == other.place && below == other.below;
  }
};

/// Why changing an owner through a place is not allowed (`owner-path`).
enum class Barrier : std::uint8_t { None, Reference, Const, Global };

/// What an lvalue expression names.
struct Located {
  bool known = false;
  Place place;
  /// §4: a place the function names exactly.
  bool named = false;
  /// The place's type is `WEAVEC_OWNED`.
  bool owner = false;
  /// Its declared type, with the annotations' sugar.
  clang::QualType type;
  /// The borrow locals the place is reached through.
  llvm::SmallVector<const clang::VarDecl *, 2> through;
  Barrier barrier = Barrier::None;
  const clang::Expr *barrierAt = nullptr;
  /// The owner whose block holds the place (null: a local, a parameter's
  /// memory, or not known), exactly or (`storageBelow`) somewhere below.
  std::optional<Anchor> storage;
  /// The place lies in what this borrow local points to.
  const clang::VarDecl *storageVia = nullptr;
  /// The place is named through a borrow of it, `alias`: its text is
  /// another's.
  bool aliased = false;
  const clang::VarDecl *alias = nullptr;
};

/// What a pointer expression's value is, for an owner.
struct Value {
  enum class Kind : std::uint8_t {
    Other,
    Null,
    OwnedCall,
    Load,
    Address,
    Arithmetic,
    Literal,
    Conditional,
  };
  Kind kind = Kind::Other;
  const clang::CallExpr *call = nullptr;
  /// Load: the place read; Address: the place whose address it is;
  /// Arithmetic: what the pointer it steps is (its `inner`).
  Located place;
  Kind inner = Kind::Other;
};

constexpr unsigned StateNull = 1U;
constexpr unsigned StateHolds = 2U;
constexpr unsigned StateMoved = 4U;
constexpr unsigned StatePending = 8U;
/// Amendment 92: it points to an array of the function's own, no block.
constexpr unsigned StateInside = 16U;

/// How an owner stopped holding its block, or how a borrow ended.
enum class How : std::uint8_t {
  None,
  Moved,
  Released,
  Realloc,
  Returned,
  Stored,
  Replaced,
  Call,
  /// Amendment 31: the owner that took it borrows it until its place is
  /// assigned.
  Lent,
};

/// RFC 0064 §2: what is known of the count of a counted struct whose block an
/// owner holds.
enum class Shared : std::uint8_t {
  Unknown,
  /// The function allocated the block, and has not set the count.
  Unset,
  /// The owner is the last: the block is whole.
  Whole,
  /// There may be others.
  Share,
  /// There are.
  More,
};

struct GivenParts;
struct OwnerState {
  unsigned bits = 0;
  How how = How::None;
  /// Amendment 75: what the block that a call was given owns if the call does
  /// not take it: null (`Empty`), or as the function found it (`Same`).
  enum class Parts : std::uint8_t { Unknown, Same, Empty };
  Parts parts = Parts::Unknown;
  /// The owners below this one are null (a fresh allocation, a zeroed
  /// local).
  bool fresh = false;
  /// Amendment 54: on other paths, from where another function releases it.
  bool mixed = false;
  /// Amendment 74: the function has only looked at it, or a `realloc` of it
  /// failed: it is as it was when the function started.
  bool untold = false;
  /// Amendment 94: whether the local `by` has stepped on since (`free(*p);
  /// p++;`).
  bool past = false;
  /// It was given what is no block (`owner-source`): that it is not released is
  /// no error of its own.
  bool doubted = false;
  Shared shared = Shared::Unknown;
  /// Amendment 26: the results (`Result…`) with which the call `left` leaves it
  /// null.
  unsigned nullWith = 0;
  /// Amendment 37: and those with which it leaves it as it was, where the
  /// function had not named it before.
  unsigned keptWith = 0;
  /// Amendment 75: those with which the call `givenTo` does not take its block,
  /// and does.
  unsigned backWith = 0;
  unsigned takenWith = 0;
  /// StatePending: moved if this local, `realloc`'s result, is not null.
  const clang::VarDecl *pending = nullptr;
  const clang::Stmt *cause = nullptr;
  /// Where it got its block.
  const clang::Stmt *since = nullptr;
  /// It took its block from `from` at `took`: a test that finds it null
  /// finds that the place held null.
  const clang::Stmt *took = nullptr;
  std::optional<Place> from = std::nullopt;
  /// Its value was last stored where it is a reference, here.
  const clang::Stmt *copied = nullptr;
  /// Amendment 26: the call that left it.
  const clang::CallExpr *left = nullptr;
  /// Amendment 75: the call that was given its block, and takes it with some
  /// results only.
  const clang::CallExpr *givenTo = nullptr;
  /// RFC 0063 §3: what was known, before the call, of what the block owns.
  std::shared_ptr<const GivenParts> before = nullptr;
  /// RFC 0061 amendment 5: the call that may have emptied it since the
  /// function, or another call, last put a block there.
  const clang::CallExpr *emptied = nullptr;
  /// Amendment 94: the local that named it when it was given up.
  const clang::VarDecl *by = nullptr;

  /// Whether it may have a block that is lost with it.
  [[nodiscard]] bool mayLeak() const {
    return (bits & (StateHolds | StatePending)) != 0 && !doubted;
  }

  [[nodiscard]] static bool
  sameParts(const std::shared_ptr<const GivenParts> &a,
            const std::shared_ptr<const GivenParts> &b);
  bool operator==(const OwnerState &other) const;
};

struct GivenParts {
  bool fresh = false;
  std::map<Place, OwnerState> owners;
};

/// Amendment 34: the place whose block a local borrows until the place is
/// assigned: `l->head`, `*p`, or, as it is written, `t->slots[i]`.
struct Slot {
  Place place;
  /// For an element of an array, whose place names all of them.
  const clang::Expr *written = nullptr;
  /// Amendment 130: it is in what a reference points to (`dir = n->parent;`),
  /// which any other name may lead to: it is the same place until something
  /// else is assigned or called.
  bool apart = true;

  bool operator==(const Slot &other) const = default;
};

/// Amendment 34: what is known of a local `cur` that walks a list with
/// another, `prev`, one node behind it.
struct Behind {
  enum class Part : std::uint8_t {
    Unknown,
    /// `prev` is not so on any path here.
    Never,
    Holds,
  };
  /// Where `prev` is null, `cur` was read from `head`.
  Part first = Part::Unknown;
  Slot head;
  /// Where it is not, `cur` was read from the link of `*prev`.
  Part later = Part::Unknown;
  /// `prev` is `cur`.
  bool same = false;
  /// Amendment 110: `cur` may have been read from `head` though `prev` is not
  /// null: both started there.
  bool start = false;

  bool operator==(const Behind &other) const = default;

  /// Both paths' facts.
  void join(const Behind &other) {
    if (first != other.first || !(head == other.head)) {
      if (first == Part::Never) {
        first = other.first;
        head = other.head;
      } else if (other.first != Part::Never) {
        first = Part::Unknown;
        head = {};
      }
    }
    if (later == Part::Never)
      later = other.later;
    else if (other.later != Part::Never && later != other.later)
      later = Part::Unknown;
    same = same && other.same;
    start = start || other.start;
  }
};

struct BorrowAnswers;

// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding): by what they say.
struct BorrowState {
  llvm::SmallVector<Anchor, 2> anchors;
  llvm::SmallVector<const clang::VarDecl *, 2> roots;
  /// Amendment 91: the roots below which no anchor says where it points.
  llvm::SmallVector<const clang::VarDecl *, 2> vague;
  bool ended = false;
  How how = How::None;
  const clang::Stmt *endedBy = nullptr;
  Place endedAt;
  /// The place the function names that it points to, if it is one on every
  /// path here: `it->name`, with `it` taken from `b->it`, is `b->it->name`.
  std::optional<Located> target;
  /// Amendment 22: on some path here it points where no anchor says, only its
  /// roots: into memory that no owner the function knows of holds.
  bool loose = false;
  /// The owner's place it was read from, where the function does not name it
  /// exactly (`(*dir)->name`) and the place's variable is as it was then.
  std::optional<Place> from;
  /// Amendment 141: the local in whose block is the owner that it was read
  /// from (`next = n->next;`): it points to another block than that one.
  const clang::VarDecl *after = nullptr;
  /// Amendment 73: the place it walks on from (`link = &s->sleeping;`): it
  /// points there, or into what that owns, however far it has gone.
  std::optional<Place> walks;
  /// Amendment 34: of an owner local that borrows for now: the place that
  /// owns the block until it is assigned.
  std::optional<Slot> slot;
  /// Amendment 111: the call that may have changed that place, for the note.
  const clang::CallExpr *between = nullptr;
  /// Amendment 80: the element of an array whose block it points to (`a[i]`),
  /// while what its text names is as it was.
  std::optional<Slot> element;
  Behind behind;
  /// The block was given to another owner (`n->next = cur;`), and the
  /// statement that follows assigns its place.
  bool given = false;
  /// On some path here it was lent nothing: it is null there, and the place
  /// still owns what it did.
  bool partly = false;
  /// Amendment 101: and on each such path that place is null (`p = b->data; if
  /// (!p) p = strdup(""); b->data = NULL;`): what assigns the place gives the
  /// local the block on every path.
  bool elseNull = false;
  /// Amendment 102: the locals at whose block, or below it through owners, it
  /// points (`item = add(list);`): a call that is given it releases none of
  /// theirs. `assumed`: only a declaration says where it points.
  llvm::SmallVector<const clang::VarDecl *, 2> above;
  bool assumed = false;
  /// Amendment 103: the array of a local struct that it points into
  /// (`&m.lists[i]`), and to nothing beside it.
  std::optional<Place> part;
  /// Amendment 24: of a local owner that gave its block up, on some path
  /// here, other than to a place the function stored it in: no borrow.
  bool gone = false;
  /// Amendment 50: `gone` ends where this call is found to have returned one
  /// of the results `keptWith` (`Result…`): with those, it keeps the block.
  const clang::CallExpr *keptBy = nullptr;
  unsigned keptWith = 0;
  /// Amendment 132: `ended` by a call, which left the block where it was, or
  /// put it in another place, with some results.
  std::shared_ptr<const BorrowAnswers> answers;

  [[nodiscard]] bool isLoose() const {
    return loose || (anchors.empty() && !roots.empty());
  }
  /// Whether only `root` says that it points somewhere below it.
  [[nodiscard]] bool isVague(const clang::VarDecl *root) const {
    return llvm::is_contained(vague, root) ||
           llvm::none_of(anchors, [&](const Anchor &anchor) {
             return anchor.place.root == root;
           });
  }

  [[nodiscard]] bool sameAnswers(const BorrowState &other) const;

  bool operator==(const BorrowState &other) const {
    return anchors == other.anchors && roots == other.roots &&
           vague == other.vague && ended == other.ended &&
           loose == other.loose && from == other.from && after == other.after &&
           walks == other.walks && slot == other.slot &&
           element == other.element && behind == other.behind &&
           given == other.given && partly == other.partly &&
           elseNull == other.elseNull && above == other.above &&
           assumed == other.assumed && part == other.part &&
           gone == other.gone && keptBy == other.keptBy &&
           keptWith == other.keptWith && sameAnswers(other) &&
           target.has_value() == other.target.has_value();
  }
};

/// Amendment 132: what a local borrows after `call`, by its result.
struct BorrowAnswers {
  struct Answer {
    /// With this result nothing was released.
    bool known = false;
    /// None: a parameter's pointer, as when the function began.
    std::optional<BorrowState> borrow;

    bool operator==(const Answer &other) const = default;
  };
  const clang::CallExpr *call = nullptr;
  /// For a negative, a zero and a positive result.
  std::array<Answer, 3> with;

  /// `one` or `other`.
  static Answer either(const Answer &one, const Answer &other) {
    if (one == other)
      return one;
    if (!one.known || !other.known)
      return {};
    Answer both = one.borrow ? one : other;
    const Answer &rest = one.borrow ? other : one;
    if (!rest.borrow) {
      both.borrow->loose = true;
      return both;
    }
    BorrowState &into = *both.borrow;
    into.loose = into.isLoose() || rest.borrow->isLoose();
    for (const Anchor &anchor : rest.borrow->anchors)
      addUnique(into.anchors, anchor);
    for (const clang::VarDecl *root : rest.borrow->roots)
      addUnique(into.roots, root);
    if (rest.borrow->ended && !into.ended) {
      into.ended = true;
      into.how = rest.borrow->how;
      into.endedBy = rest.borrow->endedBy;
      into.endedAt = rest.borrow->endedAt;
    }
    into.target.reset();
    into.slot.reset();
    into.element.reset();
    into.behind = {};
    return both;
  }

  bool operator==(const BorrowAnswers &other) const = default;
};

} // namespace

bool BorrowState::sameAnswers(const BorrowState &other) const {
  return answers == other.answers ||
         (answers != nullptr && other.answers != nullptr &&
          *answers == *other.answers);
}

namespace {

struct Flow {
  bool reached = false;
  std::map<Place, OwnerState> owners;
  std::map<const clang::VarDecl *, BorrowState> borrows;
  /// Amendment 21: what the `WEAVEC_BORROWED` fields of local structs hold,
  /// by the field's place; at a struct's place, what any of its fields may.
  std::map<Place, BorrowState> views;
  /// The pointer parameters a test found null, on every path here.
  std::set<const clang::VarDecl *> nulls;
  /// Where the function gave up owners it does not name, on some path here:
  /// arrays (the owner of one, whose elements it released or moved), or
  /// everything below a place a call could change.
  std::set<Place> emptied;
  /// Amendment 26: the integer locals that hold what a call returned.
  std::map<const clang::VarDecl *, const clang::CallExpr *> results;
  /// Amendment 60: the member whose block the last thing that happened to any
  /// owner stored in another place, where it still is.
  std::optional<Place> stored;
  /// Amendment 115: pairs of locals of which one at most owns a block:
  /// `while (a && b)` has ended.
  std::set<std::pair<const clang::VarDecl *, const clang::VarDecl *>> either;
  /// Amendment 116: the local whose object has the owner that took the block
  /// of a local (`t->next = b;`: `t`, by `b`), while no owner took another
  /// since: nothing inside that block holds the object.
  std::map<const clang::VarDecl *, const clang::VarDecl *> holders;
  /// Amendment 121: the owner's place that a local was read from, while
  /// nothing was stored in memory since: a test of the one is of the other.
  std::map<const clang::VarDecl *, Place> copies;
  /// Amendment 133: `parent = at; at = key < at->key ? at->left : at->right;`:
  /// of a local (the second) that walks from the block of an owner, `head`,
  /// and one that stays behind it: where the one behind is null, the walker
  /// is what `head` holds. `same`: only that the two are equal. `ended`: the
  /// walker came to null, and so `head` is null where the one behind is.
  struct Walk {
    Place head;
    bool same = false;
    bool ended = false;

    bool operator==(const Walk &other) const = default;
  };
  std::map<std::pair<const clang::VarDecl *, const clang::VarDecl *>, Walk>
      walks;
  /// Amendment 132: the local that a local is a copy of (`m = n;`): a call
  /// that releases what one points to releases what the other does.
  std::map<const clang::VarDecl *, const clang::VarDecl *> names;
  /// RFC 0064 §2: the shares that the function has counted and no owner has
  /// taken yet, by how it names the pointer.
  struct Counted {
    /// On the paths here, at least and at most.
    int least = 0;
    int most = 0;
    /// The pointer is null.
    bool none = false;
    const clang::Expr *at = nullptr;
    const clang::Expr *object = nullptr;
    /// The call that `at` stands for.
    const clang::CallExpr *share = nullptr;
    bool operator==(const Counted &other) const = default;
  };
  std::map<std::string, Counted> counted;
  /// Amendment 123: what the tests and flags on this path said, where paths are
  /// kept apart by them.
  PathFacts facts;
};

} // namespace

bool OwnerState::sameParts(const std::shared_ptr<const GivenParts> &a,
                           const std::shared_ptr<const GivenParts> &b) {
  return a == b || (a != nullptr && b != nullptr && a->fresh == b->fresh &&
                    a->owners == b->owners);
}
bool OwnerState::operator==(const OwnerState &other) const {
  return sameParts(before, other.before) && bits == other.bits &&
         fresh == other.fresh && mixed == other.mixed &&
         pending == other.pending && took == other.took && from == other.from &&
         left == other.left && nullWith == other.nullWith &&
         keptWith == other.keptWith && emptied == other.emptied &&
         untold == other.untold && by == other.by && past == other.past &&
         givenTo == other.givenTo && backWith == other.backWith &&
         takenWith == other.takenWith && parts == other.parts &&
         doubted == other.doubted && shared == other.shared;
}

static bool saysOwned(clang::QualType type, const clang::ASTContext &ast) {
  return type->isPointerType() &&
         hasAnnotation(annotationsOf(type, ast), OwnedAnnotation);
}

/// How many pointers down `taken` and `given` disagree on what is an owner
/// (`owner`: `given` is one whatever its type says).
static std::optional<unsigned> ownersDiffer(clang::QualType taken,
                                            clang::QualType given, bool owner,
                                            const clang::ASTContext &ast) {
  for (unsigned depth = 0; taken->isPointerType() && given->isPointerType();
       ++depth) {
    if (saysOwned(taken, ast) !=
        (saysOwned(given, ast) || (depth == 0 && owner)))
      return depth;
    taken = taken->getPointeeType();
    given = given->getPointeeType();
  }
  return std::nullopt;
}

/// The condition as the declaration of a pointer of `type` writes it.
static std::string ownedCondition(clang::QualType type,
                                  const clang::ASTContext &ast) {
  for (const TypeAnnotation &annotation : annotationsOf(type, ast))
    if (annotation.name == OwnedAnnotation && !annotation.argument.empty())
      return cat("WEAVEC_OWNED_IF(", annotation.argument, ")");
  return {};
}

/// RFC 0063 §4: whether `taken` and `given`, which agree on what is an owner,
/// say of different results that a block is taken (`resized`: `given` is the
/// first parameter of `realloc`, which leaves the block where it fails).
static bool conditionsDiffer(clang::QualType taken, clang::QualType given,
                             bool resized, const clang::ASTContext &ast) {
  if (resized) {
    const std::optional<unsigned> results = ownedIf(taken, ast);
    return results && (*results & ~ResultNegative) != ResultPositive;
  }
  for (; taken->isPointerType() && given->isPointerType();
       taken = taken->getPointeeType(), given = given->getPointeeType())
    if (ownedIf(taken, ast) != ownedIf(given, ast))
      return true;
  return false;
}

/// How a function differs in its owners from the type of the pointer that it is
/// given to; empty if it does not.
namespace {
struct FunctionsDiffer {
  std::string how;
  /// What the pointer's type lacks: `WEAVEC_OWNED` on the parameter of this
  /// index (-1: on the result), behind this many pointers.
  std::optional<int> lacks;
  unsigned depth = 0;
  /// The same of the type of what is given, a pointer to a function itself
  /// (`hooks.free = given->free;`).
  std::optional<int> given;
  /// RFC 0063: what `lacks` one takes the block only where it does not fail.
  bool resized = false;
  /// What to write in the pointer's type, if there is more to say than that.
  std::string write;
};
} // namespace

/// Amendment 23: how the function `given` takes or returns owners and the
/// function pointer type `taken` does not say, or the reverse; empty when
/// they agree. The two are one type to C, so that no cast says it.
static FunctionsDiffer functionsDiffer(clang::QualType taken,
                                       const clang::Expr *given,
                                       const clang::ASTContext &ast) {
  const auto prototype = [](clang::QualType type) {
    if (type->isPointerType())
      type = type->getPointeeType();
    return type->getAs<clang::FunctionProtoType>();
  };
  given = given->IgnoreParenImpCasts();
  if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(given);
      address != nullptr && address->getOpcode() == clang::UO_AddrOf)
    given = address->getSubExpr()->IgnoreParenImpCasts();
  const auto *to = prototype(taken);
  const auto *from = prototype(given->getType());
  if (to == nullptr || from == nullptr ||
      to->getNumParams() != from->getNumParams())
    return {};
  const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(given);
  const auto *function =
      named == nullptr ? nullptr
                       : llvm::dyn_cast<clang::FunctionDecl>(named->getDecl());
  core::LibraryMatch row;
  if (function != nullptr)
    row = libraryRowOf(*function, from->getNumParams())
              .value_or(core::LibraryMatch{});
  for (unsigned i = 0; i < to->getNumParams(); ++i) {
    const int at = row.entry == nullptr ? -1 : row.rowArgument(i);
    const core::LibraryParam *param =
        at < 0 ? nullptr : row.entry->param(static_cast<unsigned>(at));
    const bool owner = param != nullptr &&
                       (param->effect == core::LibraryParam::Effect::Release ||
                        param->effect == core::LibraryParam::Effect::Realloc);
    const clang::QualType own =
        function != nullptr && i < function->getNumParams()
            ? function->getParamDecl(i)->getType()
            : from->getParamType(i);
    if (const std::optional<unsigned> depth =
            ownersDiffer(to->getParamType(i), own, owner, ast)) {
      clang::QualType there = own;
      for (unsigned level = 0; level < *depth && there->isPointerType();
           ++level)
        there = there->getPointeeType();
      const bool takes = saysOwned(there, ast) || (*depth == 0 && owner);
      const std::string which = std::to_string(i + 1);
      FunctionsDiffer differs;
      differs.how = *depth != 0 ? cat("differs in the owners that parameter ",
                                      which, " points to")
                                : cat(takes ? "takes an owner" : "only borrows",
                                      " as parameter ", which);
      if (takes) {
        differs.lacks = static_cast<int>(i);
        differs.resized = *depth == 0 && param != nullptr &&
                          param->effect == core::LibraryParam::Effect::Realloc;
      } else if (function == nullptr) {
        differs.given = static_cast<int>(i);
      }
      differs.depth = *depth;
      return differs;
    }
    if (conditionsDiffer(to->getParamType(i), own,
                         param != nullptr &&
                             param->effect ==
                                 core::LibraryParam::Effect::Realloc,
                         ast)) {
      FunctionsDiffer differs;
      differs.how = cat("takes the block of parameter ", std::to_string(i + 1),
                        " with other results");
      const std::string condition = ownedCondition(own, ast);
      differs.write = condition.empty() ? "WEAVEC_OWNED" : condition;
      if (param != nullptr)
        differs.write = "WEAVEC_OWNED_IF(return != NULL)";
      return differs;
    }
  }
  const clang::QualType result =
      function != nullptr ? function->getReturnType() : from->getReturnType();
  const bool owned = row.entry != nullptr && row.entry->owned;
  if (const std::optional<unsigned> depth =
          ownersDiffer(to->getReturnType(), result, owned, ast)) {
    const bool gives = owned || saysOwned(result, ast);
    FunctionsDiffer differs;
    differs.how = gives ? "returns an owner" : "does not return an owner";
    if (gives && *depth == 0)
      differs.lacks = -1;
    else if (!gives && *depth == 0 && function == nullptr)
      differs.given = -1;
    return differs;
  }
  return {};
}

/// Reports `given`, a function given to a pointer of type `taken`, which
/// `declared` has.
static void checkFunctionPointer(
    clang::QualType taken, const clang::Expr *given,
    const clang::Decl *declared, const clang::ASTContext &ast,
    llvm::function_ref<void(clang::SourceLocation, const std::string &,
                            const std::string &, Want)>
        then) {
  if (const FunctionsDiffer differs = functionsDiffer(taken, given, ast);
      !differs.how.empty()) {
    const std::string name =
        clang::Lexer::getSourceText(
            clang::CharSourceRange::getTokenRange(
                given->IgnoreParenImpCasts()->getSourceRange()),
            ast.getSourceManager(), ast.getLangOpts())
            .str();
    const clang::Expr *from = given->IgnoreParenCasts();
    const clang::Decl *source = nullptr;
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(from))
      source = member->getMemberDecl();
    else if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(from))
      source = named->getDecl();
    const bool toGiven = differs.given && source != nullptr;
    const std::optional<int> lacks = toGiven ? differs.given : differs.lacks;
    then(given->getExprLoc(),
         cat("'", name, "' ", differs.how,
             ", and the type of the function pointer it is given to says "
             "otherwise"),
         differs.write.empty()
             ? "declare the same in both: 'void (*done)(T *WEAVEC_OWNED)' for "
               "a function that takes a block over"
             : cat("write '", differs.write,
                   "' in the type of the function pointer"),
         Want{.kind = lacks ? Want::Kind::Owned : Want::Kind::Subject,
              .declaration = toGiven ? source : declared,
              .subjects = {},
              .depth = differs.depth,
              .signature = lacks,
              .fact = differs.resized && !toGiven ? "return" : ""});
  }
}

/// Amendment 54: which of the library's functions releases the block that
/// `made` returned: the one its row names (`munmap`), or, empty, `free`; null
/// for a block of the program's, or one whose origin is not known.
static std::optional<llvm::StringRef> familyOf(const clang::Stmt *made) {
  const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(made);
  if (call == nullptr || call->getDirectCallee() == nullptr)
    return std::nullopt;
  const core::LibraryMatch row = rowOf(*call);
  if (row.entry == nullptr || !row.entry->owned)
    return std::nullopt;
  return llvm::StringRef(row.entry->releasedBy);
}

/// Amendment 115: the pairs of locals of which one at most owns a block where
/// `into` and `from`, which have not been joined yet, meet; whether that is
/// another set than `into`'s.
static bool
joinEither(Flow &into, const Flow &from,
           const std::function<OwnerState(const Place &)> &absentInto,
           const std::function<OwnerState(const Place &)> &absentFrom) {
  using Pair = std::pair<const clang::VarDecl *, const clang::VarDecl *>;
  // (One that borrows for now may have the block without being assigned.)
  const auto none = [](const Flow &flow, const auto &absent,
                       const clang::VarDecl *local) {
    const Place place{.root = local};
    const auto found = flow.owners.find(place);
    const OwnerState state =
        found != flow.owners.end() ? found->second : absent(place);
    return (state.bits & (StateHolds | StatePending | StateInside)) == 0 &&
           ((state.bits & StateMoved) == 0 || state.how != How::Lent);
  };
  llvm::SmallVector<const clang::VarDecl *, 8> onlyInto;
  llvm::SmallVector<const clang::VarDecl *, 8> onlyFrom;
  llvm::SmallPtrSet<const clang::VarDecl *, 8> seen;
  for (const Flow *side : {&std::as_const(into), &from})
    for (const auto &[place, state] : side->owners)
      if (place.path.empty() && seen.insert(place.root).second) {
        const bool here = none(into, absentInto, place.root);
        if (here != none(from, absentFrom, place.root))
          (here ? onlyInto : onlyFrom).push_back(place.root);
      }
  const auto holds = [&](const Flow &flow, const auto &absent,
                         const Pair &pair) {
    return flow.either.contains(pair) || none(flow, absent, pair.first) ||
           none(flow, absent, pair.second);
  };
  std::set<Pair> both;
  for (const Pair &pair : into.either)
    if (holds(from, absentFrom, pair))
      both.insert(pair);
  for (const Pair &pair : from.either)
    if (holds(into, absentInto, pair))
      both.insert(pair);
  for (const clang::VarDecl *one : onlyInto)
    for (const clang::VarDecl *other : onlyFrom)
      both.insert(std::less<>()(one, other) ? Pair{one, other}
                                            : Pair{other, one});
  if (both == into.either)
    return false;
  into.either = std::move(both);
  return true;
}

/// RFC 0064 §2: where a pointer is null, no share is needed.
static bool joinCounted(std::map<std::string, Flow::Counted> &into,
                        const std::map<std::string, Flow::Counted> &from) {
  std::map<std::string, Flow::Counted> all;
  const auto add = [&](const auto &one, const auto &other) {
    for (const auto &[name, mine] : one) {
      const auto found = other.find(name);
      const Flow::Counted theirs =
          found == other.end() ? Flow::Counted() : found->second;
      Flow::Counted both = mine.none ? theirs : mine;
      both.none = mine.none && theirs.none;
      if (!mine.none && !theirs.none) {
        both.least = std::min(mine.least, theirs.least);
        both.most = std::max(mine.most, theirs.most);
      }
      if (both.none || both.most > 0)
        all.try_emplace(name, both);
    }
  };
  add(into, from);
  add(from, into);
  if (all == into)
    return false;
  into = std::move(all);
  return true;
}

/// Joins `from` into `into`; whether `into` changed. `absentInto` and
/// `absentFrom` give the state of a place a side has not recorded.
/// `both(mine, theirs)`: a place that two sides gave up, by different
/// statements.
static bool
join(Flow &into, const Flow &from,
     const std::function<OwnerState(const Place &)> &absentInto,
     const std::function<OwnerState(const Place &)> &absentFrom,
     llvm::function_ref<void(const OwnerState &, const OwnerState &)> both) {
  if (!from.reached)
    return false;
  if (!into.reached) {
    into = from;
    return true;
  }
  bool changed = false;
  // Amendment 101: whether the place that lends `variable` its block on the
  // other path is null in `side`, where the local owns all it may hold.
  const auto empty = [](const Flow &side, const clang::VarDecl *variable,
                        const BorrowState &lent) {
    if (!lent.slot || side.borrows.contains(variable))
      return false;
    const auto place = side.owners.find(lent.slot->place);
    const auto local = side.owners.find(Place{.root = variable});
    return place != side.owners.end() && place->second.bits == StateNull &&
           local != side.owners.end() &&
           (local->second.bits & ~(StateNull | StateHolds)) == 0;
  };
  std::map<const clang::VarDecl *, bool> elseNull;
  for (const auto &[variable, borrow] : into.borrows)
    if (!from.borrows.contains(variable))
      elseNull[variable] =
          (!borrow.partly || borrow.elseNull) && empty(from, variable, borrow);
  for (const auto &[variable, borrow] : from.borrows) {
    const auto mine = into.borrows.find(variable);
    elseNull[variable] =
        mine == into.borrows.end()
            ? (!borrow.partly || borrow.elseNull) &&
                  empty(into, variable, borrow)
            : (!borrow.partly || borrow.elseNull) &&
                  (!mine->second.partly || mine->second.elseNull);
  }
  const auto merge = [&](OwnerState &mine, const OwnerState &theirs) {
    const OwnerState was = mine;
    if (mine.bits == StateNull)
      mine.shared = theirs.shared;
    else if (theirs.bits != StateNull && mine.shared != theirs.shared)
      mine.shared =
          mine.shared == Shared::Unset || theirs.shared == Shared::Unset
              ? Shared::Unset
              : Shared::Unknown;
    if ((mine.bits & theirs.bits & StateMoved) != 0 &&
        mine.cause != theirs.cause)
      both(mine, theirs);
    if ((mine.bits & StateHolds) == 0 && (theirs.bits & StateHolds) != 0) {
      mine.mixed = theirs.mixed;
      if (familyOf(mine.since) != familyOf(theirs.since))
        mine.since = theirs.since;
    } else if ((theirs.bits & StateHolds) != 0) {
      mine.mixed = mine.mixed || theirs.mixed ||
                   familyOf(mine.since) != familyOf(theirs.since);
    }
    // What is below a null owner is nothing: the other side's says it.
    if (mine.bits == StateNull && theirs.bits != StateNull)
      mine.fresh = theirs.fresh;
    else if (theirs.bits != StateNull || mine.bits == StateNull)
      mine.fresh = mine.fresh && theirs.fresh;
    if ((mine.bits & StateMoved) == 0) {
      mine.by = theirs.by;
      mine.past = theirs.past;
    } else if ((theirs.bits & StateMoved) != 0) {
      if (mine.by != theirs.by)
        mine.by = nullptr;
      mine.past = mine.past && theirs.past;
    }
    mine.bits |= theirs.bits;
    if ((theirs.bits & StatePending) != 0 && mine.pending == nullptr)
      mine.pending = theirs.pending;
    mine.untold = mine.untold && theirs.untold;
    mine.doubted = mine.doubted || theirs.doubted;
    if (mine.givenTo != theirs.givenTo) {
      mine.givenTo = nullptr;
      mine.backWith = 0;
      mine.takenWith = 0;
    }
    if (mine.parts != theirs.parts ||
        !OwnerState::sameParts(mine.before, theirs.before)) {
      mine.parts = OwnerState::Parts::Unknown;
      mine.before = nullptr;
    }
    if (mine.cause == nullptr) {
      mine.cause = theirs.cause;
      mine.how = theirs.how;
    }
    if (mine.since == nullptr)
      mine.since = theirs.since;
    if (mine.copied == nullptr)
      mine.copied = theirs.copied;
    if (mine.emptied == nullptr)
      mine.emptied = theirs.emptied;
    // (Null at the end of a loop that walked on says nothing of its start.)
    if (mine.took != theirs.took || mine.from != theirs.from) {
      mine.took = nullptr;
      mine.from.reset();
    }
    if (mine.left != theirs.left || mine.nullWith != theirs.nullWith ||
        mine.keptWith != theirs.keptWith) {
      mine.left = nullptr;
      mine.nullWith = 0;
      mine.keptWith = 0;
    }
    changed = changed || !(mine == was);
  };
  changed = joinEither(into, from, absentInto, absentFrom) || changed;
  changed = joinCounted(into.counted, from.counted) || changed;
  changed = std::erase_if(into.holders,
                          [&](const auto &each) {
                            const auto found = from.holders.find(each.first);
                            return found == from.holders.end() ||
                                   found->second != each.second;
                          }) != 0 ||
            changed;
  changed = std::erase_if(into.walks,
                          [&](const auto &each) {
                            const auto found = from.walks.find(each.first);
                            return found == from.walks.end() ||
                                   !(found->second == each.second);
                          }) != 0 ||
            changed;
  changed = std::erase_if(into.names,
                          [&](const auto &each) {
                            const auto found = from.names.find(each.first);
                            return found == from.names.end() ||
                                   found->second != each.second;
                          }) != 0 ||
            changed;
  changed = std::erase_if(into.copies,
                          [&](const auto &each) {
                            const auto found = from.copies.find(each.first);
                            return found == from.copies.end() ||
                                   !(found->second == each.second);
                          }) != 0 ||
            changed;
  // What `into` has not recorded is read before its records change: a
  // field's absent state follows its struct's (`fresh`).
  llvm::SmallVector<std::pair<Place, OwnerState>, 8> added;
  // (Amendment 74: a side that has no record of it left it as it was.)
  const auto unnamed =
      [](const std::function<OwnerState(const Place &)> &absent,
         const Place &place) {
        OwnerState state = absent(place);
        state.untold = !place.path.empty();
        return state;
      };
  for (const auto &[place, state] : from.owners)
    if (!into.owners.contains(place)) {
      OwnerState mine = unnamed(absentInto, place);
      merge(mine, state);
      added.emplace_back(place, mine);
    }
  for (auto &[place, state] : into.owners)
    if (const auto found = from.owners.find(place); found != from.owners.end())
      merge(state, found->second);
    else
      merge(state, unnamed(absentFrom, place));
  for (auto &[place, state] : added)
    into.owners.emplace(std::move(place), state);
  changed = changed || !added.empty();
  changed = std::erase_if(into.nulls,
                          [&](const clang::VarDecl *parameter) {
                            return !from.nulls.contains(parameter);
                          }) != 0 ||
            changed;
  for (const Place &place : from.emptied)
    changed = into.emptied.insert(place).second || changed;
  if (into.stored && into.stored != from.stored) {
    into.stored.reset();
    changed = true;
  }
  changed = std::erase_if(into.results,
                          [&](const auto &each) {
                            const auto found = from.results.find(each.first);
                            return found == from.results.end() ||
                                   found->second != each.second;
                          }) != 0 ||
            changed;
  const auto joinBorrow = [&](BorrowState &mine, const BorrowState &state,
                              bool inserted) {
    const bool loose = mine.isLoose() || state.isLoose();
    changed = changed || loose != mine.isLoose() || (state.gone && !mine.gone);
    mine.loose = loose;
    mine.gone = mine.gone || state.gone;
    changed = changed || (state.assumed && !mine.assumed);
    mine.assumed = mine.assumed || state.assumed;
    if (inserted) {
      mine.above = state.above;
      mine.part = state.part;
      mine.keptBy = state.keptBy;
      mine.keptWith = state.keptWith;
      mine.answers = state.answers;
      mine.from = state.from;
      mine.after = state.after;
      mine.walks = state.walks;
      mine.slot = state.slot;
      mine.between = state.between;
      mine.element = state.element;
      mine.behind = state.behind;
      mine.given = state.given;
    } else {
      if (mine.between == nullptr)
        mine.between = state.between;
      const std::size_t above = mine.above.size();
      llvm::erase_if(mine.above, [&](const clang::VarDecl *each) {
        return !llvm::is_contained(state.above, each);
      });
      changed = changed || mine.above.size() != above;
      if (mine.part && mine.part != state.part) {
        mine.part.reset();
        changed = true;
      }
      // (Where one path has no such call, or gave the block up otherwise.)
      if (mine.keptBy != nullptr &&
          (mine.keptBy != state.keptBy || mine.keptWith != state.keptWith)) {
        mine.keptBy = nullptr;
        mine.keptWith = 0;
        changed = true;
      }
      if (mine.answers != nullptr && !mine.sameAnswers(state)) {
        mine.answers.reset();
        changed = true;
      }
      if (mine.from && mine.from != state.from) {
        mine.from.reset();
        changed = true;
      }
      if (mine.after != nullptr && mine.after != state.after) {
        mine.after = nullptr;
        changed = true;
      }
      if (mine.walks && mine.walks != state.walks) {
        mine.walks.reset();
        changed = true;
      }
      if (mine.slot && mine.slot != state.slot) {
        mine.slot.reset();
        changed = true;
      }
      if (mine.element && mine.element != state.element) {
        mine.element.reset();
        changed = true;
      }
      Behind behind = mine.behind;
      behind.join(state.behind);
      if (mine.given != state.given)
        behind = {};
      mine.given = mine.given && state.given;
      if (!(behind == mine.behind)) {
        mine.behind = behind;
        changed = true;
      }
    }
    const std::size_t anchors = mine.anchors.size();
    const std::size_t roots = mine.roots.size();
    const std::size_t vague = mine.vague.size();
    // (Where one path has no anchor below a root, the other's says nothing.)
    for (const clang::VarDecl *root : state.roots)
      if (state.isVague(root))
        addUnique(mine.vague, root);
    for (const clang::VarDecl *root : mine.roots)
      if (mine.isVague(root))
        addUnique(mine.vague, root);
    for (const Anchor &anchor : state.anchors)
      addUnique(mine.anchors, anchor);
    for (const clang::VarDecl *root : state.roots)
      addUnique(mine.roots, root);
    changed = changed || inserted || mine.anchors.size() != anchors ||
              mine.roots.size() != roots || mine.vague.size() != vague;
    if (state.ended && !mine.ended) {
      mine.ended = true;
      mine.how = state.how;
      mine.endedBy = state.endedBy;
      mine.endedAt = state.endedAt;
      changed = true;
    }
    if (mine.target &&
        (!state.target || !(state.target->place == mine.target->place))) {
      mine.target.reset();
      changed = true;
    }
  };
  for (auto &[variable, state] : into.borrows)
    if (!state.partly && !from.borrows.contains(variable)) {
      state.partly = true;
      changed = true;
    }
  for (const auto &[variable, state] : from.borrows) {
    const auto [found, inserted] = into.borrows.try_emplace(variable);
    joinBorrow(found->second, state, inserted);
    if (!found->second.partly && (inserted || state.partly)) {
      found->second.partly = true;
      changed = true;
    }
  }
  for (const auto &[variable, holds] : elseNull)
    if (BorrowState &borrow = into.borrows[variable];
        borrow.elseNull != (borrow.partly && holds)) {
      borrow.elseNull = borrow.partly && holds;
      changed = true;
    }
  for (const auto &[place, state] : from.views) {
    const auto [found, inserted] = into.views.try_emplace(place);
    joinBorrow(found->second, state, inserted);
  }
  return changed;
}

/// The declaration that names `record`: the type's, if only that does.
static const clang::Decl &namedAs(const clang::RecordDecl &record) {
  const clang::TypedefNameDecl *type = record.getTypedefNameForAnonDecl();
  return record.getIdentifier() == nullptr && type != nullptr
             ? static_cast<const clang::Decl &>(*type)
             : record;
}

/// Calls `visit` for a statement and all that is in it.
static void
forEachStatement(const clang::Stmt *statement,
                 const std::function<void(const clang::Stmt *)> &visit) {
  if (statement == nullptr)
    return;
  // (What a size is asked of is not run. Darwin's `memcpy` is a macro that
  // passes `__builtin_object_size(d, 0)`.)
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(statement);
      call != nullptr && asksObjectSize(*call))
    return;
  visit(statement);
  if (llvm::isa<clang::UnaryExprOrTypeTraitExpr>(statement))
    return;
  for (const clang::Stmt *child : statement->children())
    forEachStatement(child, visit);
}

namespace {
/// How the functions of a file are used.
struct UseFinder : clang::RecursiveASTVisitor<UseFinder> {
  using Base = clang::RecursiveASTVisitor<UseFinder>;
  using Argument = std::pair<const clang::FunctionDecl *, unsigned>;

  OwnerSummaries::Uses uses;

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
  bool TraverseFunctionDecl(clang::FunctionDecl *function) {
    given.clear();
    caller = function;
    return Base::TraverseFunctionDecl(function);
  }
  bool TraverseCallExpr(clang::CallExpr *call) {
    called.insert(call->getCallee()->IgnoreParenImpCasts());
    for (const clang::Expr *argument : call->arguments())
      giveUp(argument);
    if (!Base::TraverseCallExpr(call))
      return false;
    const clang::FunctionDecl *callee = call->getDirectCallee();
    if (callee != nullptr && caller != nullptr)
      uses.callers[callee->getCanonicalDecl()].insert(caller);
    if (callee != nullptr)
      for (unsigned i = 0; i < call->getNumArgs(); ++i)
        if (const clang::VarDecl *local = localOf(call->getArg(i))) {
          const Argument to{callee->getCanonicalDecl(), i};
          given[local].push_back(to);
          if (const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(local);
              parameter != nullptr)
            if (const auto *of = llvm::dyn_cast<clang::FunctionDecl>(
                    parameter->getDeclContext()))
              handed.emplace_back(Argument{of->getCanonicalDecl(),
                                           parameter->getFunctionScopeIndex()},
                                  to);
        }
    return true;
  }
  bool VisitBinaryOperator(clang::BinaryOperator *assign) {
    if (assign->getOpcode() == clang::BO_Assign)
      giveUp(assign->getRHS());
    return true;
  }
  bool VisitReturnStmt(clang::ReturnStmt *statement) {
    if (statement->getRetValue() != nullptr)
      giveUp(statement->getRetValue());
    return true;
  }
  bool VisitDeclRefExpr(clang::DeclRefExpr *reference) {
    const auto *named =
        llvm::dyn_cast<clang::FunctionDecl>(reference->getDecl());
    if (named != nullptr && !called.contains(reference))
      uses.addressTaken.insert(named->getCanonicalDecl());
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)

  /// What a caller of `add` gives up after it, so does one of `push`, which
  /// `add` hands its parameter.
  void handOn() {
    for (bool more = true; more;) {
      more = false;
      for (const auto &[from, to] : handed)
        if (uses.givenUpAfter.contains(from))
          more = uses.givenUpAfter.insert(to).second || more;
    }
  }

private:
  const clang::FunctionDecl *caller = nullptr;
  llvm::DenseSet<const clang::Expr *> called;
  /// The arguments each variable was, in the function so far.
  std::map<const clang::VarDecl *, std::vector<Argument>> given;
  std::vector<std::pair<Argument, Argument>> handed;

  [[nodiscard]] static const clang::VarDecl *localOf(const clang::Expr *value) {
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(value->IgnoreParenCasts());
    const auto *local = named == nullptr
                            ? nullptr
                            : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    return local != nullptr && local->hasLocalStorage() &&
                   local->getType()->isPointerType()
               ? local
               : nullptr;
  }
  void giveUp(const clang::Expr *value) {
    if (const auto found = given.find(localOf(value)); found != given.end())
      uses.givenUpAfter.insert(found->second.begin(), found->second.end());
  }
};

/// The checker for one function.
class Ownership {
public:
  Ownership(clang::ASTContext &ast, const clang::FunctionDecl &function,
            SafeUnit &unit, const RuleReport &report, OwnerSummaries &summaries,
            FixPlanner *fixes)
      : ast(ast), function(function), unit(unit), report(report),
        summaries(summaries), fixes(fixes), sources(ast.getSourceManager()),
        // ParentMap and the CFG take a mutable body; neither changes it.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        parents(const_cast<clang::Stmt *>(function.getBody())),
        replacing(function.getBody(), ast) {}

  void run() {
    const clang::Stmt *body = function.getBody();
    if (body == nullptr)
      return;
    if (!probing)
      annotatedBorrow = betterBorrowing(*body);
    findElements(body);
    classifyLocals(body);
    conditions = hasConditions();
    findSearchKeys(body);
    // (RFC 0064 §4: a struct taken by value that its caller keeps.)
    for (const clang::ParmVarDecl *parameter : function.parameters())
      if (isLent(parameter->getType())) {
        lentRecords.insert(parameter);
        searchKeys.insert(parameter);
      }
    findCounts(body);
    if (summary == nullptr) {
      checkCounts(body);
      checkElements(body);
      checkConstKept(body);
      checkKept();
      reportTaken();
      reportGiven(body);
      reportUntouched();
    }
    // A function that names no owner, makes or takes none and holds no
    // struct with owners has nothing for the rules to follow.
    if (!relevant)
      return;
    clang::CFG::BuildOptions options;
    options.setAllAlwaysAdd();
    options.AddLifetime = true;
    std::unique_ptr<clang::CFG> cfg = clang::CFG::buildCFG(
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        &function, const_cast<clang::Stmt *>(body), &ast, options);
    graph = cfg.get();
    // (`T *a = p, *b;` is two statements there, which stand in it here.)
    if (graph != nullptr)
      for (const auto &[single, written] : graph->synthetic_stmts())
        parents.setParent(single, written);
    const auto spares = [this](const clang::Expr &e) {
      const auto *call = llvm::dyn_cast<clang::CallExpr>(&e);
      return call != nullptr && leavesMembers(*call);
    };
    PathTests tests(
        ast,
        [this](const clang::VarDecl *variable) {
          return addressed.contains(variable);
        },
        spares);
    if (graph != nullptr && summary == nullptr && (!probing || probesPaths) &&
        tests.find(*graph) && (probing || betterApart()))
      paths = &tests;
    const llvm::scope_exit over([this] { paths = nullptr; });
    const bool settled =
        graph != nullptr && (paths != nullptr ? solveApart() : solve());
    if (settled && summary == nullptr)
      checkRefills();
    if (summary != nullptr)
      summary->settled = settled;
    else if (!settled)
      // Amendment 17: no claim is made, and the ledger says so.
      for (SafeUnit::Definition &definition : unit.definitions)
        if (definition.name == function.getName())
          definition.tier = "unsettled";
  }

private:
  /// The places, as they are written, whose block an error said is lost.
  std::set<const clang::Expr *> overwritten;

  /// Amendment 137: an owner in an element, or that a reference names, which
  /// is stored over with nothing after the store before that could have taken
  /// its block.
  void checkRefills() {
    // (No point in the function is being looked at any more.)
    here = nullptr;
    const auto fills = [this](const clang::BinaryOperator &assign) {
      const clang::Expr *target = assign.getLHS();
      if (!target->getType()->isPointerType())
        return false;
      const Located slot = placeOf(target);
      if (!slot.owner || (slot.known && slot.named))
        return false;
      const Value value = classify(assign.getRHS());
      return value.kind == Value::Kind::OwnedCall ||
             (value.kind == Value::Kind::Load && value.place.known &&
              value.place.named && value.place.place.path.empty() &&
              isOwnerVariable(*value.place.place.root));
    };
    findRefills(
        *graph, parents, ast,
        {.fills = fills,
         .leavesOwners =
             [this](const clang::CallExpr &call) {
               return leavesGlobals(call);
             },
         .same = [this](const clang::Expr *a,
                        const clang::Expr *b) { return sameSlot(a, b); }},
        [this](const clang::BinaryOperator &filled,
               const clang::BinaryOperator &again) {
          if (overwritten.contains(again.getLHS()))
            return;
          const std::string name = text(again.getLHS());
          error(again.getExprLoc(), rule::OwnerLeak,
                "'" + name +
                    "' is assigned over while it may still own its "
                    "block",
                filled.getExprLoc(),
                "'" + name +
                    "' owns a block since here, and nothing took it: release "
                    "it first, or drop the store that is not needed");
        });
  }

  /// Amendment 113: `T *WEAVEC_OWNED next = n->next;` takes the block at once,
  /// or borrows it until the next assignment of `n->next`, as a local with no
  /// annotation does. Either reading is one that the rules hold for: whether
  /// the second leaves fewer errors in this function.
  [[nodiscard]] bool betterBorrowing(const clang::Stmt &body) const {
    const auto [known, added] = summaries.borrowing.emplace(&function, false);
    if (!added)
      return known->second;
    bool annotated = false;
    forEachStatement(&body, [&](const clang::Stmt *each) {
      if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(each))
        for (const clang::Decl *decl : declaration->decls())
          if (const auto *local = llvm::dyn_cast<clang::VarDecl>(decl))
            annotated = annotated || (local->hasLocalStorage() &&
                                      isOwnerType(local->getType()));
    });
    if (!annotated)
      return false;
    const unsigned taken = errorsWith(/*borrow=*/false, /*apart=*/false);
    const bool better =
        taken != 0 && errorsWith(/*borrow=*/true, /*apart=*/false) < taken;
    summaries.borrowing[&function] = better;
    return better;
  }

  /// The errors that a reading of this function leaves, which is not reported.
  [[nodiscard]] unsigned errorsWith(bool borrow, bool apart) const {
    unsigned count = 0;
    const RuleReport counting = [&count](clang::SourceLocation, llvm::StringRef,
                                         llvm::StringRef, clang::SourceLocation,
                                         llvm::StringRef) { ++count; };
    SafeUnit scratch;
    scratch.definedSafe = unit.definedSafe;
    Ownership probe(ast, function, scratch, counting, summaries, nullptr);
    probe.probing = true;
    probe.probesPaths = apart;
    probe.annotatedBorrow = borrow;
    probe.run();
    return probe.differs ? std::numeric_limits<unsigned>::max() : count;
  }

  /// Amendment 123: whether the paths of this function that its flags and
  /// repeated tests tell apart, each looked at by itself, leave fewer errors
  /// than the paths joined.
  [[nodiscard]] bool betterApart() const {
    const unsigned joined = errorsWith(annotatedBorrow, /*apart=*/false);
    return joined != 0 && errorsWith(annotatedBorrow, /*apart=*/true) < joined;
  }

  clang::ASTContext &ast;
  const clang::FunctionDecl &function;
  SafeUnit &unit;
  const RuleReport &report;
  OwnerSummaries &summaries;
  FixPlanner *fixes;
  /// RFC 0064: a change of a count, the call that stands for it, and how many
  /// of the shares it counts no assignment before it took.
  struct Count {
    CountStep step;
    const clang::CallExpr *call = nullptr;
    int left = 0;
  };
  std::map<const clang::Stmt *, Count> countSteps;
  /// Those that give a share up, by the call.
  std::map<const clang::CallExpr *, const Count *> givenAway;
  /// The assignments that take a share which is counted after them.
  std::map<const clang::Stmt *, const clang::CallExpr *> takenFirst;
  /// The pointers whose shares the function counts, as it names them.
  std::set<std::string> countedNames;
  /// What the function leaves, when it is looked at for its callers.
  OwnerSummary *summary = nullptr;
  /// Paths are kept apart by these.
  const PathTests *paths = nullptr;
  /// Amendment 114: the arms of `?:` that end a block, and the flow there.
  std::set<std::pair<const clang::AbstractConditionalOperator *, bool>> armEnds;
  /// (One for each of the paths that are kept apart.)
  std::map<std::pair<const clang::AbstractConditionalOperator *, bool>,
           std::vector<Flow>>
      armFlows;
  /// Amendment 112: what is asked of the calls of this function, and the
  /// answer.
  const OwnerSummaries::Taken *question = nullptr;
  const clang::CallExpr *answer = nullptr;
  const clang::SourceManager &sources;
  clang::ParentMap parents;
  const clang::CFG *graph = nullptr;
  /// Owner locals (§2) and borrow locals (§5).
  llvm::DenseSet<const clang::VarDecl *> ownerLocals;
  llvm::DenseSet<const clang::VarDecl *> borrowLocals;
  /// The value of a place, and a local's name, as the flow made them.
  llvm::DenseMap<const clang::Expr *, const clang::Expr *> loads;
  llvm::DenseMap<const clang::VarDecl *, const clang::Expr *> declaredNames;
  /// Amendment 25: the parameters whose struct the function initializes.
  llvm::DenseSet<const clang::VarDecl *> initialized;
  /// Amendment 37: the pointer parameters of which the function keeps no
  /// copy, so that it changes what they point to only through their names.
  llvm::DenseSet<const clang::VarDecl *> followed;
  /// Amendment 21: local structs, and arrays of them, whose `WEAVEC_BORROWED`
  /// fields the flow follows: their address is only given to calls.
  llvm::DenseSet<const clang::VarDecl *> viewLocals;
  /// Borrow locals that only ever hold pointers reached from parameters
  /// and owners (`owner-path` may go through them).
  llvm::DenseSet<const clang::VarDecl *> pathLocals;
  /// Amendment 32: the owner locals with no annotation that start as a
  /// borrow (`T *n = find(t, k); if (!n) n = make(k);`).
  llvm::DenseSet<const clang::VarDecl *> foundLocals;
  /// Amendment 92: the owner locals that point to an array of the function's
  /// own on some path, and that array.
  llvm::DenseMap<const clang::VarDecl *, const clang::VarDecl *> insideLocals;
  /// Amendment 105: local structs that borrow what their owners' members hold.
  llvm::DenseSet<const clang::VarDecl *> searchKeys;
  /// RFC 0064 §4: the parameters that are structs which the caller keeps.
  llvm::DenseSet<const clang::VarDecl *> lentRecords;
  /// Of `foundLocals`: where null went into the one place it was read from.
  llvm::DenseMap<const clang::VarDecl *, const clang::Stmt *> tookAt;
  /// Amendment 126: the assignments that give a node on to the local that walks
  /// the list from it, `node = head` in `p = node = head;`, and that one.
  llvm::DenseMap<const clang::BinaryOperator *, const clang::BinaryOperator *>
      walkers;
  /// The local that has the node which each such local left.
  llvm::DenseMap<const clang::VarDecl *, const clang::VarDecl *> lefts;
  /// Amendment 127: the local that each call's result is taken to be given to;
  /// the members assigned through one, by the program's expression; and that
  /// expression by the other.
  llvm::DenseMap<const clang::CallExpr *, const clang::VarDecl *> resultLocals;
  llvm::DenseMap<const clang::MemberExpr *, const clang::Expr *> throughResults;
  llvm::DenseMap<const clang::MemberExpr *, const clang::MemberExpr *>
      spelledAs;
  /// Of `ownerLocals`: those that may take back a block they gave to a place
  /// (`l->head = n; … l->head = n->next; free(n);`).
  llvm::DenseSet<const clang::VarDecl *> regained;
  /// Amendment 70: the locals and parameters that are taken out of the place
  /// that owns them (`l->head = n->next; ... free(n);`), of which the function
  /// does not say that it is that place.
  llvm::DenseSet<const clang::VarDecl *> unlinked;
  /// The locals that an assignment gives a value.
  llvm::DenseSet<const clang::VarDecl *> storedLocals;
  /// Amendment 120: the nodes that take the place of others.
  Replacements replacing;
  /// Amendment 34: `prev`, one node behind the owner local `cur`, by the
  /// link `next`.
  struct Trail {
    const clang::VarDecl *prior = nullptr;
    const clang::FieldDecl *link = nullptr;
  };
  std::map<const clang::VarDecl *, Trail> trails;
  llvm::DenseSet<const clang::VarDecl *> priors;
  /// Amendment 133: the locals that are given another one, which then walks
  /// on, each with that one.
  std::set<std::pair<const clang::VarDecl *, const clang::VarDecl *>> pairs;
  /// While the slot of a block is assigned: a place below the slot is one
  /// below the local that takes the block (`l->head = l->head->next;`).
  std::optional<std::pair<Place, Place>> standing;
  /// Amendment 76: a place that the next statement assigns, though the struct
  /// it is in moves before.
  std::optional<Place> refilled;
  /// Amendment 134: those of a node that the statement being processed stores,
  /// which a later one assigns.
  llvm::SmallVector<Place, 2> filledLate;
  /// Pointer parameters the body assigns: borrows that start as the
  /// caller's pointer, not the caller's pointer throughout.
  llvm::DenseSet<const clang::VarDecl *> reassigned;
  /// Pointer parameters the body reads once, to give a local another type:
  /// `struct list *list = context;`.
  llvm::DenseSet<const clang::VarDecl *> renamed;
  /// Amendment 23: the types of the pointer locals that do not say that what
  /// they point to are owners, and are only given pointers to owners.
  llvm::DenseMap<const clang::VarDecl *, clang::QualType> madeOf;
  /// The flow at the statement being looked at.
  mutable const Flow *here = nullptr;
  /// Variables whose address the body takes: something else may assign them.
  llvm::DenseSet<const clang::VarDecl *> addressed;
  /// Those of them whose address something may still have after the call that
  /// it was given to.
  llvm::DenseSet<const clang::VarDecl *> exposed;
  /// Pointer variables and fields the body indexes or steps: each points to
  /// an array.
  llvm::DenseSet<const clang::ValueDecl *> indexed;
  /// Locals of which an error said that they own on some paths only: the next
  /// ones would say the same of what follows from it.
  llvm::SmallPtrSet<const clang::VarDecl *, 2> explained;
  /// While the errors are reported: the flow into each block, and the block
  /// they are reported in.
  const std::vector<Flow> *solved = nullptr;
  const clang::CFGBlock *atBlock = nullptr;
  /// Where `keptBy` puts the facts of other files that it rests on.
  mutable std::vector<std::string> *asked = nullptr;
  /// RFC 0062 §5: for what gave up a place's block, what did on other paths
  /// that meet there, and whether `wholly`.
  std::map<const clang::Stmt *, std::map<const clang::Stmt *, bool>> alsoLeft;
  /// Caches of the two type questions asked most.
  mutable llvm::DenseMap<const void *, bool> ownerTypes;
  mutable llvm::DenseMap<const void *, bool> holding;
  /// Summary mode: the flow before each `return` of a local that owns.
  std::map<const clang::ReturnStmt *, Flow> beforeReturn;
  std::set<std::pair<clang::SourceLocation::UIntTy, std::string>> reported;
  llvm::DenseSet<const clang::VarDecl *> recordedGlobals;
  /// Amendment 113: how annotated locals are read, and whether this run is
  /// one that finds that out.
  bool annotatedBorrow = false;
  bool probing = false;
  /// Amendment 123: whether this run is one that finds out if paths should be
  /// kept apart; and whether it did not settle, or two paths need another check
  /// at one statement.
  bool probesPaths = false;
  bool differs = false;
  /// RFC 0063: a parameter's declaration has a condition of the result.
  bool conditions = false;
  /// A block is being moved from one element of an array to another.
  bool withinArray = false;
  bool emit = false;
  /// The function names an owner, or makes, takes or holds one.
  bool relevant = false;
  /// The branch being refined cannot be taken.
  bool infeasible = false;

  //===--------------------------------------------------------------------===//
  // Types and declarations
  //===--------------------------------------------------------------------===//

  [[nodiscard]] bool isOwnerType(clang::QualType type) const {
    if (type.isNull() || !type->isPointerType())
      return false;
    const auto [found, inserted] =
        ownerTypes.try_emplace(type.getAsOpaquePtr(), false);
    if (inserted)
      found->second = hasAnnotation(annotationsOf(type, ast), OwnedAnnotation);
    return found->second;
  }

  [[nodiscard]] bool isOwnerVariable(const clang::VarDecl &variable) const {
    // (Amendment 70: a parameter that borrows, once it was taken out.)
    if (llvm::isa<clang::ParmVarDecl>(variable))
      return isOwnerType(variable.getType()) ||
             (unlinked.contains(&variable) && here != nullptr &&
              here->owners.contains(Place{.root = &variable}));
    return ownerLocals.contains(&variable) ||
           (!variable.hasLocalStorage() && isOwnerType(variable.getType()));
  }

  /// A record that holds owners in its own bytes (fields, nested records).
  [[nodiscard]] bool holdsOwners(clang::QualType type,
                                 unsigned depth = 0) const {
    if (depth > 8)
      return false;
    if (depth == 0) {
      // (Not the canonical type's: an array's elements carry annotations.)
      const void *key = type.getAsOpaquePtr();
      if (const auto found = holding.find(key); found != holding.end())
        return found->second;
      const bool holds = holdsOwners(type, 1);
      holding[key] = holds;
      return holds;
    }
    if (const auto *array = ast.getAsArrayType(type))
      return isOwnerType(array->getElementType()) ||
             holdsOwners(array->getElementType(), depth + 1);
    const clang::RecordDecl *record = type->getAsRecordDecl();
    if (record == nullptr || record->getDefinition() == nullptr)
      return false;
    return llvm::any_of(record->getDefinition()->fields(),
                        [&](const clang::FieldDecl *field) {
                          return isOwnerType(field->getType()) ||
                                 holdsOwners(field->getType(), depth + 1);
                        });
  }

  /// Which owners of a record `ownerFields` lists.
  enum class Members : std::uint8_t {
    /// Those it always has: a union's depend on which member it holds, which
    /// the flow does not follow.
    Always,
    /// And every member of a union.
    Unions,
    /// Those it may have: every member of a union too, and an array of
    /// owners as one place, the array's.
    Any,
  };

  /// The owner places in the bytes of a `type` at `prefix`, through
  /// nested records, not through pointers.
  void ownerFields(clang::QualType type, const Place &prefix,
                   llvm::SmallVectorImpl<Place> &out,
                   Members members = Members::Always,
                   unsigned depth = 0) const {
    if (depth > 8)
      return;
    const clang::RecordDecl *record = type->getAsRecordDecl();
    if (record == nullptr || record->getDefinition() == nullptr ||
        (record->isUnion() && members == Members::Always))
      return;
    for (const clang::FieldDecl *field : record->getDefinition()->fields()) {
      const Place place = prefix.with(stepOf(field));
      if (field->getType()->isRecordType())
        ownerFields(field->getType(), place, out, members, depth + 1);
      else if (isOwnerType(field->getType()) ||
               (members == Members::Any && field->getType()->isArrayType() &&
                holdsOwners(field->getType())))
        out.push_back(place);
    }
  }

  /// The owners a function that is given a pointer to `type` may set: those of
  /// a struct, or the one owner that the pointer points to.
  void pointedOwners(clang::QualType type, const Place &prefix,
                     llvm::SmallVectorImpl<Place> &out) const {
    if (isOwnerType(type))
      out.push_back(prefix);
    else
      ownerFields(type, prefix, out, Members::Unions);
  }

  [[nodiscard]] static unsigned fieldCount(const Place &place) {
    return static_cast<unsigned>(
        llvm::count_if(place.path, [](std::uintptr_t step) {
          return step != StepDeref && step != StepIndex;
        }));
  }

  [[nodiscard]] static const clang::FunctionProtoType *
  prototypeOf(const clang::CallExpr &call) {
    if (const clang::FunctionDecl *callee = call.getDirectCallee())
      return callee->getType()->getAs<clang::FunctionProtoType>();
    clang::QualType type = call.getCallee()->IgnoreParenImpCasts()->getType();
    if (type->isPointerType())
      type = type->getPointeeType();
    return type->getAs<clang::FunctionProtoType>();
  }

  /// The declared type of parameter `index` of the called function, or
  /// null for a variadic argument.
  [[nodiscard]] static clang::QualType
  parameterType(const clang::CallExpr &call, unsigned index) {
    if (const clang::FunctionDecl *callee = call.getDirectCallee();
        callee != nullptr && index < callee->getNumParams())
      return callee->getParamDecl(index)->getType();
    if (const auto *prototype = prototypeOf(call);
        prototype != nullptr && index < prototype->getNumParams())
      return prototype->getParamType(index);
    return {};
  }

  [[nodiscard]] bool returnsOwner(const clang::CallExpr &call) const {
    if (const clang::FunctionDecl *callee = call.getDirectCallee()) {
      if (isOwnerType(callee->getReturnType()))
        return true;
      const core::LibraryMatch row = rowOf(call);
      return row.entry != nullptr && row.entry->owned;
    }
    const auto *prototype = prototypeOf(call);
    return prototype != nullptr && isOwnerType(prototype->getReturnType());
  }

  /// §2: a fresh block's owners are null (the runtime zeroes it). So are
  /// those of a block from an allocator of the program's (its owned result
  /// is a `void *`): it has no type to hold owners in.
  [[nodiscard]] bool freshAllocation(const clang::CallExpr &call) const {
    // A function declared `__attribute__((malloc))` says the same of its
    // owned result (amendment: S0's M15).
    if (const clang::FunctionDecl *callee = call.getDirectCallee();
        callee != nullptr && callee->hasAttr<clang::RestrictAttr>() &&
        isOwnerType(callee->getReturnType()))
      return true;
    if (const auto *prototype = prototypeOf(call);
        prototype != nullptr && isOwnerType(prototype->getReturnType()) &&
        prototype->getReturnType()->getPointeeType()->isVoidType())
      return true;
    const core::LibraryMatch row = rowOf(call);
    if (row.entry == nullptr || !row.entry->owned ||
        !row.entry->releasedBy.empty())
      return false;
    return llvm::none_of(row.entry->params, [](const core::LibraryParam &p) {
      return p.effect == core::LibraryParam::Effect::Realloc;
    });
  }

  enum class Effect : std::uint8_t {
    Borrow,
    Consume,
    Release,
    Realloc,
    /// The call stores an owner through the argument. `Replace` drops what
    /// was there without a look, as `asprintf` does; `Update` takes it over:
    /// `getline`, which reallocates it, and a function of the program, which
    /// is checked to release it, or to keep it, itself.
    Replace,
    Update,
  };

  [[nodiscard]] Effect effectOf(const clang::CallExpr &call,
                                unsigned index) const {
    const core::LibraryMatch row = rowOf(call);
    if (row.entry != nullptr) {
      const int rowArgument = row.rowArgument(index);
      const core::LibraryParam *param =
          rowArgument < 0
              ? nullptr
              : row.entry->param(static_cast<unsigned>(rowArgument));
      if (param != nullptr) {
        if (param->effect == core::LibraryParam::Effect::Release)
          return Effect::Release;
        if (param->effect == core::LibraryParam::Effect::Realloc)
          return Effect::Realloc;
        if (param->owner)
          return param->access == core::LibraryParam::Access::ReadWrite
                     ? Effect::Update
                     : Effect::Replace;
      }
    }
    const clang::QualType type = parameterType(call, index);
    if (isOwnerType(type))
      return Effect::Consume;
    if (!type.isNull() && type->isPointerType() &&
        isOwnerType(type->getPointeeType()))
      return Effect::Update;
    return Effect::Borrow;
  }

  [[nodiscard]] std::string calleeName(const clang::CallExpr &call) const {
    if (const clang::FunctionDecl *callee = call.getDirectCallee())
      return callee->getName().str();
    return text(call.getCallee()->IgnoreParenImpCasts());
  }

  //===--------------------------------------------------------------------===//
  // Text
  //===--------------------------------------------------------------------===//

  [[nodiscard]] std::string text(const clang::Expr *expression) const {
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(expression))
      if (const clang::MemberExpr *spelled = spelledAs.lookup(member))
        return text(spelled);
    const llvm::StringRef spelled = clang::Lexer::getSourceText(
        clang::CharSourceRange::getTokenRange(expression->getSourceRange()),
        sources, ast.getLangOpts());
    if (!spelled.empty() && spelled.size() <= 48)
      return spelled.str();
    if (countSteps.contains(expression) && expression->getExprLoc().isMacroID())
      if (const llvm::StringRef used = clang::Lexer::getSourceText(
              sources.getExpansionRange(expression->getSourceRange()), sources,
              ast.getLangOpts());
          !used.empty() && used.size() <= 48)
        return used.str();
    // (`(o)`, of a macro's parameter.)
    const clang::Expr *bare = expression->IgnoreParenImpCasts();
    if (bare != expression && spelled.empty())
      return text(bare);
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(bare))
      return reference->getDecl()->getName().str();
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(bare))
      return member->getMemberDecl()->getName().str();
    return "the value";
  }

  /// A place's path from its step `from`: '.name', '.pair.left'.
  [[nodiscard]] static std::string text(const Place &place, std::size_t from) {
    std::string out;
    bool deref = false;
    for (const std::uintptr_t step : llvm::drop_begin(place.path, from)) {
      if (step != StepDeref && step != StepIndex) {
        // (`v->text`, a member of a union with no name.)
        if (fieldOf(step)->isAnonymousStructOrUnion())
          continue;
        out += cat(deref ? "->" : ".", fieldOf(step)->getName().str());
      }
      deref = step == StepDeref;
    }
    return out;
  }

  [[nodiscard]] static std::string text(const Place &place) {
    std::string out =
        place.root != nullptr ? place.root->getName().str() : "the value";
    bool deref = false;
    for (const std::uintptr_t step : place.path) {
      if (step == StepDeref) {
        if (deref)
          out = cat("(*", out, ")");
        deref = true;
        continue;
      }
      if (step == StepIndex) {
        out += "[...]";
        deref = false;
        continue;
      }
      if (fieldOf(step)->isAnonymousStructOrUnion())
        continue;
      out += deref ? "->" : ".";
      out += fieldOf(step)->getName().str();
      deref = false;
    }
    if (deref)
      out = "*" + out;
    return out;
  }

  /// How to assign an owner that was moved out of `place`: null, or, for a
  /// tagged union's, its tag, and for an array's, the struct.
  [[nodiscard]] static std::string assignment(const Place &place) {
    Place at{.root = place.root};
    for (const std::uintptr_t step : place.path) {
      if (step != StepDeref && step != StepIndex) {
        const clang::FieldDecl *field = fieldOf(step);
        if (const auto tagged = taggedUnion(*field);
            tagged && tagged->tag != nullptr)
          return text(at.with(stepOf(tagged->tag))) +
                 " = …;' (another value: storing the tag clears the union)";
        if (field->getType()->isArrayType() && field->getParent()->isStruct())
          return cat(text(at), " = (struct ",
                     field->getParent()->getNameAsString(), "){0};'");
      }
      at.path.push_back(step);
    }
    return text(place) + " = NULL;'";
  }

  [[nodiscard]] std::string described(How how, const clang::Stmt *cause) const {
    const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(cause);
    switch (how) {
    case How::Released:
      return "released" + (call != nullptr ? " by '" + calleeName(*call) + "'"
                                           : std::string());
    case How::Realloc:
      return "released by '" +
             (call != nullptr ? calleeName(*call) : std::string("realloc")) +
             "'";
    case How::Returned:
      return "returned";
    case How::Stored:
      if (const auto *assign =
              llvm::dyn_cast_or_null<clang::BinaryOperator>(cause))
        return "moved into '" + text(assign->getLHS()) + "'";
      if (const auto *declaration =
              llvm::dyn_cast_or_null<clang::DeclStmt>(cause);
          declaration != nullptr && declaration->isSingleDecl())
        if (const auto *variable =
                llvm::dyn_cast<clang::VarDecl>(declaration->getSingleDecl()))
          return "moved into '" + variable->getName().str() + "'";
      return "moved";
    case How::Moved:
    case How::Call:
      if (call != nullptr && isGiven(*call))
        return "given up by '" + calleeName(*call) + "'";
      return "moved" + (call != nullptr ? " to '" + calleeName(*call) + "'"
                                        : std::string());
    case How::Replaced:
      return "replaced";
    case How::Lent:
    case How::None:
      break;
    }
    return "moved";
  }

  [[nodiscard]] static clang::SourceLocation
  locationOf(const clang::Stmt *statement) {
    if (statement == nullptr)
      return {};
    if (const auto *expression = llvm::dyn_cast<clang::Expr>(statement))
      return expression->getExprLoc();
    return statement->getBeginLoc();
  }

  /// `wanted`: what would make the code right (RFC 0061).
  void error(clang::SourceLocation at, llvm::StringRef rule,
             const std::string &message, clang::SourceLocation noteAt,
             const std::string &note, std::optional<Want> wanted = {}) {
    if (!emit)
      return;
    const clang::SourceLocation file =
        at.isValid() ? sources.getFileLoc(at) : at;
    if (!reported.emplace(file.getRawEncoding(), rule.str() + message).second)
      return;
    if (wanted && fixes != nullptr)
      fixes->want(at, *std::move(wanted));
    report(at, rule, message, noteAt, note);
  }

  /// RFC 0061 §2: `value` is an owner's; `into`, the declarations that say
  /// so already.
  [[nodiscard]] static Want
  ownedWant(const clang::Expr *value,
            std::vector<const clang::Decl *> into = {}) {
    const bool given = !into.empty();
    return {.kind = Want::Kind::Owned,
            .expression = value,
            .subjects = std::move(into),
            .into = given};
  }

  /// RFC 0061 §2, §3: what the block of `place`, which is never released,
  /// needs: the place it was stored in is an owner (`copied`), or the last
  /// call that could change it (`since`) releases it.
  [[nodiscard]] Want leakWant(const OwnerState &state, const Place &place) {
    if (const auto *stored =
            llvm::dyn_cast_or_null<clang::BinaryOperator>(state.copied);
        stored != nullptr && stored->getOpcode() == clang::BO_Assign)
      return ownedWant(stored->getLHS());
    // (No fix: the declaration this contradicts, if one says it owns.)
    Want wanted{.kind = Want::Kind::Drops, .subjects = {place.root}};
    const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(state.since);
    if (fixes == nullptr || !emit || state.copied != nullptr ||
        call == nullptr || call->getDirectCallee() == nullptr)
      return wanted;
    const clang::FunctionDecl *definition =
        call->getDirectCallee()->getDefinition();
    if (definition == nullptr) {
      wanted.expression = call;
      return wanted;
    }
    const OwnerSummary &callee = summaryOf(*call);
    for (unsigned i = 0; callee.settled && i < call->getNumArgs() &&
                         i < definition->getNumParams();
         ++i)
      if (const Value value = classify(call->getArg(i));
          value.place.named && value.place.place.root == place.root &&
          droppable(definition->getParamDecl(i)->getType()) &&
          !callee.keeps.contains(i))
        wanted.declaration = definition->getParamDecl(i);
    return wanted;
  }

  /// The one function declared before this that takes a pointer to `type` and
  /// no more, returns nothing, and whose parameter is as `takes` says; null if
  /// there is none, or `others` says that there are more.
  [[nodiscard]] const clang::FunctionDecl *
  releaserOf(clang::QualType type,
             llvm::function_ref<bool(const clang::FunctionDecl &)> takes,
             bool &others) const {
    const clang::FunctionDecl *found = nullptr;
    others = false;
    for (const clang::Decl *each : ast.getTranslationUnitDecl()->decls()) {
      const auto *candidate = llvm::dyn_cast<clang::FunctionDecl>(each);
      if (candidate == nullptr || candidate->getIdentifier() == nullptr ||
          candidate->getNumParams() != 1 || candidate->isVariadic() ||
          !candidate->getReturnType()->isVoidType() ||
          candidate->getCanonicalDecl() == function.getCanonicalDecl() ||
          sources.isInSystemHeader(candidate->getLocation()) ||
          !sources.isBeforeInTranslationUnit(candidate->getLocation(),
                                             function.getLocation()))
        continue;
      const clang::QualType parameter = candidate->getParamDecl(0)->getType();
      if (!parameter->isPointerType() ||
          parameter->getPointeeType().isConstQualified() ||
          !clang::ASTContext::hasSameUnqualifiedType(
              parameter->getPointeeType(), type) ||
          !takes(*candidate))
        continue;
      if (found != nullptr &&
          found->getCanonicalDecl() != candidate->getCanonicalDecl())
        others = true;
      found = candidate;
    }
    return others ? nullptr : found;
  }

  /// Whether a `type` points to another of its kind, which it may own (no
  /// declaration needs to say so yet).
  [[nodiscard]] static bool linked(clang::QualType type) {
    const clang::RecordDecl *record = type->getAsRecordDecl();
    record = record == nullptr ? nullptr : record->getDefinition();
    return record != nullptr &&
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             const clang::QualType below = field->getType();
             return below->isPointerType() &&
                    below->getPointeeType()->getAsRecordDecl() != nullptr &&
                    below->getPointeeType()
                            ->getAsRecordDecl()
                            ->getDefinition() == record;
           });
  }

  /// Whether what a `pointer` points to has one link to its kind that owns and
  /// another that does not (`next` and `prev`).
  [[nodiscard]] bool linksBack(clang::QualType pointer) const {
    const clang::RecordDecl *record =
        pointer->isPointerType() ? pointer->getPointeeType()->getAsRecordDecl()
                                 : nullptr;
    record = record == nullptr ? nullptr : record->getDefinition();
    if (record == nullptr)
      return false;
    bool owns = false;
    bool refers = false;
    for (const clang::FieldDecl *field : record->fields()) {
      const clang::QualType type = field->getType();
      const clang::RecordDecl *below =
          type->isPointerType() ? type->getPointeeType()->getAsRecordDecl()
                                : nullptr;
      if (below == nullptr || below->getDefinition() != record)
        continue;
      (isOwnerType(type) ? owns : refers) = true;
    }
    return owns && refers;
  }
  /// Whether `value` is, or is a local that starts as, a member with no
  /// annotation beside one of its type that owns: the `tail` of a list whose
  /// `head` does. It is a reference as it says.
  [[nodiscard]] bool besideOwner(const clang::Expr *value) const {
    if (const auto *local = variableOf(value->IgnoreParenCasts());
        local != nullptr && local->hasInit())
      value = local->getInit();
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(value->IgnoreParenCasts());
    const auto *field =
        member == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    return field != nullptr && linksBack(field->getType()) &&
           llvm::any_of(field->getParent()->fields(),
                        [&](const clang::FieldDecl *other) {
                          return other != field &&
                                 isOwnerType(other->getType()) &&
                                 clang::ASTContext::hasSameUnqualifiedType(
                                     other->getType()->getPointeeType(),
                                     field->getType()->getPointeeType());
                        });
  }
  /// The note for a node of such a structure that is given up through another
  /// pointer than its owner.
  [[nodiscard]] std::string throughItsLink(clang::QualType pointer) const {
    return cat(
        "a '",
        pointer->getPointeeType().getUnqualifiedType().getAsString(
            ast.getPrintingPolicy()),
        "' is owned by one link: go from the head to that link, and take "
        "the node out of it ('weavec explain owner-path' shows how, under "
        "'Lists linked both ways')");
  }

  /// The statement that releases what `place`, a local or a member of one,
  /// owns; empty if there is no telling.
  [[nodiscard]] std::string releaseOf(const OwnerState &state,
                                      const Place &place) {
    if ((state.bits & (StateMoved | StatePending)) != 0 ||
        llvm::any_of(place.path, [](std::uintptr_t step) {
          return step == StepDeref || step == StepIndex;
        }))
      return "";
    bool others = false;
    // (A struct's own function, for all of its owners.)
    const clang::QualType whole = place.root->getType();
    if (!place.path.empty())
      if (const clang::FunctionDecl *drops = releaserOf(
              whole,
              [&](const clang::FunctionDecl &each) {
                const clang::QualType type = each.getParamDecl(0)->getType();
                if (isOwnerType(type))
                  return false;
                if (isDrops(type))
                  return true;
                const OwnerSummary &callee = summaryOf(&each);
                // (One that starts the struct forgets what it had.)
                return callee.settled && !callee.keeps.contains(0) &&
                       !callee.initializes.contains(0);
              },
              others))
        return cat(drops->getName(), "(&", place.root->getName(), ");");
    const clang::QualType type = declaredType(place);
    if (type.isNull() || !type->isPointerType())
      return "";
    const clang::QualType pointee = type->getPointeeType();
    const std::string name = text(place);
    if (const clang::FunctionDecl *releases = releaserOf(
            pointee,
            [&](const clang::FunctionDecl &each) {
              return isOwnerType(each.getParamDecl(0)->getType());
            },
            others);
        // (`node_free(l->head)` frees one node of the list.)
        releases != nullptr &&
        (state.fresh || walks(*releases) || !linked(pointee)))
      return cat((state.bits & StateNull) != 0 ? cat("if (", name, ") ") : "",
                 releases->getName(), "(", name, ");");
    // What `free` leaves behind, or did not make, is not for it.
    const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(state.since);
    if (pointee->isIncompleteType() || pointee->isFunctionType() ||
        (call != nullptr && call->getDirectCallee() != nullptr &&
         rowOf(*call).entry != nullptr && !freed(*call)) ||
        (others && holdsOwners(pointee)))
      return "";
    llvm::SmallVector<Place, 8> below;
    ownerFields(pointee, Place{}, below, Members::Any);
    if (isOwnerType(pointee) ||
        ((!below.empty() || linked(pointee)) && !state.fresh))
      return "";
    return cat("free(", name, ");");
  }

  /// What releases the block of `place`, which is written `name`: the one
  /// function of the program that takes its type over (and what it links to),
  /// or `free`.
  [[nodiscard]] std::string freeing(const Place &place, const std::string &name,
                                    const OwnerState &state) {
    if (const std::optional<llvm::StringRef> own = familyOf(state.since);
        own && !own->empty() && !state.mixed)
      return cat(own->str(), "(", name, ", ...);");
    const clang::QualType type = declaredType(place);
    bool others = false;
    const clang::FunctionDecl *releases =
        type.isNull() || !type->isPointerType()
            ? nullptr
            : releaserOf(
                  type->getPointeeType(),
                  [&](const clang::FunctionDecl &each) {
                    return isOwnerType(each.getParamDecl(0)->getType());
                  },
                  others);
    return cat(releases != nullptr &&
                       (walks(*releases) || !linked(type->getPointeeType()))
                   ? releases->getName()
                   : llvm::StringRef("free"),
               "(", name, ");");
  }

  /// Whether what a library call returns is a block for `free`.
  [[nodiscard]] static bool freed(const clang::CallExpr &call) {
    const std::optional<llvm::StringRef> own = familyOf(&call);
    return own && own->empty();
  }

  /// Amendment 54: a block goes back to what it is from: a mapping to
  /// `munmap`, and a block of `malloc` to `free`, `realloc` and the like.
  void checkFamily(const Flow &flow, const Value &value,
                   const clang::CallExpr &call, const clang::Expr *given) {
    const clang::Stmt *made = value.call;
    if (value.kind == Value::Kind::Load && value.place.named) {
      const OwnerState state = stateOf(flow, value.place.place);
      if (state.mixed)
        return;
      made = state.since;
    }
    const std::optional<llvm::StringRef> own = familyOf(made);
    const core::LibraryMatch row = rowOf(call);
    if (!own || row.entry == nullptr)
      return;
    const bool alone = llvm::any_of(core::LibrarySpec::shipped().entries(),
                                    [&](const core::LibraryEntry &each) {
                                      return each.releasedBy == row.entry->name;
                                    });
    if (own->empty() ? !alone : *own == row.entry->name)
      return;
    error(given->getExprLoc(), rule::OwnerSource,
          cat("'", text(given), "' is from '",
              calleeName(*llvm::cast<clang::CallExpr>(made)), "', and '",
              calleeName(call), "' does not release it"),
          locationOf(made),
          own->empty() ? std::string("release it with 'free'")
                       : cat("release it with '", own->str(),
                             "', with the size it was made with"));
  }

  /// The local whose text is nowhere in the function: `result`.
  [[nodiscard]] std::string unusedName(const std::string &wanted) const {
    std::set<std::string> taken;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(each))
        taken.insert(reference->getDecl()->getNameAsString());
      if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(each))
        for (const clang::Decl *one : declared->decls())
          if (const auto *local = llvm::dyn_cast<clang::NamedDecl>(one))
            taken.insert(local->getNameAsString());
    });
    for (const clang::ParmVarDecl *parameter : function.parameters())
      taken.insert(parameter->getNameAsString());
    std::string name = wanted;
    for (unsigned n = 2; taken.contains(name); ++n)
      name = wanted + std::to_string(n);
    return name;
  }

  /// The text before `where` on its line; whether it is only space.
  [[nodiscard]] std::string indentation(clang::SourceLocation where,
                                        bool &first) const {
    const unsigned column = sources.getSpellingColumnNumber(where);
    const llvm::StringRef line = clang::Lexer::getSourceText(
        clang::CharSourceRange::getCharRange(
            where.getLocWithOffset(1 - static_cast<int>(column)), where),
        sources, ast.getLangOpts());
    first = line.trim().empty();
    return line.str();
  }

  /// Writes `text`, after `before` if that is any, in front of `statement`,
  /// with braces where the two would not be among others.
  [[nodiscard]] bool insertBefore(Want &wanted, const clang::Stmt &statement,
                                  const std::string &before,
                                  const std::string &text) const {
    const clang::Stmt *parent = parents.getParent(&statement);
    while (llvm::isa_and_nonnull<clang::SwitchCase, clang::LabelStmt>(parent))
      parent = parents.getParent(parent);
    const clang::SourceLocation begin = statement.getBeginLoc();
    // (A declaration does not follow a label, nor stand twice in a `switch`.)
    if (llvm::isa_and_nonnull<clang::CompoundStmt>(parent) &&
        (before.empty() ||
         (!llvm::isa_and_nonnull<clang::SwitchStmt, clang::SwitchCase,
                                 clang::LabelStmt>(parents.getParent(parent)) &&
          parent == parents.getParent(&statement)))) {
      bool first = false;
      const std::string indent = indentation(begin, first);
      wanted.insertions.emplace(wanted.insertions.begin(), begin,
                                first && before.empty()
                                    ? cat(text, "\n", indent)
                                    : cat(before, text, " "));
      return true;
    }
    const std::optional<clang::Token> semicolon = clang::Lexer::findNextToken(
        sources.getExpansionRange(statement.getEndLoc()).getEnd(), sources,
        ast.getLangOpts());
    if (!semicolon || semicolon->isNot(clang::tok::semi))
      return false;
    wanted.insertions.emplace(wanted.insertions.begin(), begin,
                              cat("{ ", before, text, " "));
    wanted.insertions.emplace_back(semicolon->getLocation().getLocWithOffset(1),
                                   " }");
    return true;
  }

  /// RFC 0061 amendment 4: `free(e)` in a function that only this file calls,
  /// each time with an `e` whose `e->next`, which `field` is, is null: it was
  /// moved out, and a test says so.
  [[nodiscard]] std::optional<Want> stopWant(const Place &field,
                                             const clang::Stmt *by) {
    const auto *parameter =
        llvm::dyn_cast_or_null<clang::ParmVarDecl>(field.root);
    const auto *release = llvm::dyn_cast_or_null<clang::Expr>(by);
    if (fixes == nullptr || !emit || parameter == nullptr ||
        release == nullptr || release->getBeginLoc().isMacroID() ||
        release->getEndLoc().isMacroID() || function.isExternallyVisible() ||
        field.path.empty() || field.path.front() != StepDeref ||
        !llvm::isa_and_nonnull<clang::CompoundStmt>(parents.getParent(by)))
      return std::nullopt;
    const std::pair to(function.getCanonicalDecl(),
                       parameter->getFunctionScopeIndex());
    const std::vector<std::uintptr_t> path(std::next(field.path.begin()),
                                           field.path.end());
    bool called = false;
    for (const clang::Decl *each : ast.getTranslationUnitDecl()->decls()) {
      const auto *caller = llvm::dyn_cast<clang::FunctionDecl>(each);
      const auto *global = llvm::dyn_cast<clang::VarDecl>(each);
      const clang::Stmt *in = nullptr;
      if (global != nullptr)
        in = global->getInit();
      else if (caller != nullptr && caller->isThisDeclarationADefinition())
        in = caller->getBody();
      unsigned named = 0;
      unsigned calls = 0;
      if (in != nullptr)
        forEachStatement(in, [&](const clang::Stmt *inner) {
          named += refersTo(inner) ? 1U : 0U;
          const auto *call = llvm::dyn_cast<clang::CallExpr>(inner);
          if (call != nullptr && call->getDirectCallee() != nullptr &&
              call->getDirectCallee()->getCanonicalDecl() == to.first)
            ++calls;
        });
      if (named == 0)
        continue;
      if (named != calls || caller == nullptr)
        return std::nullopt;
      const OwnerSummary &callee = summaryOf(caller);
      const auto found = callee.given.find(to);
      if (!callee.settled || found == callee.given.end() ||
          !found->second.contains(path))
        return std::nullopt;
      called = true;
    }
    if (!called)
      return std::nullopt;
    const std::string stop = cat("if (", text(field), ") abort();");
    Want wanted;
    wanted.kind = Want::Kind::Write;
    wanted.level = "likely";
    wanted.aspect = "slot";
    wanted.fact = stop;
    wanted.because = {parameter, fieldOf(field.path.back())};
    if (!insertBefore(wanted, *release, "", stop))
      return std::nullopt;
    wanted.description =
        cat("write '", stop, "' before it: it is null in every call");
    return wanted;
  }

  /// Summary mode: the owners below argument `i` of `call`, which takes it
  /// as an owner, that are null here.
  void noteGiven(const Flow &flow, const clang::CallExpr &call, unsigned i,
                 const Value &value) {
    const auto *parameter =
        llvm::dyn_cast_or_null<clang::ParmVarDecl>(parameterOf(call, i));
    if (summary == nullptr || parameter == nullptr ||
        call.getDirectCallee()->getDefinition() == nullptr ||
        value.kind == Value::Kind::Null ||
        !parameter->getType()->isPointerType())
      return;
    llvm::SmallVector<Place, 8> fields;
    ownerFields(parameter->getType()->getPointeeType(), Place{}, fields);
    std::set<Place> nulls;
    bool fresh = false;
    if (value.kind == Value::Kind::OwnedCall) {
      nullsOf(call.getArg(i), nulls);
      fresh = freshResult(call.getArg(i));
    }
    std::set<std::vector<std::uintptr_t>> empty;
    for (const Place &field : fields) {
      bool null = fresh || nulls.contains(field);
      if (value.kind == Value::Kind::Load && value.place.owner &&
          value.place.named) {
        Place at = value.place.place.with(StepDeref);
        at.path.append(field.path.begin(), field.path.end());
        null = stateOf(flow, at).bits == StateNull;
      }
      if (null)
        empty.emplace(field.path.begin(), field.path.end());
    }
    const auto [found, first] = summary->given.try_emplace(
        std::pair(call.getDirectCallee()->getCanonicalDecl(), i), empty);
    if (!first)
      std::erase_if(found->second,
                    [&](const auto &path) { return !empty.contains(path); });
  }

  /// Whether `statement` names this function.
  [[nodiscard]] bool refersTo(const clang::Stmt *statement) const {
    const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(statement);
    return reference != nullptr && reference->getDecl()->getCanonicalDecl() ==
                                       function.getCanonicalDecl();
  }

  /// The declarations that make what `place` holds the function's to release:
  /// its variable, its member, and the owners and the results that are given to
  /// it. A release of it that the fixer wrote goes with any of them (RFC 0061
  /// amendments 33 and 34).
  [[nodiscard]] std::vector<const clang::Decl *>
  givers(const Place &place) const {
    std::vector<const clang::Decl *> found = {place.root};
    const auto add = [&](const clang::Decl *each) {
      if (each != nullptr && !llvm::is_contained(found, each))
        found.push_back(each);
    };
    if (!place.path.empty() && place.path.back() != StepDeref &&
        place.path.back() != StepIndex)
      add(fieldOf(place.path.back()));
    const auto given = [&](const auto &self, const clang::Expr *value) -> void {
      if (value == nullptr)
        return;
      value = value->IgnoreParenCasts();
      if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(value)) {
        for (const clang::Expr *each : list->inits())
          self(self, each);
        return;
      }
      if (const clang::VarDecl *from = variableOf(value);
          from != nullptr && isOwnerType(from->getType()))
        add(from);
      // (`struct edit *made = record(e);`, where the result is an owner.)
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(value);
          call != nullptr && returnsOwner(*call))
        add(call->getDirectCallee());
    };
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(each)) {
        for (const clang::Decl *one : declared->decls())
          if (one == place.root)
            given(given, place.root->getInit());
        return;
      }
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
      if (assign == nullptr || assign->getOpcode() != clang::BO_Assign)
        return;
      const clang::Expr *to = assign->getLHS()->IgnoreParenCasts();
      while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(to))
        to = member->getBase()->IgnoreParenCasts();
      if (variableOf(to) == place.root)
        given(given, assign->getRHS());
    });
    return found;
  }

  /// RFC 0061 amendment 10: `if (v->type == OBJECT) v->keys[n] = key;` gives
  /// the local `place` up in one of two cases: the other releases it.
  [[nodiscard]] std::optional<Want> releaseElse(OwnerState state,
                                                const Place &place) {
    const clang::Stmt *moved =
        state.cause == nullptr ? nullptr : wholeStatement(state.cause);
    if (moved == nullptr || !place.path.empty() ||
        !place.root->hasLocalStorage())
      return std::nullopt;
    const clang::Stmt *arm = moved;
    if (const auto *list =
            llvm::dyn_cast_or_null<clang::CompoundStmt>(parents.getParent(arm)))
      arm = list;
    const auto *branch =
        llvm::dyn_cast_or_null<clang::IfStmt>(parents.getParent(arm));
    if (branch == nullptr || branch->getThen() != arm ||
        branch->getElse() != nullptr || branch->getBeginLoc().isMacroID() ||
        branch->getEndLoc().isMacroID() ||
        !llvm::isa_and_nonnull<clang::CompoundStmt>(parents.getParent(branch)))
      return std::nullopt;
    // Nothing after it needs the block.
    bool read = false;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(each);
      read =
          read || (reference != nullptr && reference->getDecl() == place.root &&
                   sources.isBeforeInTranslationUnit(branch->getEndLoc(),
                                                     reference->getLocation()));
    });
    state.bits &= ~StateMoved;
    const std::string release = releaseOf(state, place);
    if (read || release.empty())
      return std::nullopt;
    clang::SourceLocation end = clang::Lexer::getLocForEndOfToken(
        branch->getEndLoc(), 0, sources, ast.getLangOpts());
    const bool braces = llvm::isa<clang::CompoundStmt>(arm);
    if (!braces) {
      const std::optional<clang::Token> semicolon = clang::Lexer::findNextToken(
          branch->getEndLoc(), sources, ast.getLangOpts());
      if (!semicolon || semicolon->isNot(clang::tok::semi))
        return std::nullopt;
      end = semicolon->getLocation().getLocWithOffset(1);
    }
    // (On lines of its own if what is given up is.)
    bool lines = false;
    std::ignore = indentation(moved->getBeginLoc(), lines);
    bool first = false;
    const std::string indent = indentation(branch->getBeginLoc(), first);
    Want wanted;
    wanted.kind = Want::Kind::Write;
    wanted.level = releaseLevel(wanted, *place.root);
    wanted.aspect = "slot";
    wanted.fact = cat("released ", text(place));
    wanted.because = givers(place);
    std::string added = " else ";
    if (lines && first)
      added = braces
                  ? cat(" else {\n", indent, "  ", release, "\n", indent, "}")
                  : cat("\n", indent, "else\n", indent, "  ", release);
    else
      added += braces ? cat("{ ", release, " }") : release;
    wanted.insertions.emplace_back(end, added);
    wanted.description = cat("write 'else ", release, "' after the 'if'");
    return wanted;
  }

  /// RFC 0061 amendment 3: the owner `place` is released where the function
  /// returns
  /// (`at` a `return`), or where its block of statements ends.
  [[nodiscard]] std::optional<Want> releaseWant(const OwnerState &state,
                                                const Place &place,
                                                const clang::Stmt *at) {
    const auto *ret = llvm::dyn_cast_or_null<clang::ReturnStmt>(at);
    const auto *block = llvm::dyn_cast_or_null<clang::CompoundStmt>(at);
    if (fixes == nullptr || !emit || state.copied != nullptr ||
        (ret == nullptr && block == nullptr) || at->getBeginLoc().isMacroID() ||
        (block != nullptr && at->getEndLoc().isMacroID()) ||
        countedDown(state, *place.root))
      return std::nullopt;
    if ((state.bits & (StateMoved | StatePending)) == StateMoved)
      return releaseElse(state, place);
    const std::string release = releaseOf(state, place);
    if (release.empty())
      return std::nullopt;
    Want wanted;
    wanted.kind = Want::Kind::Write;
    wanted.level = releaseLevel(wanted, *place.root);
    wanted.aspect = "slot";
    wanted.fact = cat("released ", text(place));
    wanted.because = givers(place);
    if (block != nullptr) {
      bool first = false;
      const clang::SourceLocation end = block->getRBracLoc();
      const std::string indent = indentation(end, first);
      wanted.insertions.emplace_back(
          end, first ? cat("  ", release, "\n", indent) : cat(release, " "));
      wanted.description = cat("write '", release, "' at the end");
      return wanted;
    }
    // What is returned must not need the block: a value that does goes to a
    // local first.
    const clang::Expr *value = ret->getRetValue();
    std::string before;
    if (value != nullptr) {
      bool reads = value->HasSideEffects(ast);
      forEachStatement(value, [&](const clang::Stmt *each) {
        const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(each);
        const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(each);
        const auto *member = llvm::dyn_cast<clang::MemberExpr>(each);
        reads = reads || llvm::isa<clang::ArraySubscriptExpr>(each) ||
                (unary != nullptr && unary->getOpcode() == clang::UO_Deref) ||
                (member != nullptr && member->isArrow()) ||
                (reference != nullptr && reference->getDecl() == place.root);
      });
      const clang::QualType type = function.getReturnType();
      const Value given = classify(value);
      if (type->isPointerType()) {
        if (given.kind != Value::Kind::Null &&
            (reads || given.kind != Value::Kind::Load || !given.place.owner ||
             given.place.place.root == place.root))
          return std::nullopt;
      } else if (!type->isArithmeticType() && !type->isEnumeralType()) {
        return std::nullopt;
      } else if (reads) {
        const clang::SourceLocation from = value->getBeginLoc();
        if (from.isMacroID() || value->getEndLoc().isMacroID())
          return std::nullopt;
        const std::string result = unusedName("result");
        before = cat(
            type.getUnqualifiedType().getAsString(ast.getPrintingPolicy()), " ",
            result, " = ",
            clang::Lexer::getSourceText(
                clang::CharSourceRange::getTokenRange(from, value->getEndLoc()),
                sources, ast.getLangOpts()),
            "; ");
        wanted.removal =
            clang::CharSourceRange::getTokenRange(from, value->getEndLoc());
        wanted.insertions.emplace_back(from, result);
      }
    }
    if (!insertBefore(wanted, *ret, before, release))
      return std::nullopt;
    wanted.description = cat("write '", release, "' before the 'return'");
    return wanted;
  }

  /// Whether what the owner `place` points to, of type `pointee`, may own
  /// one of the structs that the place is in: it is a link, or leads back.
  [[nodiscard]] bool linksInto(const Place &place,
                               clang::QualType pointee) const {
    return std::ranges::any_of(place.path, [&](std::uintptr_t step) {
      if (step == StepDeref || step == StepIndex)
        return false;
      const clang::RecordDecl *in = fieldOf(step)->getParent();
      return pointee->getAsRecordDecl() == in || leadsTo(pointee, in);
    });
  }
  /// The `if` whose condition, or the `return` whose value, `at` is part of,
  /// if it is among others; null for anything else.
  [[nodiscard]] const clang::Stmt *conditionOf(const clang::Stmt *at) const {
    if (at == nullptr)
      return nullptr;
    const clang::Stmt *parent = parents.getParent(at);
    while (llvm::isa_and_nonnull<clang::Expr>(parent)) {
      at = parent;
      parent = parents.getParent(at);
    }
    const auto *branch = llvm::dyn_cast_or_null<clang::IfStmt>(parent);
    const bool part = (branch != nullptr && branch->getCond() == at) ||
                      llvm::isa_and_nonnull<clang::ReturnStmt>(parent);
    return part && llvm::isa_and_nonnull<clang::CompoundStmt>(
                       parents.getParent(parent))
               ? parent
               : nullptr;
  }

  /// The same where `at`, which says the local once, overwrites the owner.
  [[nodiscard]] std::optional<Want> releaseBefore(const OwnerState &state,
                                                  const Place &place,
                                                  const clang::Expr *at) {
    const clang::Stmt *statement = at == nullptr ? nullptr : wholeStatement(at);
    // (Of a parameter's struct, or one that a local points to, a member that
    // is no link: `r->name`.)
    const auto *named =
        at == nullptr ? nullptr
                      : llvm::dyn_cast<clang::MemberExpr>(at->IgnoreParens());
    // RFC 0061 amendment 30: `set_name(r, s)`, which puts a block there with
    // no look at what `r->name` holds.
    const auto *call = at == nullptr || named != nullptr || place.path.empty()
                           ? nullptr
                           : llvm::dyn_cast_or_null<clang::CallExpr>(
                                 parents.getParentIgnoreParenCasts(at));
    const bool given =
        call != nullptr && llvm::is_contained(call->arguments(), at);
    clang::QualType pointee;
    if (named != nullptr)
      pointee = at->getType()->getPointeeType();
    else if (given && !declaredType(place).isNull())
      pointee = declaredType(place)->getPointeeType();
    const bool member =
        (named != nullptr || given) && !place.path.empty() &&
        place.path.front() == StepDeref && !pointee.isNull() &&
        !pointee->isVoidType() &&
        (!pointee->isRecordType() || !linksInto(place, pointee));
    // RFC 0061 amendment 28: `if (!(r->name = next_name(p))) return -1;`: it
    // is released before the test, and null if the assignment is not reached.
    const bool inside = member && statement == nullptr;
    if (inside)
      statement = conditionOf(at);
    if (fixes == nullptr || !emit || statement == nullptr ||
        state.copied != nullptr || statement->getBeginLoc().isMacroID() ||
        // (`return NULL;` ends in one.)
        (!inside && statement->getEndLoc().isMacroID()) ||
        !place.root->hasLocalStorage() ||
        (llvm::isa<clang::ParmVarDecl>(place.root) && !member) ||
        (!member && countedDown(state, *place.root)))
      return std::nullopt;
    // (`best = t;`, where `t` points to a block of something else: the local
    // may own none at all. Where `t` is an owner that `weavec fix` declared,
    // the release stays only as long as that does.)
    const clang::VarDecl *from = nullptr;
    const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(
        inside && !given ? parents.getParentIgnoreParens(at) : statement);
    if (inside && !given && (assign == nullptr || assign->getLHS() != at))
      return std::nullopt;
    if (!given && assign != nullptr &&
        assign->getOpcode() == clang::BO_Assign &&
        assign->getRHS()->getType()->isPointerType()) {
      const Value stored = classify(assign->getRHS());
      if (stored.kind != Value::Kind::Null &&
          stored.kind != Value::Kind::OwnedCall &&
          (stored.kind != Value::Kind::Load || !stored.place.owner))
        return std::nullopt;
      if (stored.kind == Value::Kind::Load)
        from = stored.place.place.root;
    }
    unsigned uses = 0;
    const clang::Stmt *evaluated = statement;
    if (inside)
      if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(statement))
        evaluated = branch->getCond();
    forEachStatement(evaluated, [&](const clang::Stmt *each) {
      const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(each);
      uses += reference != nullptr && reference->getDecl() == place.root;
    });
    std::string release =
        member ? releaseOfMember(state, place) : releaseOf(state, place);
    if (uses != 1 || release.empty())
      return std::nullopt;
    if (inside || given)
      release += cat(" ", text(place), " = NULL;");
    Want wanted;
    wanted.kind = Want::Kind::Write;
    // (A local that borrows from it may be read afterwards.)
    const bool borrowed =
        here != nullptr && llvm::any_of(here->borrows, [&](const auto &each) {
          return !each.second.ended &&
                 llvm::any_of(each.second.anchors, [&](const Anchor &anchor) {
                   return anchor.place.root == place.root;
                 });
        });
    // (A struct that the function reads was initialized before the call.)
    if (borrowed) {
      wanted.level = "choice";
    } else if (member && (!given || state.since == nullptr) &&
               !readBefore(*place.root, *statement)) {
      // (Or every object of its type that the program makes was.)
      wanted.level = "choice";
      const clang::RecordDecl *record =
          place.root->getType()->getPointeeType()->getAsRecordDecl();
      if (record != nullptr)
        wanted.rests.push_back(fixes->factOf("zeroed", namedAs(*record)));
    } else {
      wanted.level = member ? "likely" : releaseLevel(wanted, *place.root);
    }
    wanted.aspect = "slot";
    wanted.fact = cat("released ", text(place));
    wanted.because = givers(place);
    const clang::Decl *of = nullptr;
    if (given)
      of = fieldOf(place.path.back());
    else if (member)
      of = declarationOf(at);
    if (of != nullptr && !llvm::is_contained(wanted.because, of))
      wanted.because.push_back(of);
    if (from != nullptr && from->hasLocalStorage())
      wanted.because.push_back(from);
    if (!insertBefore(wanted, *statement, "", release))
      return std::nullopt;
    wanted.description = cat("write '", release, "' before this");
    if (member && wanted.level == "choice")
      wanted.description += ", if what the struct held was initialized";
    return wanted;
  }

  /// `free(r->name);`, for a member of a parameter's struct that owns no block
  /// with owners; empty if the file has a function of its own for that.
  [[nodiscard]] std::string releaseOfMember(const OwnerState &state,
                                            const Place &place) {
    const clang::QualType type = declaredType(place);
    if ((state.bits & (StateMoved | StatePending)) != 0 || type.isNull() ||
        !type->isPointerType() || isOwnerType(type->getPointeeType()) ||
        llvm::is_contained(place.path, StepIndex))
      return "";
    bool others = false;
    const clang::FunctionDecl *own = releaserOf(
        type->getPointeeType(),
        [&](const clang::FunctionDecl &each) {
          return isOwnerType(each.getParamDecl(0)->getType());
        },
        others);
    // (One that another file defines releases all that the block owns: that
    // file is checked for it.)
    if (own != nullptr && (own->getDefinition() == nullptr || walks(*own) ||
                           !linked(type->getPointeeType())))
      return cat(own->getName(), "(", text(place), ");");
    if (type->getPointeeType()->isRecordType() &&
        (type->getPointeeType()->isIncompleteType() ||
         holdsOwners(type->getPointeeType()) || linked(type->getPointeeType())))
      return "";
    const std::string release = freeing(place, text(place), state);
    // (`munmap(p, ...);` needs a size.)
    return own != nullptr || others || llvm::StringRef(release).contains("...")
               ? std::string()
               : release;
  }

  /// Whether the function reads a member of the struct `parameter` points to
  /// before `statement`.
  [[nodiscard]] bool readBefore(const clang::VarDecl &parameter,
                                const clang::Stmt &statement) const {
    bool found = false;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      const auto *load = llvm::dyn_cast<clang::ImplicitCastExpr>(each);
      if (load == nullptr || load->getCastKind() != clang::CK_LValueToRValue)
        return;
      const auto *read =
          llvm::dyn_cast<clang::MemberExpr>(load->getSubExpr()->IgnoreParens());
      found = found || (read != nullptr && reads(read->getBase(), parameter) &&
                        sources.isBeforeInTranslationUnit(
                            read->getBeginLoc(), statement.getBeginLoc()));
    });
    return found;
  }

  /// `if (--s->references == 0) free(s);`: whether the function releases the
  /// block it was given on another path, so that this one may leave it to
  /// others; or whether it took the block from a place, where they may still
  /// find it.
  [[nodiscard]] bool countedDown(const OwnerState &state,
                                 const clang::VarDecl &variable) {
    if (!llvm::isa<clang::ParmVarDecl>(variable))
      return state.from.has_value();
    bool released = false;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
      if (call == nullptr)
        return;
      for (unsigned i = 0; i < call->getNumArgs(); ++i) {
        if (variableOf(call->getArg(i)->IgnoreParenCasts()) != &variable)
          continue;
        const Effect effect = effectOf(*call, i);
        const OwnerSummary &callee = summaryOf(*call);
        const auto ends = callee.releases.find(i);
        released = released || effect == Effect::Release ||
                   (effect == Effect::Consume &&
                    (ends == callee.releases.end() || ends->second));
      }
    });
    return released;
  }

  /// Whether something may keep the block `variable` points to, so that it is
  /// needed after the function returns: a call that it is given to, by what
  /// the callee says or does, or a place that it is stored in. (Not every
  /// callee says what it keeps while there are fixes to write.)
  /// `rests`, if given, takes the facts by which functions that other files
  /// define keep nothing (RFC 0061 amendment 22); each is taken to, without.
  [[nodiscard]] bool keptBy(const clang::VarDecl &variable,
                            std::vector<std::string> *rests = nullptr) const {
    const llvm::SaveAndRestore<std::vector<std::string> *> asking(asked, rests);
    llvm::SmallPtrSet<const clang::VarDecl *, 8> seen;
    return keptIn(*function.getBody(), parents, variable, seen);
  }
  /// How sure a release of what `variable` owns, `wanted`, is: likely, if
  /// nothing may keep the block; a choice, which other files may settle.
  [[nodiscard]] llvm::StringRef
  releaseLevel(Want &wanted, const clang::VarDecl &variable) const {
    std::vector<std::string> rests;
    if (keptBy(variable, &rests))
      return "choice";
    std::ranges::sort(rests);
    rests.erase(std::ranges::unique(rests).begin(), rests.end());
    wanted.rests = std::move(rests);
    return wanted.rests.empty() ? "likely" : "choice";
  }
  [[nodiscard]] bool
  keptIn(const clang::Stmt &body, const clang::ParentMap &above,
         const clang::VarDecl &variable,
         llvm::SmallPtrSetImpl<const clang::VarDecl *> &seen) const {
    // (Far enough: a chain of calls that long is not followed.)
    if (!seen.insert(&variable).second)
      return false;
    if (seen.size() > 32)
      return true;
    bool kept = false;
    forEachStatement(&body, [&](const clang::Stmt *each) {
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(each);
      if (named != nullptr && named->getDecl() == &variable)
        kept = kept || keepsValue(body, above, *named, variable, seen);
    });
    return kept;
  }
  /// The type of the member or the element that `value` initializes in `list`.
  [[nodiscard]] static clang::QualType
  memberGiven(const clang::InitListExpr &list, const clang::Expr *value) {
    const clang::InitListExpr &all =
        list.getSemanticForm() != nullptr ? *list.getSemanticForm() : list;
    const auto *record = all.getType()->getAsRecordDecl();
    if (record == nullptr)
      return value->getType();
    if (const clang::FieldDecl *only = all.getInitializedFieldInUnion())
      return only->getType();
    unsigned i = 0;
    for (const clang::FieldDecl *field : record->fields()) {
      if (field->isUnnamedBitField())
        continue;
      if (i < all.getNumInits() &&
          all.getInit(i)->IgnoreParenImpCasts() == value->IgnoreParenImpCasts())
        return field->getType();
      ++i;
    }
    return value->getType();
  }
  /// Whether what `value`, a use of `variable`, goes to may keep it.
  [[nodiscard]] bool
  keepsValue(const clang::Stmt &body, const clang::ParentMap &above,
             const clang::Expr &value, const clang::VarDecl &variable,
             llvm::SmallPtrSetImpl<const clang::VarDecl *> &seen) const {
    const clang::Expr *at = &value;
    // (`(struct entry){copy, size}`: the struct goes where it would.)
    bool held = variable.getType()->isRecordType();
    const clang::Expr *given = at;
    while (const clang::Stmt *parent = above.getParent(at)) {
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(parent)) {
        for (unsigned i = 0; i < call->getNumArgs(); ++i)
          if (call->getArg(i) == at)
            return keepsArgument(*call, i, seen);
        return false;
      }
      if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(parent)) {
        for (const clang::Decl *each : declared->decls())
          if (const auto *local = llvm::dyn_cast<clang::VarDecl>(each);
              local != nullptr && local->getInit() == at)
            return !local->hasLocalStorage() ||
                   keptIn(body, above, *local, seen);
        return true;
      }
      const auto *expression = llvm::dyn_cast<clang::Expr>(parent);
      if (expression == nullptr)
        return false;
      if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(parent)) {
        if (binary->isComparisonOp() || binary->isLogicalOp())
          return false;
        if (binary->getOpcode() == clang::BO_Assign) {
          // (An owner takes it: where it does not, the block is still here.)
          if (binary->getLHS() == at ||
              isOwnerType(binary->getLHS()->getType()))
            return false;
          const clang::VarDecl *local = variableOf(binary->getLHS());
          return local == nullptr || !local->hasLocalStorage() ||
                 keptIn(body, above, *local, seen);
        }
      }
      if (const auto *named =
              llvm::dyn_cast<clang::DesignatedInitExpr>(parent)) {
        given = named->getInit();
        at = named;
        continue;
      }
      if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(parent);
          list != nullptr && !list->getType()->isScalarType()) {
        if (isOwnerType(memberGiven(*list, given)))
          return false;
        held = true;
        given = list;
        at = list;
        continue;
      }
      if (held && expression->getType()->isRecordType()) {
        at = expression;
        continue;
      }
      // What is read through it is not it.
      if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(parent);
          cast != nullptr && cast->getCastKind() == clang::CK_LValueToRValue &&
          at != &value && variableOf(at) != &variable)
        return false;
      if (!expression->getType()->isPointerType() && !expression->isLValue())
        return false;
      at = expression;
    }
    return false;
  }
  [[nodiscard]] bool
  keepsArgument(const clang::CallExpr &call, unsigned i,
                llvm::SmallPtrSetImpl<const clang::VarDecl *> &seen) const {
    const clang::QualType type = parameterType(call, i);
    if (!type.isNull() && type->isPointerType() &&
        hasAnnotation(annotationsOf(type, ast), EscapesAnnotation))
      return true;
    if (const core::LibraryMatch row = rowOf(call); row.entry != nullptr) {
      const int parameter = row.rowArgument(i);
      return parameter >= 0 &&
             static_cast<std::size_t>(parameter) < row.entry->params.size() &&
             row.entry->params[static_cast<std::size_t>(parameter)].kept;
    }
    const clang::FunctionDecl *callee = call.getDirectCallee();
    const clang::FunctionDecl *definition =
        callee == nullptr ? nullptr : callee->getDefinition();
    // (Its declaration says what it keeps, once the file that defines it has
    // no error of the rules that ask for that.)
    if (asked != nullptr && fixes != nullptr && callee != nullptr &&
        definition == nullptr && i < callee->getNumParams() &&
        !callee->hasAttr<clang::BuiltinAttr>()) {
      if (!isOwnerType(callee->getParamDecl(i)->getType()))
        asked->push_back(fixes->factOf("checked", *callee));
      return false;
    }
    if (definition == nullptr || definition->getBody() == nullptr ||
        i >= definition->getNumParams())
      return true;
    // (One that owns it took it away.)
    const clang::ParmVarDecl *parameter = definition->getParamDecl(i);
    if (isOwnerType(parameter->getType()))
      return false;
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    const clang::ParentMap above(
        const_cast<clang::Stmt *>(definition->getBody()));
    return keptIn(*definition->getBody(), above, *parameter, seen);
  }

  /// RFC 0061 amendment 24: `buffer_free(&w->out);` or `free(w->name);` before
  /// `by`, which releases the struct that `w`, a local or an owner, points to:
  /// what no one was given goes with it.
  [[nodiscard]] std::optional<Want> releaseInside(const OwnerState &state,
                                                  const Place &field,
                                                  const clang::Stmt *by) {
    if (fixes == nullptr || !emit || by == nullptr || state.copied != nullptr ||
        state.since == nullptr || field.path.size() < 2 ||
        field.path.front() != StepDeref ||
        llvm::any_of(llvm::drop_begin(field.path),
                     [](std::uintptr_t step) {
                       return step == StepDeref || step == StepIndex;
                     }) ||
        (state.bits & (StateMoved | StatePending)) != 0 ||
        by->getBeginLoc().isMacroID() || by->getEndLoc().isMacroID())
      return std::nullopt;
    const clang::Stmt *statement = wholeStatement(by);
    if (statement == nullptr || !llvm::isa<clang::Expr>(statement))
      return std::nullopt;
    std::string release;
    // (The function of the struct that the owner is a member of.)
    if (Place whole = field; field.path.size() > 2) {
      whole.path.pop_back();
      const clang::QualType type = declaredType(whole);
      bool others = false;
      const clang::FunctionDecl *drops =
          type->isRecordType()
              ? releaserOf(
                    type,
                    [&](const clang::FunctionDecl &each) {
                      return isDrops(each.getParamDecl(0)->getType());
                    },
                    others)
              : nullptr;
      if (drops != nullptr)
        release = cat(drops->getName(), "(&", text(whole), ");");
      else if (others)
        return std::nullopt;
    }
    if (release.empty())
      release = releaseOfMember(state, field);
    if (release.empty())
      return std::nullopt;
    Want wanted;
    wanted.kind = Want::Kind::Write;
    wanted.level = "likely";
    wanted.aspect = "slot";
    wanted.fact = cat("released ", text(field));
    // (The release of the struct is the fixer's, too, perhaps.)
    wanted.because = givers(field);
    if (!insertBefore(wanted, *statement, "", release))
      return std::nullopt;
    wanted.description = cat("write '", release, "' before this");
    return wanted;
  }

  /// `leakWant`, or else a test before `by`, which releases the struct.
  [[nodiscard]] Want stoppedWant(const OwnerState &state, const Place &field,
                                 const clang::Stmt *by) {
    Want wanted = leakWant(state, field);
    if (wanted.kind == Want::Kind::Drops && wanted.declaration == nullptr) {
      std::optional<Want> stop = emptyStop(state, field, by);
      if (!stop)
        stop = stopWant(field, by);
      if (!stop)
        stop = releaseInside(state, field, by);
      if (stop)
        wanted.otherwise = std::make_shared<const Want>(*std::move(stop));
    }
    return wanted;
  }

  /// `leakWant`, or else a release at `at`.
  [[nodiscard]] Want lostWant(const OwnerState &state, const Place &place,
                              const clang::Stmt *at) {
    Want wanted = leakWant(state, place);
    if (wanted.kind == Want::Kind::Drops && wanted.declaration == nullptr) {
      std::optional<Want> written = emptyStop(state, place, at);
      if (!written)
        written = releaseWant(state, place, at);
      if (written)
        wanted.otherwise = std::make_shared<const Want>(*std::move(written));
    }
    return wanted;
  }

  /// A parameter that `WEAVEC_DROPS` could be written on: a pointer to a
  /// struct with owners, itself not one.
  [[nodiscard]] bool droppable(clang::QualType type) const {
    return type->isPointerType() && !isOwnerType(type) && !isDrops(type) &&
           !type->getPointeeType().isConstQualified() &&
           type->getPointeeType()->isRecordType() &&
           holdsOwners(type->getPointeeType());
  }

  /// Whether `definition` assigns its parameter to an owner.
  [[nodiscard]] bool storesInOwner(const clang::FunctionDecl &definition,
                                   const clang::ParmVarDecl &parameter) const {
    bool stores = false;
    forEachStatement(definition.getBody(), [&](const clang::Stmt *each) {
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
      stores = stores ||
               (assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
                isOwnerType(assign->getLHS()->getType()) &&
                variableOf(assign->getRHS()->IgnoreParenCasts()) == &parameter);
    });
    return stores;
  }

  /// An owner returned where the result is not one.
  [[nodiscard]] Want returnWant(const OwnerState &state, const Place &place) {
    if (Want stored = leakWant(state, place); stored.kind == Want::Kind::Owned)
      return stored;
    // (`put_first(list, e); return e;`: that function gives it to an owner.)
    const clang::Decl *taker = nullptr;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
      const clang::FunctionDecl *definition =
          call == nullptr ? nullptr : definitionOf(*call);
      for (unsigned i = 0; definition != nullptr && i < call->getNumArgs() &&
                           i < definition->getNumParams();
           ++i)
        if (const clang::ParmVarDecl *parameter = definition->getParamDecl(i);
            variableOf(call->getArg(i)->IgnoreParenCasts()) == place.root &&
            !isOwnerType(parameter->getType()) &&
            storesInOwner(*definition, *parameter))
          taker = parameter;
    });
    if (taker != nullptr)
      return {.kind = Want::Kind::Owned, .declaration = taker, .subjects = {}};
    return {
        .kind = Want::Kind::Owned, .declaration = &function, .subjects = {}};
  }

  /// The member or the variable `target` is, or is an element of.
  [[nodiscard]] static const clang::Decl *
  declarationOf(const clang::Expr *target) {
    while (true) {
      target = target->IgnoreParenImpCasts();
      if (const auto *subscript =
              llvm::dyn_cast<clang::ArraySubscriptExpr>(target))
        target = subscript->getBase();
      else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(target);
               unary != nullptr && unary->getOpcode() == clang::UO_Deref)
        target = unary->getSubExpr();
      else
        break;
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(target))
      return member->getMemberDecl();
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(target);
    return named == nullptr ? nullptr : named->getDecl();
  }

  [[nodiscard]] static const clang::Decl *
  parameterOf(const clang::CallExpr &call, unsigned index) {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    return callee != nullptr && index < callee->getNumParams()
               ? callee->getParamDecl(index)
               : nullptr;
  }

  //===--------------------------------------------------------------------===//
  // Places and values
  //===--------------------------------------------------------------------===//

  [[nodiscard]] static const clang::Expr *
  stripCasts(const clang::Expr *expression) {
    const clang::Expr *e = expression->IgnoreParens();
    while (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e)) {
      const clang::CastKind kind = cast->getCastKind();
      if (kind == clang::CK_LValueToRValue ||
          kind == clang::CK_ArrayToPointerDecay)
        break;
      e = cast->getSubExpr()->IgnoreParens();
    }
    return e;
  }

  [[nodiscard]] Located placeOf(const clang::Expr *lvalue) const {
    const clang::Expr *e = lvalue->IgnoreParens();
    if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e);
        cast != nullptr && cast->getCastKind() == clang::CK_NoOp)
      return placeOf(cast->getSubExpr());
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
      const auto *variable =
          llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
      if (variable == nullptr)
        return {};
      Located located;
      located.known = true;
      located.place.root = variable;
      located.type = typeOf(*variable);
      located.named = variable->hasLocalStorage();
      located.owner = isOwnerVariable(*variable) && !lent(variable);
      return located;
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
      const auto *field =
          llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
      if (field == nullptr)
        return {};
      Located located = member->isArrow() ? pointeeOf(member->getBase())
                                          : placeOf(member->getBase());
      if (!located.known)
        return {};
      located.place.path.push_back(stepOf(field));
      located.type = field->getType();
      located.owner = isOwnerType(field->getType()) &&
                      (!searchKeys.contains(located.place.root) ||
                       llvm::is_contained(located.place.path, StepDeref));
      if (fieldCount(located.place) > MaxFields)
        located.named = false;
      return located;
    }
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
        unary != nullptr && unary->getOpcode() == clang::UO_Deref)
      return pointeeOf(unary->getSubExpr());
    if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
      Located located = pointeeOf(subscript->getBase());
      if (!located.known)
        return {};
      // A decayed array's place is the array; a pointer's, what it points
      // to, whose element type the pointer's type gives.
      clang::QualType element;
      if (const auto *array = ast.getAsArrayType(located.type))
        element = array->getElementType();
      else
        element = located.type;
      located.place.path.push_back(StepIndex);
      located.named = false;
      located.type = element;
      located.owner = isOwnerType(element);
      return located;
    }
    return {};
  }

  /// Amendment 24: whether the owner `variable` gave its block to a place
  /// the function stored it in (`l->head = n;`), which it points into from
  /// then on, as a borrow of it.
  [[nodiscard]] bool lent(const clang::VarDecl *variable) const {
    if (here == nullptr || borrowLocals.contains(variable))
      return false;
    const auto borrow = here->borrows.find(variable);
    if (borrow == here->borrows.end() || borrow->second.gone)
      return false;
    const auto state = here->owners.find(Place{.root = variable});
    return state != here->owners.end() &&
           (state->second.bits & StateMoved) != 0 &&
           (state->second.bits & (StateHolds | StatePending)) == 0;
  }
  /// Whether `variable` is a borrow here.
  [[nodiscard]] bool borrows(const clang::VarDecl *variable) const {
    return borrowLocals.contains(variable) || lent(variable);
  }

  /// Whether `place` is a pointer parameter that is no owner: it points to
  /// what its caller lent until a call takes that out of where it is.
  [[nodiscard]] bool plainParameter(const Place &place) const {
    return place.path.empty() &&
           llvm::isa_and_nonnull<clang::ParmVarDecl>(place.root) &&
           place.root->getType()->isPointerType() &&
           !isOwnerType(place.root->getType()) &&
           !addressed.contains(place.root);
  }

  /// The place the function names that the borrow `holder` points to here.
  [[nodiscard]] std::optional<Located> targetOf(const Located &holder) const {
    if (here == nullptr || !holder.place.path.empty() ||
        !borrows(holder.place.root))
      return std::nullopt;
    const auto found = here->borrows.find(holder.place.root);
    if (found == here->borrows.end() || !found->second.target ||
        found->second.ended)
      return std::nullopt;
    Located target = *found->second.target;
    target.type = holder.type->getPointeeType();
    target.owner = isOwnerType(target.type);
    target.aliased = true;
    target.alias = holder.place.root;
    return target;
  }

  /// The place a pointer expression points to (its pointee's type in
  /// `type`), or, for a decayed array, the array.
  [[nodiscard]] Located pointeeOf(const clang::Expr *pointer) const {
    const clang::Expr *e = stripCasts(pointer);
    if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e)) {
      if (cast->getCastKind() == clang::CK_ArrayToPointerDecay)
        return placeOf(cast->getSubExpr());
      if (cast->getCastKind() != clang::CK_LValueToRValue)
        return {};
      const Located holder = placeOf(cast->getSubExpr());
      if (!holder.known || !holder.type->isPointerType())
        return {};
      if (std::optional<Located> target = targetOf(holder)) {
        if (target->barrier == Barrier::None &&
            target->type.isConstQualified()) {
          target->barrier = Barrier::Const;
          target->barrierAt = e;
        }
        return *target;
      }
      Located located = holder;
      located.place.path.push_back(StepDeref);
      located.type = holder.type->getPointeeType();
      located.owner = isOwnerType(located.type);
      const bool rootVariable = holder.place.path.empty();
      const auto *root = holder.place.root;
      const bool parameter = rootVariable &&
                             llvm::isa<clang::ParmVarDecl>(root) &&
                             !reassigned.contains(root) && !lent(root);
      const bool global = rootVariable && !root->hasLocalStorage();
      const bool borrow = rootVariable && borrows(root);
      located.storageVia = nullptr;
      if (holder.owner) {
        located.storage = Anchor{.place = holder.place, .below = !holder.named};
        if (!holder.named)
          located.storage->place.path.clear();
      } else {
        located.storage.reset();
      }
      if (!holder.named) {
        located.named = false;
      } else if (!holder.owner && !parameter) {
        located.named = false;
        if (borrow) {
          located.through.push_back(root);
          located.storageVia = root;
        }
      }
      // (RFC 0062 §6: `const struct ctx *c`, `c->t->current`: the const is of
      // what `c` points to and owns, not of what it refers to.)
      if (located.barrier == Barrier::Const && !holder.owner && !rootVariable &&
          !located.type.isConstQualified()) {
        located.barrier = Barrier::Reference;
        located.barrierAt = e;
      }
      if (located.barrier == Barrier::None) {
        if (global) {
          located.barrier = Barrier::Global;
          located.barrierAt = e;
        } else if (!holder.owner && !parameter &&
                   !(borrow && (pathLocals.contains(root) || lent(root)))) {
          located.barrier = Barrier::Reference;
          located.barrierAt = e;
        } else if (located.type.isConstQualified()) {
          located.barrier = Barrier::Const;
          located.barrierAt = e;
        }
      }
      return located;
    }
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
        unary != nullptr && unary->getOpcode() == clang::UO_AddrOf)
      return placeOf(unary->getSubExpr());
    // (`*p++`: what the local points into.)
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
        unary != nullptr && unary->isIncrementOp()) {
      const Located holder = placeOf(unary->getSubExpr());
      if (!holder.known || holder.owner || !holder.place.path.empty() ||
          !borrows(holder.place.root))
        return {};
      Located located = holder;
      located.place.path.push_back(StepDeref);
      located.type = holder.type->getPointeeType();
      located.owner = isOwnerType(located.type);
      located.named = false;
      located.through.push_back(holder.place.root);
      located.storageVia = holder.place.root;
      if (!pathLocals.contains(holder.place.root) && !lent(holder.place.root)) {
        located.barrier = Barrier::Reference;
        located.barrierAt = e;
      } else if (located.type.isConstQualified()) {
        located.barrier = Barrier::Const;
        located.barrierAt = e;
      }
      return located;
    }
    // §5: what a call returns through a `lifetimebound` parameter is
    // somewhere below that argument's pointee: reached through it.
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      if (callee == nullptr)
        return {};
      for (unsigned i = 0; i < call->getNumArgs(); ++i) {
        if (!resultBelow(*call, i))
          continue;
        Located located = pointeeOf(call->getArg(i));
        if (!located.known)
          return {};
        located.place.path.push_back(StepIndex);
        located.named = false;
        located.type = call->getType()->isPointerType()
                           ? call->getType()->getPointeeType()
                           : call->getType();
        located.owner = isOwnerType(located.type);
        return located;
      }
      return {};
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e);
        binary != nullptr && binary->isAdditiveOp()) {
      const clang::Expr *base = binary->getLHS()->getType()->isPointerType()
                                    ? binary->getLHS()
                                    : binary->getRHS();
      Located located = pointeeOf(base);
      if (!located.known)
        return {};
      located.place.path.push_back(StepIndex);
      located.named = false;
      return located;
    }
    return {};
  }

  /// The arm `p` of `p ? p : NULL`, or of `p == NULL ? NULL : p`: the whole
  /// is `p`. Null for any other.
  [[nodiscard]] const clang::Expr *
  sameWhenNull(const clang::ConditionalOperator &conditional) const {
    const auto null = [&](const clang::Expr *value) {
      return value->isNullPointerConstant(
                 ast, clang::Expr::NPC_ValueDependentIsNotNull) !=
             clang::Expr::NPCK_NotNull;
    };
    const clang::Expr *arm = conditional.getTrueExpr();
    const clang::Expr *other = conditional.getFalseExpr();
    const clang::Expr *tested = conditional.getCond()->IgnoreParenImpCasts();
    while (const auto *negated = llvm::dyn_cast<clang::UnaryOperator>(tested)) {
      if (negated->getOpcode() != clang::UO_LNot)
        return nullptr;
      std::swap(arm, other);
      tested = negated->getSubExpr()->IgnoreParenImpCasts();
    }
    if (const auto *compared = llvm::dyn_cast<clang::BinaryOperator>(tested)) {
      if (!compared->isEqualityOp())
        return nullptr;
      if (compared->getOpcode() == clang::BO_EQ)
        std::swap(arm, other);
      if (null(compared->getRHS()))
        tested = compared->getLHS()->IgnoreParenImpCasts();
      else if (null(compared->getLHS()))
        tested = compared->getRHS()->IgnoreParenImpCasts();
      else
        return nullptr;
    }
    const clang::VarDecl *local = localOf(tested);
    if (local == nullptr || !null(other))
      return nullptr;
    const clang::Expr *value = throughValue(arm);
    while (const auto *cast = llvm::dyn_cast<clang::CastExpr>(value))
      value = throughValue(cast->getSubExpr());
    return localOf(value) == local ? arm : nullptr;
  }

  /// The expression whose value `expression` has: the last of a comma's or
  /// of a statement expression's, `a` for the `a` of `a ?: b`, and `p` for
  /// `strcpy(p, s)` and for `p ? p : NULL`.
  [[nodiscard]] const clang::Expr *
  throughValue(const clang::Expr *expression) const {
    const clang::Expr *e = expression->IgnoreParens();
    while (true) {
      const clang::Expr *next = nullptr;
      if (const auto *comma = llvm::dyn_cast<clang::BinaryOperator>(e);
          comma != nullptr && comma->getOpcode() == clang::BO_Comma)
        next = comma->getRHS();
      else if (const auto *opaque = llvm::dyn_cast<clang::OpaqueValueExpr>(e))
        next = opaque->getSourceExpr();
      else if (const auto *statement = llvm::dyn_cast<clang::StmtExpr>(e);
               statement != nullptr && !statement->getSubStmt()->body_empty())
        next =
            llvm::dyn_cast<clang::Expr>(statement->getSubStmt()->body_back());
      else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e))
        next = resultArgument(*call);
      else if (const auto *conditional =
                   llvm::dyn_cast<clang::ConditionalOperator>(e))
        next = sameWhenNull(*conditional);
      if (next == nullptr)
        return e;
      e = next->IgnoreParens();
    }
  }

  /// Amendment 44: `&c->base`, with `base` the first member of what the
  /// owner `c` points to, where an owner may be taken: the block itself, as
  /// `(struct shape *)c` is. The owner, or null.
  [[nodiscard]] const clang::Expr *beginsBlock(const clang::Expr *e) const {
    const auto *address = llvm::dyn_cast<clang::UnaryOperator>(e);
    if (address == nullptr || address->getOpcode() != clang::UO_AddrOf ||
        !address->getSubExpr()->getType()->isRecordType())
      return nullptr;
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(
        address->getSubExpr()->IgnoreParens());
    while (member != nullptr) {
      const auto *field =
          llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
      if (field == nullptr || field->getFieldIndex() != 0 ||
          field->getParent()->isUnion())
        return nullptr;
      if (member->isArrow())
        break;
      member =
          llvm::dyn_cast<clang::MemberExpr>(member->getBase()->IgnoreParens());
    }
    if (member == nullptr)
      return nullptr;
    const clang::Expr *owner = member->getBase();
    const Located located = placeOf(stripLoad(owner));
    if (!located.known ||
        !(located.place.path.empty() ? ownerLocals.contains(located.place.root)
                                     : located.owner))
      return nullptr;
    const clang::Stmt *child = e;
    const clang::Stmt *parent = parents.getParent(child);
    while (llvm::isa_and_nonnull<clang::ParenExpr, clang::CastExpr>(parent)) {
      child = parent;
      parent = parents.getParent(child);
    }
    if (llvm::isa_and_nonnull<clang::ReturnStmt, clang::DeclStmt>(parent))
      return owner;
    if (const auto *assign =
            llvm::dyn_cast_or_null<clang::BinaryOperator>(parent))
      return assign->getOpcode() == clang::BO_Assign &&
                     assign->getRHS() == child &&
                     (isOwnerType(assign->getLHS()->getType()) ||
                      variableOf(assign->getLHS()) != nullptr)
                 ? owner
                 : nullptr;
    if (const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(parent))
      for (unsigned i = 0; i < call->getNumArgs(); ++i)
        if (call->getArg(i) == child && effectOf(*call, i) != Effect::Borrow)
          return owner;
    return nullptr;
  }

  [[nodiscard]] Value classify(const clang::Expr *expression) const {
    Value value;
    const clang::Expr *e = throughValue(expression);
    while (true) {
      if (e->isNullPointerConstant(ast,
                                   clang::Expr::NPC_ValueDependentIsNotNull)) {
        value.kind = Value::Kind::Null;
        return value;
      }
      if (const clang::Expr *block = beginsBlock(e)) {
        e = throughValue(block);
        continue;
      }
      const auto *cast = llvm::dyn_cast<clang::CastExpr>(e);
      if (cast == nullptr || cast->getCastKind() == clang::CK_LValueToRValue ||
          cast->getCastKind() == clang::CK_ArrayToPointerDecay)
        break;
      e = throughValue(cast->getSubExpr());
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
      value.call = call;
      value.kind =
          returnsOwner(*call) ? Value::Kind::OwnedCall : Value::Kind::Other;
      return value;
    }
    if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e)) {
      if (llvm::isa<clang::StringLiteral>(cast->getSubExpr()->IgnoreParens())) {
        value.kind = Value::Kind::Literal;
        return value;
      }
      value.place = placeOf(cast->getSubExpr());
      value.kind = cast->getCastKind() == clang::CK_LValueToRValue
                       ? Value::Kind::Load
                       : Value::Kind::Address;
      if (!value.place.known) {
        value.kind = Value::Kind::Other;
      } else if (standing && !(value.place.place == standing->first) &&
                 standing->first.covers(value.place.place)) {
        Place place = standing->second;
        place.path.append(
            value.place.place.path.begin() +
                static_cast<std::ptrdiff_t>(standing->first.path.size()),
            value.place.place.path.end());
        value.place.place = std::move(place);
        value.place.named = true;
        value.place.barrier = Barrier::None;
        value.place.through.clear();
        value.place.storage.reset();
        value.place.storageVia = nullptr;
      }
      return value;
    }
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e)) {
      if (unary->getOpcode() == clang::UO_AddrOf) {
        value.place = placeOf(unary->getSubExpr());
        value.kind =
            value.place.known ? Value::Kind::Address : Value::Kind::Other;
        return value;
      }
      if (unary->isIncrementDecrementOp()) {
        const Value inner = classify(unary->getSubExpr());
        value.kind = Value::Kind::Arithmetic;
        value.place = inner.place;
        value.inner = inner.kind;
        return value;
      }
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e);
        binary != nullptr &&
        (binary->isAdditiveOp() || binary->isCompoundAssignmentOp()) &&
        e->getType()->isPointerType()) {
      const clang::Expr *base = binary->getLHS()->getType()->isPointerType()
                                    ? binary->getLHS()
                                    : binary->getRHS();
      const Value inner = classify(base);
      value.kind = Value::Kind::Arithmetic;
      value.place = inner.place;
      value.inner = inner.kind;
      return value;
    }
    if (llvm::isa<clang::StringLiteral>(e)) {
      value.kind = Value::Kind::Literal;
      return value;
    }
    // `c ? f() : g()` of two owned results, or of one and null: an owned
    // result, whichever call made it.
    if (const auto *conditional =
            llvm::dyn_cast<clang::ConditionalOperator>(e)) {
      const Value a = classify(conditional->getTrueExpr());
      const Value b = classify(conditional->getFalseExpr());
      const auto owned = [](const Value &arm) {
        return arm.kind == Value::Kind::OwnedCall ||
               arm.kind == Value::Kind::Null;
      };
      if (owned(a) && owned(b) &&
          (a.kind == Value::Kind::OwnedCall ||
           b.kind == Value::Kind::OwnedCall))
        return a.kind == Value::Kind::OwnedCall ? a : b;
    }
    // `a = b = NULL`: null; `a = b = f()`: what `b` holds now.
    if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(e);
        assign != nullptr && assign->getOpcode() == clang::BO_Assign) {
      if (classify(assign->getRHS()).kind == Value::Kind::Null) {
        value.kind = Value::Kind::Null;
        return value;
      }
      value.place = placeOf(assign->getLHS());
      // (`head = tail = n`: a borrow between passes on the owner it was given.)
      if (const Value given = classify(assign->getRHS());
          given.kind == Value::Kind::Load && given.place.owner &&
          given.place.named && value.place.known && value.place.named &&
          !value.place.owner && value.place.place != given.place.place)
        return given;
      value.kind = value.place.known ? Value::Kind::Load : Value::Kind::Other;
      return value;
    }
    if (llvm::isa<clang::AbstractConditionalOperator>(e))
      value.kind = Value::Kind::Conditional;
    return value;
  }

  //===--------------------------------------------------------------------===//
  // Locals (§2, §5)
  //===--------------------------------------------------------------------===//

  [[nodiscard]] static const clang::VarDecl *
  localOf(const clang::Expr *lvalue) {
    const auto *reference =
        llvm::dyn_cast<clang::DeclRefExpr>(lvalue->IgnoreParenImpCasts());
    const auto *variable =
        reference != nullptr
            ? llvm::dyn_cast<clang::VarDecl>(reference->getDecl())
            : nullptr;
    return variable != nullptr && variable->hasLocalStorage() &&
                   !llvm::isa<clang::ParmVarDecl>(variable)
               ? variable
               : nullptr;
  }

  /// Amendment 23: the type of a variable, with what its values say of it.
  [[nodiscard]] clang::QualType typeOf(const clang::VarDecl &variable) const {
    const auto found = madeOf.find(&variable);
    return found == madeOf.end() ? variable.getType() : found->second;
  }

  /// The type of a value as its declaration writes it, annotations included;
  /// null where nothing says one (what a `void *` points to).
  [[nodiscard]] clang::QualType written(const clang::Expr *value) const {
    const clang::Expr *e = value->IgnoreParens();
    const auto decayed = [&](clang::QualType type) {
      const auto *array =
          type.isNull() ? nullptr : type->getAsArrayTypeUnsafe();
      return array == nullptr ? type
                              : ast.getPointerType(array->getElementType());
    };
    const auto pointee = [&](const clang::Expr *pointer) {
      const clang::QualType type = decayed(written(pointer));
      return type.isNull() || !type->isPointerType() ? clang::QualType()
                                                     : type->getPointeeType();
    };
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e)) {
      if (cast->getCastKind() == clang::CK_ArrayToPointerDecay)
        return decayed(written(cast->getSubExpr()));
      return written(cast->getSubExpr());
    }
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
      const auto *variable =
          llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
      return variable == nullptr ? clang::QualType() : typeOf(*variable);
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
      return member->getMemberDecl()->getType();
    if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
      return pointee(subscript->getBase());
    if (const auto *literal = llvm::dyn_cast<clang::CompoundLiteralExpr>(e))
      return literal->getType();
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e)) {
      if (unary->getOpcode() == clang::UO_Deref)
        return pointee(unary->getSubExpr());
      if (unary->isIncrementDecrementOp())
        return written(unary->getSubExpr());
      if (unary->getOpcode() != clang::UO_AddrOf)
        return {};
      const clang::QualType type = written(unary->getSubExpr());
      return type.isNull() ? type : ast.getPointerType(type);
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      if (binary->isAssignmentOp())
        return written(binary->getLHS());
      if (binary->getOpcode() == clang::BO_Comma)
        return written(binary->getRHS());
      if (binary->isAdditiveOp())
        return decayed(written(binary->getLHS()->getType()->isPointerType()
                                   ? binary->getLHS()
                                   : binary->getRHS()));
      return {};
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
      if (const clang::FunctionDecl *callee = call->getDirectCallee())
        return callee->getReturnType();
      const auto *prototype = prototypeOf(*call);
      return prototype == nullptr ? clang::QualType()
                                  : prototype->getReturnType();
    }
    return {};
  }

  /// Where a pointer of type `given` goes to one of type `taken`: how many
  /// pointers down the two disagree on which are owners, and which says so.
  struct Disagreement {
    unsigned depth = 0;
    bool taken = false;
  };
  [[nodiscard]] std::optional<Disagreement>
  disagree(clang::QualType taken, clang::QualType given,
           const clang::Expr *value = nullptr) const {
    // (Which locals are owners, §2 says too.)
    const auto *address = llvm::dyn_cast_or_null<clang::UnaryOperator>(
        value == nullptr ? nullptr : stripCasts(value));
    const bool local = address != nullptr &&
                       address->getOpcode() == clang::UO_AddrOf &&
                       ownerLocals.contains(localOf(address->getSubExpr()));
    const auto step = [](clang::QualType &type) {
      if (const auto *array = type->getAsArrayTypeUnsafe())
        type = array->getElementType();
      else if (type->isPointerType())
        type = type->getPointeeType();
      else
        return false;
      return true;
    };
    for (unsigned depth = 1; !taken.isNull() && !given.isNull(); ++depth) {
      if (!step(taken) || !step(given))
        break;
      // (A pointer to `const` pointers only reads them: it takes none.)
      const bool owner = isOwnerType(given) || (depth == 1 && local);
      if (isOwnerType(taken) != owner && taken->isPointerType() &&
          given->isPointerType() && !taken.isConstQualified())
        return Disagreement{.depth = depth, .taken = isOwnerType(taken)};
    }
    return std::nullopt;
  }

  /// Calls `then` for each value `expression` may have.
  static void eachValue(const clang::Expr *expression,
                        llvm::function_ref<void(const clang::Expr *)> then) {
    const clang::Expr *e = expression->IgnoreParenImpCasts();
    if (const auto *branch =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(e)) {
      eachValue(branch->getTrueExpr(), then);
      eachValue(branch->getFalseExpr(), then);
      return;
    }
    if (const auto *opaque = llvm::dyn_cast<clang::OpaqueValueExpr>(e);
        opaque != nullptr && opaque->getSourceExpr() != nullptr) {
      eachValue(opaque->getSourceExpr(), then);
      return;
    }
    then(expression);
  }

  /// Amendment 23: a local that says nothing of what its pointer points to
  /// (`struct entry **p = list;`) is what it is given.
  void findElements(const clang::Stmt *body) {
    struct Values {
      llvm::SmallVector<const clang::Expr *, 4> given;
      llvm::SmallVector<clang::QualType, 2> goes;
    };
    llvm::MapVector<const clang::VarDecl *, Values> locals;
    const auto plain = [](const clang::VarDecl *variable) {
      return variable != nullptr && variable->hasLocalStorage() &&
             !llvm::isa<clang::ParmVarDecl>(variable) &&
             variable->getType()->isPointerType() &&
             variable->getType()->getPointeeType()->isPointerType();
    };
    forEachStatement(body, [&](const clang::Stmt *statement) {
      if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(statement))
        for (const clang::Decl *decl : declaration->decls())
          if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(decl);
              plain(variable) && variable->getInit() != nullptr)
            locals[variable].given.push_back(variable->getInit());
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(statement);
          assign != nullptr && assign->getOpcode() == clang::BO_Assign)
        if (const clang::VarDecl *variable = localOf(assign->getLHS());
            plain(variable))
          locals[variable].given.push_back(assign->getRHS());
    });
    if (locals.empty())
      return;
    eachGiven(body, [&](clang::QualType taken, const clang::Expr *value,
                        const std::string & /*destination*/,
                        const clang::Decl * /*declared*/, unsigned /*below*/) {
      if (value != nullptr && !taken.isNull())
        eachValue(value, [&](const clang::Expr *each) {
          if (const clang::VarDecl *variable =
                  localOf(each->IgnoreParenCasts());
              plain(variable))
            locals[variable].goes.push_back(taken);
        });
    });
    const auto take = [&](const clang::VarDecl *variable,
                          clang::QualType type) {
      const std::optional<Disagreement> found =
          disagree(variable->getType(), type);
      return found && !found->taken && type->isPointerType() &&
             clang::ASTContext::hasSameType(
                 type->getPointeeType().getUnqualifiedType(),
                 variable->getType()->getPointeeType().getUnqualifiedType()) &&
             madeOf.try_emplace(variable, type).second;
    };
    // (Each round types what is given a local the last one typed.)
    for (bool changed = true; changed;) {
      changed = false;
      for (const auto &[variable, values] : locals) {
        // What is allocated is what it goes to.
        bool allocated = true;
        for (const clang::Expr *value : values.given)
          eachValue(value, [&, variable = variable](const clang::Expr *each) {
            const clang::QualType type = written(each);
            changed = take(variable, type) || changed;
            allocated =
                allocated && (type.isNull() || type->isVoidPointerType() ||
                              !type->isPointerType());
          });
        if (allocated)
          for (const clang::QualType &taken : values.goes)
            changed = take(variable, taken) || changed;
      }
    }
  }

  /// Calls `then` where the body gives a value to a declaration, with the
  /// type it goes to, what an error calls that, the declaration, and how many
  /// pointers below it that is.
  using Given = llvm::function_ref<void(clang::QualType, const clang::Expr *,
                                        const std::string &,
                                        const clang::Decl *, unsigned)>;
  void eachGiven(const clang::Stmt *body, Given then) const {
    forEachStatement(body, [&](const clang::Stmt *statement) {
      if (const auto *declaration =
              llvm::dyn_cast<clang::DeclStmt>(statement)) {
        for (const clang::Decl *decl : declaration->decls())
          if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(decl))
            then(typeOf(*variable), variable->getInit(),
                 "'" + variable->getName().str() + "'", variable, 0);
      } else if (const auto *list =
                     llvm::dyn_cast<clang::InitListExpr>(statement)) {
        if (const auto *form = list->getSemanticForm())
          list = form;
        if (const auto *array = list->getType()->getAsArrayTypeUnsafe()) {
          for (const clang::Expr *each : list->inits())
            then(array->getElementType(), each, "the element", nullptr, 0);
        } else if (const clang::RecordDecl *record =
                       list->getType()->getAsRecordDecl();
                   record != nullptr && !record->isUnion()) {
          unsigned index = 0;
          for (const clang::FieldDecl *field : record->fields())
            if (!field->isUnnamedBitField() && index < list->getNumInits())
              then(field->getType(), list->getInit(index++),
                   "'" + field->getName().str() + "'", field, 0);
        }
      } else if (const auto *assign =
                     llvm::dyn_cast<clang::BinaryOperator>(statement);
                 assign != nullptr && assign->getOpcode() == clang::BO_Assign) {
        then(written(assign->getLHS()), assign->getRHS(),
             "'" + text(assign->getLHS()) + "'",
             declarationOf(assign->getLHS()), derefs(assign->getLHS()));
      } else if (const auto *call =
                     llvm::dyn_cast<clang::CallExpr>(statement)) {
        for (unsigned i = 0; i < call->getNumArgs(); ++i)
          // (A library function that changes an owner says so in its row.)
          if (rowOf(*call).entry == nullptr ||
              effectOf(*call, i) == Effect::Borrow)
            then(parameterType(*call, i), call->getArg(i),
                 "parameter " + std::to_string(i + 1) + " of '" +
                     calleeName(*call) + "'",
                 parameterOf(*call, i), 0);
      } else if (const auto *ret =
                     llvm::dyn_cast<clang::ReturnStmt>(statement)) {
        then(function.getReturnType(), ret->getRetValue(),
             "the result of '" + function.getName().str() + "'", &function, 0);
      }
    });
  }

  /// Amendment 23: what a pointer points to are owners where it goes and
  /// where it comes from, or in neither.
  void checkElements(const clang::Stmt *body) {
    const llvm::SaveAndRestore<bool> reporting(emit, true);
    const auto check = [&](clang::QualType taken, const clang::Expr *value,
                           const std::string &destination,
                           const clang::Decl *declared, unsigned below) {
      if (taken.isNull() || !taken->isPointerType() || value == nullptr)
        return;
      if (taken->isFunctionPointerType()) {
        eachValue(value, [&](const clang::Expr *each) {
          checkFunctionPointer(taken, each, declared, ast,
                               [&](clang::SourceLocation at,
                                   const std::string &message,
                                   const std::string &note, Want wanted) {
                                 error(at, rule::OwnerSource, message, {}, note,
                                       std::move(wanted));
                               });
        });
        return;
      }
      eachValue(value, [&](const clang::Expr *each) {
        const std::optional<Disagreement> found =
            disagree(taken, written(each), each);
        if (!found)
          return;
        const std::string from = text(each->IgnoreParenImpCasts());
        const std::string stars(found->depth, '*');
        if (found->taken)
          error(each->getExprLoc(), rule::OwnerSource,
                destination + " points to owners, and what '" + from +
                    "' points to are references: whatever they point to would "
                    "have two owners",
                {},
                "declare what '" + from +
                    "' points to an owner where it comes "
                    "from ('T *WEAVEC_OWNED " +
                    stars + "'), or take a 'T *const " + stars +
                    "' if they are only read",
                Want{.kind = Want::Kind::Owned,
                     .expression = each,
                     .subjects = declaredBy(declared),
                     .depth = found->depth});
        else
          error(each->getExprLoc(), rule::OwnerSource,
                "'" + from + "' points to owners and " + destination +
                    " does not say so: " +
                    (llvm::isa_and_nonnull<clang::ParmVarDecl>(declared)
                         ? "the callee could overwrite one"
                         : "one could be overwritten through it"),
                {},
                "declare it 'T *WEAVEC_OWNED " + stars + "', or 'T *const " +
                    stars + "' if it only reads them",
                Want{.kind = Want::Kind::Owned,
                     .declaration = declared,
                     .subjects = {},
                     .depth = found->depth + below});
      });
    };
    eachGiven(body, check);
  }

  /// How many pointers `target` is below the declaration it is reached from.
  static unsigned derefs(const clang::Expr *target) {
    unsigned count = 0;
    while (true) {
      target = target->IgnoreParenImpCasts();
      if (const auto *subscript =
              llvm::dyn_cast<clang::ArraySubscriptExpr>(target))
        target = subscript->getBase();
      else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(target);
               unary != nullptr && unary->getOpcode() == clang::UO_Deref)
        target = unary->getSubExpr();
      else
        return count;
      ++count;
    }
  }

  static std::vector<const clang::Decl *>
  declaredBy(const clang::Decl *declaration) {
    if (declaration == nullptr)
      return {};
    return {declaration};
  }

  /// What each local and reassigned parameter is given.
  using Assigned = llvm::DenseMap<const clang::VarDecl *,
                                  llvm::SmallVector<const clang::Expr *, 2>>;

  /// §2: which locals are owners (declared so, or given the result of a
  /// call that returns one, or whose address a call stores an owner
  /// through), and which pointer locals are borrows.
  void classifyLocals(const clang::Stmt *body) {
    llvm::SmallVector<const clang::VarDecl *, 16> pointers;
    Assigned assigned;
    llvm::DenseMap<const clang::ValueDecl *, unsigned> named;
    // (A function that returns an owner, and names none, returns none.)
    relevant = isOwnerType(function.getReturnType());
    for (const clang::ParmVarDecl *parameter : function.parameters())
      if (isOwnerType(parameter->getType()) ||
          hasAnnotation(annotationsOf(parameter->getType(), ast),
                        DropsAnnotation) ||
          (parameter->getType()->isPointerType() &&
           isOwnerType(parameter->getType()->getPointeeType())) ||
          (parameter->getType()->isRecordType() &&
           holdsOwners(parameter->getType())))
        relevant = true;
    forEachStatement(body, [&](const clang::Stmt *statement) {
      if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(statement))
        ++named[reference->getDecl()];
      if (const auto *expression = llvm::dyn_cast<clang::Expr>(statement);
          !relevant && expression != nullptr)
        // A struct with owners used as a whole: copying it moves them; an
        // array of owners, whose elements are stored to.
        relevant = isOwnerType(expression->getType()) ||
                   ((expression->getType()->isRecordType() ||
                     expression->getType()->isArrayType()) &&
                    holdsOwners(expression->getType()));
      if (!relevant) {
        if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(statement)) {
          relevant = isOwnerType(member->getMemberDecl()->getType());
        } else if (const auto *reference =
                       llvm::dyn_cast<clang::DeclRefExpr>(statement)) {
          const clang::QualType type = reference->getDecl()->getType();
          relevant =
              isOwnerType(type) ||
              (type->isRecordType() && holdsOwners(type)) ||
              (type->isPointerType() &&
               (isOwnerType(type->getPointeeType()) ||
                holdsOwners(type->getPointeeType())) &&
               llvm::isa_and_nonnull<clang::CallExpr>(
                   parents.getParentIgnoreParenCasts(
                       // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
                       const_cast<clang::DeclRefExpr *>(reference))));
        } else if (const auto *call =
                       llvm::dyn_cast<clang::CallExpr>(statement)) {
          relevant = returnsOwner(*call);
          for (unsigned i = 0; i < call->getNumArgs() && !relevant; ++i)
            relevant = effectOf(*call, i) != Effect::Borrow;
        }
      }
      // A pointer parameter that is stepped, or that a callee may store
      // into, is given another value, as one that is assigned.
      const auto givenAnother = [&](const clang::Expr *lvalue, bool stepped) {
        const auto *reference =
            llvm::dyn_cast<clang::DeclRefExpr>(lvalue->IgnoreParenImpCasts());
        const auto *parameter =
            reference == nullptr
                ? nullptr
                : llvm::dyn_cast<clang::ParmVarDecl>(reference->getDecl());
        if (parameter == nullptr || !parameter->getType()->isPointerType() ||
            isOwnerType(parameter->getType()))
          return;
        reassigned.insert(parameter);
        // (A step stays in what the caller's pointer reaches.)
        if (!stepped)
          assigned[parameter].push_back(lvalue);
      };
      if (const auto *address = llvm::dyn_cast<clang::Expr>(statement))
        if (const clang::VarDecl *variable = pointedInto(*address);
            variable != nullptr && !lentForCall(*address))
          exposed.insert(variable);
      if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(statement);
          unary != nullptr && unary->isIncrementDecrementOp())
        givenAnother(unary->getSubExpr(), /*stepped=*/true);
      else if (unary != nullptr && unary->getOpcode() == clang::UO_AddrOf)
        if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(
                unary->getSubExpr()->IgnoreParens()))
          if (const auto *variable =
                  llvm::dyn_cast<clang::VarDecl>(reference->getDecl())) {
            addressed.insert(variable);
            givenAnother(reference, /*stepped=*/false);
          }
      if (const auto *compound =
              llvm::dyn_cast<clang::CompoundAssignOperator>(statement))
        givenAnother(compound->getLHS(), /*stepped=*/true);
      if (const auto *subscript =
              llvm::dyn_cast<clang::ArraySubscriptExpr>(statement))
        noteIndexed(subscript->getBase());
      if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(statement);
          binary != nullptr && binary->isAdditiveOp() &&
          binary->getType()->isPointerType())
        noteIndexed(binary->getLHS()->getType()->isPointerType()
                        ? binary->getLHS()
                        : binary->getRHS());
      if (const auto *declaration =
              llvm::dyn_cast<clang::DeclStmt>(statement)) {
        for (const clang::Decl *decl : declaration->decls())
          if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(decl);
              variable != nullptr && variable->hasLocalStorage() &&
              variable->getType()->isPointerType()) {
            pointers.push_back(variable);
            if (isOwnerType(variable->getType()))
              ownerLocals.insert(variable);
            if (const clang::Expr *init = variable->getInit())
              eachArm(*init, [&](const clang::Expr &arm) {
                assigned[variable].push_back(&arm);
                if (classify(&arm).kind == Value::Kind::OwnedCall)
                  ownerLocals.insert(variable);
              });
          }
        return;
      }
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(statement);
          assign != nullptr && assign->getOpcode() == clang::BO_Assign) {
        if (const clang::VarDecl *variable = localOf(assign->getLHS())) {
          eachArm(*assign->getRHS(), [&](const clang::Expr &arm) {
            assigned[variable].push_back(&arm);
          });
          // §2: a local that starts as something else (`char *b =
          // stack_buffer;`) is a borrow whatever it is given later.
          const clang::Expr *init = variable->getInit();
          const bool startsBorrowed =
              init != nullptr && classify(init).kind != Value::Kind::Null &&
              classify(init).kind != Value::Kind::OwnedCall;
          bool makes = false;
          eachArm(*assign->getRHS(), [&](const clang::Expr &arm) {
            makes = makes || classify(&arm).kind == Value::Kind::OwnedCall;
          });
          if (makes) {
            // Amendment 32: one that starts as what a place holds, or a call
            // returned, is a borrow until it is given the block.
            const bool found = startsBorrowed &&
                               !addressed.contains(variable) &&
                               (classify(init).kind == Value::Kind::Load ||
                                llvm::isa<clang::CallExpr>(stripCasts(init)));
            if (!startsBorrowed || found)
              ownerLocals.insert(variable);
            if (found)
              foundLocals.insert(variable);
          }
        } else if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(
                       assign->getLHS()->IgnoreParenImpCasts())) {
          // A pointer parameter given another value (`node = node->parent`)
          // is a borrow from there on: it is not the caller's pointer.
          if (const auto *parameter =
                  llvm::dyn_cast<clang::ParmVarDecl>(reference->getDecl());
              parameter != nullptr && parameter->getType()->isPointerType() &&
              !isOwnerType(parameter->getType())) {
            reassigned.insert(parameter);
            assigned[parameter].push_back(assign->getRHS());
          }
        }
        return;
      }
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(statement))
        for (unsigned i = 0; i < call->getNumArgs(); ++i) {
          const Effect effect = effectOf(*call, i);
          if (effect != Effect::Replace && effect != Effect::Update)
            continue;
          if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(
                  stripCasts(call->getArg(i)));
              address != nullptr && address->getOpcode() == clang::UO_AddrOf)
            if (const clang::VarDecl *variable = localOf(address->getSubExpr());
                variable != nullptr && variable->getType()->isPointerType())
              ownerLocals.insert(variable);
        }
    });
    findViews(body);
    for (const clang::VarDecl *variable : pointers)
      findInside(*variable, assigned.lookup(variable));
    for (const clang::VarDecl *variable : pointers)
      if (foundLocals.contains(variable) && outlivesHolder(*variable))
        foundLocals.erase(variable);
    // (`n = next;` makes `next` one if `n` is. A walker and the node it left
    // come first: each alone is something else.)
    for (bool more = true; more;) {
      const auto known = ownerLocals.size();
      for (const clang::VarDecl *variable : pointers)
        if (!isOwnerType(variable->getType()) && !addressed.contains(variable))
          findStep(*variable, body, assigned);
      for (const clang::VarDecl *variable : pointers)
        findTaker(*variable, body, assigned);
      more = ownerLocals.size() != known;
    }
    findUnlinked(body);
    findPairs(body);
    for (const clang::VarDecl *variable : pointers)
      if (!ownerLocals.contains(variable))
        borrowLocals.insert(variable);
    for (const clang::VarDecl *variable : ownerLocals)
      if (variable->getType()->isPointerType() &&
          (givesUp(*variable, body).size() > 1 ||
           llvm::any_of(foundLocals, [&](const clang::VarDecl *found) {
             return llvm::any_of(
                 assigned.lookup(found),
                 [&](const auto *value) { return reads(value, *variable); });
           })))
        regained.insert(variable);
    for (const clang::ParmVarDecl *parameter : function.parameters())
      if (parameter->getType()->isPointerType() && named[parameter] == 1 &&
          !addressed.contains(parameter))
        renamed.insert(parameter);
    for (const clang::VarDecl *parameter : reassigned)
      borrowLocals.insert(parameter);
    findInitialized(body);
    // The borrows reached only from parameters and owners.
    pathLocals = borrowLocals;
    for (bool changed = true; changed;) {
      changed = false;
      for (const clang::VarDecl *variable : borrowLocals) {
        if (!pathLocals.contains(variable))
          continue;
        for (const clang::Expr *value : assigned[variable])
          if (!onPathExpr(value)) {
            pathLocals.erase(variable);
            changed = true;
            break;
          }
      }
    }
  }

  /// The local array whose first element `value` is the address of.
  [[nodiscard]] static const clang::VarDecl *arrayAt(const clang::Expr *value) {
    const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(
        stripCasts(value->IgnoreParens()));
    const clang::VarDecl *array =
        cast != nullptr && cast->getCastKind() == clang::CK_ArrayToPointerDecay
            ? variableOf(cast->getSubExpr())
            : nullptr;
    return array != nullptr && array->hasLocalStorage() ? array : nullptr;
  }

  /// Amendment 92: `char small[64], *p = small; if (n > 64) p = malloc(n); …
  /// if (p != small) free(p);`: a local with no annotation that points to an
  /// array of the function's own, or owns a block.
  void findInside(const clang::VarDecl &variable,
                  llvm::ArrayRef<const clang::Expr *> values) {
    const clang::VarDecl *array = nullptr;
    bool owns = false;
    for (const clang::Expr *value : values) {
      const Value given = classify(value);
      const clang::VarDecl *at = arrayAt(value);
      owns = owns || given.kind == Value::Kind::OwnedCall;
      if (at != nullptr && (array == nullptr || at == array))
        array = at;
      else if (given.kind != Value::Kind::Null &&
               given.kind != Value::Kind::OwnedCall)
        return;
    }
    if (array == nullptr || !owns || addressed.contains(&variable) ||
        isOwnerType(variable.getType()))
      return;
    ownerLocals.insert(&variable);
    foundLocals.erase(&variable);
    insideLocals[&variable] = array;
  }

  /// Amendment 105: whether `value` is there for as long as the call is: null,
  /// a literal, or a pointer that a parameter was given.
  [[nodiscard]] bool lastsCall(const clang::Expr *value, bool &given) const {
    const Value kind = classify(value);
    if (kind.kind == Value::Kind::Null)
      return true;
    const clang::VarDecl *root =
        kind.kind == Value::Kind::Load && kind.place.place.path.empty()
            ? kind.place.place.root
            : nullptr;
    given = kind.kind == Value::Kind::Literal ||
            (llvm::isa_and_nonnull<clang::ParmVarDecl>(root) &&
             !isOwnerType(root->getType()) && !isDrops(root->getType()) &&
             !reassigned.contains(root) && !addressed.contains(root));
    return given;
  }
  /// The same of each owner that an initializer list of a struct gives.
  [[nodiscard]] bool lastsCall(const clang::InitListExpr &visited,
                               bool &given) const {
    const clang::InitListExpr &list =
        visited.isSyntacticForm() && visited.getSemanticForm() != nullptr
            ? *visited.getSemanticForm()
            : visited;
    const clang::RecordDecl *record = list.getType()->getAsRecordDecl();
    if (record == nullptr || record->isUnion())
      return false;
    return llvm::all_of(list.inits(), [&](const clang::Expr *each) {
      if (llvm::isa<clang::ImplicitValueInitExpr>(each))
        return true;
      if (const auto *nested =
              llvm::dyn_cast<clang::InitListExpr>(each->IgnoreParens()))
        return !holdsOwners(nested->getType()) || lastsCall(*nested, given);
      // (Its other pointers are those of any struct.)
      return !holdsOwners(each->getType()) &&
             (!each->getType()->isPointerType() || lastsCall(each, given) ||
              classify(each).kind != Value::Kind::OwnedCall);
    });
  }

  /// Amendment 105: `struct entry key = {.name = name}; e = bsearch(&key, …)`:
  /// the locals whose owners are given only borrows that last as long as the
  /// call, and which nothing but functions that read a `const` struct, and
  /// keep no pointer to it, is given: nothing releases, moves or keeps what
  /// they hold.
  void findSearchKeys(const clang::Stmt *body) {
    llvm::DenseMap<const clang::VarDecl *, bool> found;
    forEachStatement(body, [&](const clang::Stmt *each) {
      const auto *declared = llvm::dyn_cast<clang::DeclStmt>(each);
      if (declared == nullptr)
        return;
      for (const clang::Decl *one : declared->decls()) {
        const auto *variable = llvm::dyn_cast<clang::VarDecl>(one);
        if (variable == nullptr || !variable->hasLocalStorage() ||
            !variable->getType()->isRecordType() ||
            !holdsOwners(variable->getType()))
          continue;
        bool given = false;
        const auto *list = llvm::dyn_cast_or_null<clang::InitListExpr>(
            variable->hasInit() ? variable->getInit()->IgnoreParens()
                                : nullptr);
        if (!variable->hasInit() ||
            (list != nullptr && lastsCall(*list, given)))
          found[variable] = given;
      }
    });
    if (found.empty())
      return;
    forEachStatement(body, [&](const clang::Stmt *each) {
      const auto *use = llvm::dyn_cast<clang::DeclRefExpr>(each);
      const auto *variable =
          use == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(use->getDecl());
      const auto key = found.find(variable);
      if (variable != nullptr && key != found.end() &&
          !onlyRead(*use, key->second))
        found.erase(key);
    });
    for (const auto &[variable, given] : found)
      if (given)
        searchKeys.insert(variable);
  }
  /// Whether `use`, of a local struct, gives one of its owners what lasts as
  /// long as the call (`given`), reads or assigns a member that is no owner,
  /// or gives its address to a function that only reads it.
  [[nodiscard]] bool onlyRead(const clang::DeclRefExpr &use,
                              bool &given) const {
    const clang::Expr *at = &use;
    const auto above = [&] {
      const clang::Stmt *parent = parents.getParent(at);
      while (llvm::isa_and_nonnull<clang::ParenExpr>(parent)) {
        at = llvm::cast<clang::Expr>(parent);
        parent = parents.getParent(parent);
      }
      return parent;
    };
    const clang::Stmt *parent = above();
    while (const auto *member =
               llvm::dyn_cast_or_null<clang::MemberExpr>(parent)) {
      const auto *field =
          llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
      if (member->isArrow() || field == nullptr ||
          field->getParent()->isUnion())
        return false;
      at = member;
      parent = above();
    }
    if (const auto *assign =
            llvm::dyn_cast_or_null<clang::BinaryOperator>(parent);
        assign != nullptr && assign->isAssignmentOp() &&
        assign->getLHS() == at) {
      if (isOwnerType(at->getType()))
        return assign->getOpcode() == clang::BO_Assign &&
               assign->getRHS()->getType()->isPointerType() &&
               lastsCall(assign->getRHS(), given);
      return !holdsOwners(at->getType());
    }
    if (const auto *load =
            llvm::dyn_cast_or_null<clang::ImplicitCastExpr>(parent);
        load != nullptr && load->getCastKind() == clang::CK_LValueToRValue)
      return !isOwnerType(at->getType()) && !holdsOwners(at->getType());
    const auto *address = llvm::dyn_cast_or_null<clang::UnaryOperator>(parent);
    if (address == nullptr || address->getOpcode() != clang::UO_AddrOf ||
        at != use.IgnoreParens())
      return false;
    const clang::Stmt *givenTo = address;
    parent = parents.getParent(givenTo);
    while (llvm::isa_and_nonnull<clang::ParenExpr, clang::ImplicitCastExpr>(
        parent)) {
      givenTo = parent;
      parent = parents.getParent(parent);
    }
    const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(parent);
    if (call == nullptr)
      return false;
    for (unsigned i = 0; i < call->getNumArgs(); ++i) {
      if (call->getArg(i) != givenTo)
        continue;
      const clang::QualType type = parameterType(*call, i);
      const core::LibraryMatch row = rowOf(*call);
      return !type.isNull() && type->isPointerType() &&
             type->getPointeeType().isConstQualified() &&
             effectOf(*call, i) == Effect::Borrow && !resultBelow(*call, i) &&
             !hasAnnotation(annotationsOf(type, ast), EscapesAnnotation) &&
             (row.entry == nullptr ||
              (i < row.entry->params.size() && !row.entry->params[i].kept));
    }
    return false;
  }

  /// Amendment 77: `right = root->right; free(root); right = join(right);`:
  /// whether the statements that follow the one that reads the local from a
  /// member of a block release that block. It takes the member's at once.
  [[nodiscard]] bool outlivesHolder(const clang::VarDecl &variable) const {
    const clang::Expr *slot = variable.getInit();
    if (slot == nullptr || !classify(slot).place.owner)
      return false;
    const clang::VarDecl *holder = writtenPlace(stripLoad(slot)).root;
    const auto [list, statement] = statementOf(slot);
    if (list == nullptr || holder == nullptr || holder == &variable)
      return false;
    for (const clang::Stmt *next :
         llvm::make_range(std::next(llvm::find(list->body(), statement)),
                          list->body_end())) {
      const auto *call = llvm::dyn_cast<clang::CallExpr>(next);
      if (call != nullptr && call->getNumArgs() == 1 &&
          reads(call->getArg(0), *holder) &&
          effectOf(*call, 0) == Effect::Release)
        return true;
      bool assigns = false;
      forEachStatement(next, [&](const clang::Stmt *each) {
        const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
        assigns = assigns || (assign != nullptr && assign->isAssignmentOp() &&
                              (variableOf(assign->getLHS()) == &variable ||
                               variableOf(assign->getLHS()) == holder ||
                               sameSlot(stripLoad(slot), assign->getLHS())));
      });
      if (assigns)
        return false;
    }
    return false;
  }

  /// Amendments 34 and 38: whether the local `variable`, which has no
  /// annotation and is read from an owner's place, is an owner: the function
  /// gives it up. It borrows for now (`foundLocals`) if it is given up only
  /// after the place was assigned, or right before.
  void findTaker(const clang::VarDecl &variable, const clang::Stmt *body,
                 const Assigned &assigned) {
    // (Amendment 113: an annotation says that it is an owner, and not that it
    // has the block before the place it was read from gives it up.)
    if ((isOwnerType(variable.getType()) ? !annotatedBorrow
                                         : ownerLocals.contains(&variable)) ||
        addressed.contains(&variable))
      return;
    // What it is given: places, null and what calls return.
    llvm::SmallVector<const clang::Expr *, 4> slots;
    const clang::FieldDecl *link = nullptr;
    for (const clang::Expr *value : assigned.lookup(&variable)) {
      const Value given = classify(value);
      if (given.kind == Value::Kind::Null ||
          (given.kind == Value::Kind::Other &&
           llvm::isa<clang::CallExpr>(stripCasts(value))))
        continue;
      if (given.kind != Value::Kind::Load)
        return;
      if (!given.place.owner)
        continue;
      if (const clang::FieldDecl *next = linkOf(value, variable)) {
        link = next;
        continue;
      }
      slots.push_back(value);
    }
    if (slots.empty()) {
      if (!ownerLocals.contains(&variable) &&
          !givesUp(variable, body).empty() &&
          comesFromOwners(variable, assigned))
        ownerLocals.insert(&variable);
      return;
    }
    llvm::SmallVector<const clang::Expr *, 2> cleared;
    forEachStatement(body, [&](const clang::Stmt *each) {
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
          call != nullptr && llvm::any_of(slots, [&](const clang::Expr *slot) {
            return closesGap(*call, stripLoad(slot)) &&
                   sources.isBeforeInTranslationUnit(slot->getBeginLoc(),
                                                     call->getBeginLoc());
          }))
        cleared.push_back(call);
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
          assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
          llvm::any_of(slots, [&](const clang::Expr *slot) {
            // (An assignment before the read says nothing of what follows it,
            // and `a[i] = a[i];` leaves the block where it was.)
            return sameSlot(stripLoad(slot), assign->getLHS()) &&
                   !sameSlot(assign->getLHS(),
                             assign->getRHS()->IgnoreParenCasts()) &&
                   sources.isBeforeInTranslationUnit(slot->getBeginLoc(),
                                                     assign->getBeginLoc());
          }))
        cleared.push_back(assign);
    });
    const llvm::SmallVector<const clang::Stmt *, 2> gives =
        givesUp(variable, body);
    // (`n = l->head; unlink(l, n); free(n);`: the call takes it out.)
    if (gives.empty() || detached(variable, body))
      return;
    ownerLocals.insert(&variable);
    // (Of an element that nothing names the same way twice, `a[--n]`, it
    // takes the block at once. One that walks a list, `cur = cur->next`,
    // takes none before the end of the walk.)
    const auto unsteady = [&](const clang::Expr *slot) {
      bool element = false;
      forEachStatement(slot, [&](const clang::Stmt *each) {
        element = element || llvm::isa<clang::ArraySubscriptExpr>(each);
      });
      return element && !steady(stripLoad(slot), slot, variable);
    };
    const auto clearedBy = [&](const clang::Stmt *give) {
      return llvm::any_of(cleared,
                          [&](const clang::Expr *assign) {
                            return sources.isBeforeInTranslationUnit(
                                       assign->getBeginLoc(),
                                       give->getBeginLoc()) ||
                                   within(storeAfter(give), assign);
                          }) ||
             // (Amendment 136: or by the compiler.)
             llvm::any_of(slots, [&](const clang::Expr *slot) {
               const clang::BinaryOperator *by =
                   clearedLater(stripLoad(slot), statementOf(slot).second);
               return by != nullptr && within(by, give);
             });
    };
    if (link == nullptr &&
        (llvm::any_of(slots, unsteady) || !llvm::all_of(gives, clearedBy) ||
         llvm::any_of(slots, [&](const clang::Expr *slot) {
           return removedAt(stripLoad(slot), statementOf(slot).second);
         })))
      return;
    foundLocals.insert(&variable);
    // (Null went into the place it was read from, by a later statement of the
    // same list: it has the block from there on, and what it is given next is
    // given to an owner.)
    if (llvm::count_if(slots,
                       [](const clang::Expr *slot) {
                         return variableOf(stripLoad(slot)) == nullptr;
                       }) == 1 &&
        !cleared.empty() && llvm::isa<clang::BinaryOperator>(cleared.front()) &&
        classify(llvm::cast<clang::BinaryOperator>(cleared.front())->getRHS())
                .kind == Value::Kind::Null &&
        statementOf(slots.front()).first == statementOf(cleared.front()).first)
      tookAt[&variable] = cleared.front();
    if (link == nullptr)
      return;
    for (const auto &[other, values] : assigned)
      if (other != &variable && llvm::any_of(values, [&](const auto *value) {
            return reads(value, variable);
          })) {
        trails[&variable] = {.prior = other, .link = link};
        priors.insert(other);
        break;
      }
  }

  /// Amendment 109: `while (p) { node = p; p = p->next; free(node); }`: `node`
  /// is given each block of the list that `p` walks, and gives it up; both are
  /// owners, for their whole scope. So with the node given at the end of each
  /// turn, `for (p = node = head; p; node = p) { p = p->next; free(node); }`
  /// (amendment 126).
  bool findStep(const clang::VarDecl &variable, const clang::Stmt *body,
                const Assigned &assigned) {
    const auto stepsOn = [&](const clang::Expr *value,
                             const clang::VarDecl &from) {
      return linkOf(value, from) != nullptr ||
             linkOf(value, variable) != nullptr;
    };
    // `node = p;`, or `node = p = head;`: who walks on.
    const auto givenFrom = [&](const clang::Expr *value) {
      const auto *inner =
          llvm::dyn_cast<clang::BinaryOperator>(value->IgnoreParenCasts());
      return inner != nullptr && inner->getOpcode() == clang::BO_Assign
                 ? variableOf(inner->getLHS())
                 : variableOf(stripLoad(value));
    };
    const auto walks = [&](const clang::VarDecl *local) {
      return local != nullptr && local != &variable &&
             llvm::any_of(assigned.lookup(local), [&](const auto *value) {
               return stepsOn(value, *local);
             });
    };
    const clang::VarDecl *walker = nullptr;
    for (const clang::Expr *value : assigned.lookup(&variable))
      if (const clang::VarDecl *from = givenFrom(value); walks(from))
        walker = from;
    if (walker == nullptr)
      return false;
    // What else it is given is the start of a list, which goes on to the
    // walker: `p = node = head;`, or `node = head; p = node;`.
    const bool begunWith =
        llvm::any_of(assigned.lookup(walker), [&](const clang::Expr *value) {
          return variableOf(stripLoad(value)) == &variable;
        });
    llvm::SmallVector<const clang::BinaryOperator *, 1> begun;
    const auto starts = [&](const clang::Expr *value) {
      const Value given = classify(value);
      return given.kind == Value::Kind::Null ||
             given.kind == Value::Kind::OwnedCall ||
             (given.kind == Value::Kind::Load && given.place.owner);
    };
    for (const clang::Expr *value : assigned.lookup(&variable)) {
      if (classify(value).kind == Value::Kind::Null ||
          givenFrom(value) == walker)
        continue;
      const clang::BinaryOperator *outer = assignedOn(value);
      if (!starts(value))
        return false;
      if (outer != nullptr && variableOf(outer->getLHS()) == walker)
        begun.push_back(outer);
      else if (!begunWith)
        return false;
    }
    if (walker == nullptr || walker == &variable ||
        !walker->hasLocalStorage() || llvm::isa<clang::ParmVarDecl>(walker) ||
        !walker->getType()->isPointerType() || isOwnerType(walker->getType()) ||
        addressed.contains(walker) || lefts.contains(walker) ||
        foundLocals.contains(walker) || foundLocals.contains(&variable))
      return false;
    // Where it goes on from: the next statement each time.
    const clang::VarDecl &walked = *walker;
    bool steps = false;
    bool each = true;
    forEachStatement(body, [&](const clang::Stmt *one) {
      const auto *declared = llvm::dyn_cast<clang::DeclStmt>(one);
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(one);
      const auto givesIt = [&](const clang::Decl *decl) {
        const clang::Expr *from =
            decl == &variable ? variable.getInit() : nullptr;
        const clang::Expr *start = decl == walker ? walker->getInit() : nullptr;
        return (from != nullptr && givenFrom(from) == walker) ||
               (start != nullptr && reads(start, variable));
      };
      const bool taken =
          (declared != nullptr && llvm::any_of(declared->decls(), givesIt)) ||
          (assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
           (llvm::is_contained(begun, assign) ||
            (variableOf(assign->getLHS()) == &variable &&
             givenFrom(assign->getRHS()) == walker) ||
            (variableOf(assign->getLHS()) == walker &&
             variableOf(stripLoad(assign->getRHS())) == &variable)));
      if (!taken)
        return;
      const bool goes = thenSteps(one, [&](const clang::Stmt *next) {
        const auto *move = llvm::dyn_cast<clang::BinaryOperator>(next);
        return move != nullptr && move->getOpcode() == clang::BO_Assign &&
               variableOf(move->getLHS()) == walker &&
               stepsOn(move->getRHS(), walked);
      });
      steps = steps || goes;
      each = each && goes;
    });
    if (!steps || !each || givesUp(variable, body).empty() ||
        !llvm::all_of(assigned.lookup(walker), [&](const clang::Expr *value) {
          return variableOf(stripLoad(value)) == &variable ||
                 stepsOn(value, *walker) || starts(value) ||
                 llvm::any_of(begun, [&](const clang::BinaryOperator *outer) {
                   return outer->getRHS() == value;
                 });
        }))
      return false;
    ownerLocals.insert(&variable);
    ownerLocals.insert(walker);
    lefts[walker] = &variable;
    for (const clang::BinaryOperator *outer : begun)
      walkers[llvm::cast<clang::BinaryOperator>(
          outer->getRHS()->IgnoreParenCasts())] = outer;
    return true;
  }

  /// The assignment that `value`, given to another local by an assignment, is
  /// given on by: `p = node = value`. Null if there is none.
  [[nodiscard]] const clang::BinaryOperator *
  assignedOn(const clang::Expr *value) const {
    const clang::Stmt *at = value;
    const clang::BinaryOperator *found = nullptr;
    for (unsigned step = 0; step < 2;) {
      const clang::Stmt *parent = parents.getParent(at);
      if (parent == nullptr)
        return nullptr;
      if (llvm::isa<clang::ParenExpr, clang::CastExpr>(parent)) {
        at = parent;
        continue;
      }
      found = llvm::dyn_cast<clang::BinaryOperator>(parent);
      if (found == nullptr || found->getOpcode() != clang::BO_Assign ||
          found->getRHS() != at || variableOf(found->getLHS()) == nullptr)
        return nullptr;
      at = parent;
      ++step;
    }
    return found;
  }

  /// Amendment 126: whether the first statement to run after `one` is one for
  /// which `isStep` holds: the next of its list, or the first of the loop that
  /// it begins or goes on with (whose condition is tested between them).
  [[nodiscard]] bool
  thenSteps(const clang::Stmt *one,
            llvm::function_ref<bool(const clang::Stmt *)> isStep) const {
    const auto begins = [&](const clang::Stmt *next) {
      while (next != nullptr && !isStep(next)) {
        if (const auto *list = llvm::dyn_cast<clang::CompoundStmt>(next))
          next = list->body_empty() ? nullptr : list->body_front();
        else if (const auto *loop = llvm::dyn_cast<clang::WhileStmt>(next))
          next = loop->getBody();
        else if (const auto *again = llvm::dyn_cast<clang::DoStmt>(next))
          next = again->getBody();
        else if (const auto *counted = llvm::dyn_cast<clang::ForStmt>(next);
                 counted != nullptr && counted->getInit() == nullptr)
          next = counted->getBody();
        else
          return false;
      }
      return next != nullptr;
    };
    for (const clang::Stmt *at = one, *parent = parents.getParent(at);
         parent != nullptr; at = parent, parent = parents.getParent(at)) {
      if (const auto *list = llvm::dyn_cast<clang::CompoundStmt>(parent)) {
        if (const auto *next = std::next(llvm::find(list->body(), at));
            next != list->body_end())
          return begins(*next);
        continue;
      }
      if (const auto *loop = llvm::dyn_cast<clang::ForStmt>(parent))
        return (at != loop->getBody() || loop->getInc() == nullptr) &&
               begins(loop->getBody());
      if (const auto *loop = llvm::dyn_cast<clang::WhileStmt>(parent))
        return at == loop->getBody() && begins(at);
      if (const auto *loop = llvm::dyn_cast<clang::DoStmt>(parent))
        return at == loop->getBody() && begins(at);
      if (const auto *comma = llvm::dyn_cast<clang::BinaryOperator>(parent);
          comma != nullptr && comma->getOpcode() == clang::BO_Comma) {
        if (at == comma->getLHS())
          return isStep(comma->getRHS());
        continue;
      }
      if (!llvm::isa<clang::ParenExpr, clang::CastExpr, clang::DeclStmt>(
              parent))
        return false;
    }
    return false;
  }

  /// Amendment 113: whether what `variable` is given is null, a block that a
  /// call returns, what an owner's place holds, or what another such local
  /// does: `prev = cur; cur = next;`.
  [[nodiscard]] bool comesFromOwners(const clang::VarDecl &variable,
                                     const Assigned &assigned) const {
    llvm::SmallSetVector<const clang::VarDecl *, 4> left;
    left.insert(&variable);
    bool any = false;
    for (std::size_t i = 0; i < left.size(); ++i) {
      const clang::VarDecl *each = left[i];
      if (!each->hasLocalStorage() || llvm::isa<clang::ParmVarDecl>(each) ||
          !each->getType()->isPointerType() || addressed.contains(each))
        return false;
      for (const clang::Expr *value : assigned.lookup(each)) {
        const Value given = classify(value);
        if (given.kind == Value::Kind::Null || linkOf(value, *each) != nullptr)
          continue;
        if (given.kind == Value::Kind::OwnedCall ||
            (given.kind == Value::Kind::Load && given.place.owner)) {
          any = true;
          continue;
        }
        const clang::VarDecl *from = variableOf(stripLoad(value));
        if (from == nullptr)
          return false;
        left.insert(from);
      }
    }
    return any;
  }

  /// Amendment 72: whether a call in `body` takes the block of `variable` out
  /// of the place that owns it, and leaves it to this function.
  [[nodiscard]] bool detached(const clang::VarDecl &variable,
                              const clang::Stmt *body) const {
    bool taken = false;
    forEachStatement(body, [&](const clang::Stmt *each) {
      const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
      for (unsigned i = 0; call != nullptr && i < call->getNumArgs(); ++i)
        taken = taken ||
                (variableOf(call->getArg(i)->IgnoreParenCasts()) == &variable &&
                 leavesToCaller(call->getDirectCallee(), i));
    });
    return taken;
  }

  /// Amendment 70: `n` of `l->head = n->next;` or `n->prev->next = n->next;`,
  /// for a parameter or a local that borrows: what takes a node out of a list,
  /// if the place was reached from `n` or the function gives `n` up later.
  void findUnlinked(const clang::Stmt *body) {
    const auto borrows = [&](const clang::VarDecl *node) {
      return node->hasLocalStorage() && node->getType()->isPointerType() &&
             (!isOwnerType(node->getType()) || foundLocals.contains(node)) &&
             !addressed.contains(node) && !reassigned.contains(node) &&
             !viewLocals.contains(node) &&
             (!ownerLocals.contains(node) || foundLocals.contains(node));
    };
    const auto add = [&](const clang::VarDecl *node) {
      unlinked.insert(node);
      regained.insert(node);
      if (!llvm::isa<clang::ParmVarDecl>(node)) {
        ownerLocals.insert(node);
        foundLocals.insert(node);
      }
    };
    forEachStatement(body, [&](const clang::Stmt *each) {
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
          assign != nullptr && assign->isAssignmentOp())
        if (const clang::VarDecl *local = localOf(assign->getLHS()))
          storedLocals.insert(local);
    });
    forEachStatement(body, [&](const clang::Stmt *each) {
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each)) {
        // Amendment 72: `detach(l, n);`.
        for (unsigned i = 0; i < call->getNumArgs(); ++i)
          if (const clang::VarDecl *node =
                  variableOf(call->getArg(i)->IgnoreParenCasts());
              node != nullptr && borrows(node) &&
              leavesToCaller(call->getDirectCallee(), i))
            add(node);
        return;
      }
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
      const clang::MemberExpr *link =
          assign == nullptr || !isOwnerType(assign->getLHS()->getType())
              ? nullptr
              : unlinkedBy(*assign, replacing, ast);
      if (link == nullptr)
        return;
      const auto *node = llvm::cast<clang::VarDecl>(
          llvm::cast<clang::DeclRefExpr>(link->getBase()->IgnoreParenImpCasts())
              ->getDecl());
      if (!borrows(node))
        return;
      bool through = false;
      forEachStatement(assign->getLHS(), [&](const clang::Stmt *part) {
        const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(part);
        through = through || (named != nullptr && named->getDecl() == node);
      });
      // (`a->next = a->next->next` has no `n`; `n->next = n->next` is one.)
      if (sameSlot(assign->getLHS(), link))
        return;
      if (!through &&
          llvm::none_of(givesUp(*node, body), [&](const clang::Stmt *give) {
            return sources.isBeforeInTranslationUnit(assign->getEndLoc(),
                                                     give->getBeginLoc());
          }))
        return;
      add(node);
    });
    // (Where no link says it, and the local is no owner for another reason.)
    llvm::DenseSet<const clang::VarDecl *> nodes;
    forEachStatement(body, [&](const clang::Stmt *each) {
      const auto *equality = llvm::dyn_cast<clang::BinaryOperator>(each);
      if (equality == nullptr || !equality->isEqualityOp())
        return;
      const std::optional<Compared> same = comparedIn(*equality, body);
      if (!same || !borrows(same->node) || ownerLocals.contains(same->node) ||
          unlinked.contains(same->node))
        return;
      nodes.insert(same->node);
      equalities.try_emplace(equality, *same);
    });
    for (const clang::VarDecl *node : nodes)
      add(node);
  }

  /// Amendment 130: `children[i] == n`, by which a pointer that borrows is
  /// found to be the block of a place, where `body` then empties the place or
  /// gives `n` up.
  struct Compared {
    const clang::VarDecl *node = nullptr;
    /// The variable, as the comparison reads it, and the place, as it does.
    const clang::Expr *named = nullptr;
    const clang::Expr *slot = nullptr;
  };
  llvm::DenseMap<const clang::BinaryOperator *, Compared> equalities;
  /// Amendment 138: tests, and the local that holds no block where each is
  /// true (or false): the element that it was read from had been taken out.
  llvm::DenseMap<const clang::Expr *, std::pair<bool, const clang::VarDecl *>>
      removedTests;
  [[nodiscard]] std::optional<Compared>
  comparedIn(const clang::BinaryOperator &equality,
             const clang::Stmt *body) const {
    const clang::Expr *named = equality.getLHS();
    const clang::Expr *slot = equality.getRHS();
    if (variableOf(named->IgnoreParenCasts()) == nullptr)
      std::swap(named, slot);
    const clang::VarDecl *node = variableOf(named->IgnoreParenCasts());
    const clang::Expr *place = stripLoad(slot);
    if (node == nullptr || !place->getType()->isPointerType() ||
        !llvm::isa<clang::ArraySubscriptExpr, clang::MemberExpr,
                   clang::UnaryOperator>(place->IgnoreParens()) ||
        (!isOwnerType(place->getType()) && !placeOf(place).owner))
      return std::nullopt;
    const auto after = [&](const clang::Stmt *at) {
      return sources.isBeforeInTranslationUnit(equality.getEndLoc(),
                                               at->getBeginLoc());
    };
    bool ends = llvm::any_of(givesUp(*node, body), after);
    forEachStatement(body, [&](const clang::Stmt *each) {
      if (ends || !after(each))
        return;
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each))
        ends = assign->getOpcode() == clang::BO_Assign &&
               sameSlot(assign->getLHS(), place);
      else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each))
        ends = closesGap(*call, place);
    });
    return ends ? std::optional(
                      Compared{.node = node, .named = named, .slot = slot})
                : std::nullopt;
  }

  /// Whether the found local `variable` has its block when `by` runs: a
  /// statement of the list that `by` is in, or a part of one, cleared the place
  /// it was read from.
  [[nodiscard]] bool tookBefore(const clang::VarDecl &variable,
                                const clang::Stmt *by) const {
    const auto took = tookAt.find(&variable);
    if (took == tookAt.end())
      return false;
    const clang::CompoundStmt *list = statementOf(took->second).first;
    return list != nullptr && parents.getParent(took->second) == list &&
           within(list, by) &&
           sources.isBeforeInTranslationUnit(took->second->getEndLoc(),
                                             by->getBeginLoc());
  }

  /// The statements that give what `variable` holds to another owner.
  [[nodiscard]] llvm::SmallVector<const clang::Stmt *, 2>
  givesUp(const clang::VarDecl &variable, const clang::Stmt *body) const {
    llvm::SmallVector<const clang::Stmt *, 2> gives;
    const auto chosen = [&](const clang::Expr *value) {
      bool any = false;
      eachArm(*value, [&](const clang::Expr &arm) {
        any = any || reads(&arm, variable);
      });
      return any;
    };
    forEachStatement(body, [&](const clang::Stmt *each) {
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
          assign != nullptr && assign->getOpcode() == clang::BO_Assign) {
        const clang::VarDecl *into = localOf(assign->getLHS());
        // (`*slot`, `table[i]`: what the local points to says it.)
        if ((isOwnerType(assign->getLHS()->getType()) ||
             (into == nullptr && assign->getLHS()->getType()->isPointerType() &&
              placeOf(assign->getLHS()).owner) ||
             (into != nullptr && into != &variable &&
              ownerLocals.contains(into) &&
              (!foundLocals.contains(into) || tookBefore(*into, assign)))) &&
            chosen(assign->getRHS()))
          gives.push_back(assign);
      }
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each))
        for (unsigned i = 0; i < call->getNumArgs(); ++i)
          if (reads(call->getArg(i), variable) &&
              (effectOf(*call, i) == Effect::Release ||
               effectOf(*call, i) == Effect::Consume))
            gives.push_back(call);
      if (const auto *ret = llvm::dyn_cast<clang::ReturnStmt>(each);
          ret != nullptr && ret->getRetValue() != nullptr &&
          isOwnerType(function.getReturnType()) && chosen(ret->getRetValue()))
        gives.push_back(ret);
    });
    return gives;
  }

  /// The lvalue a load reads.
  [[nodiscard]] static const clang::Expr *stripLoad(const clang::Expr *value) {
    return value->IgnoreParenCasts();
  }

  /// Whether `value` is what `variable` holds.
  [[nodiscard]] static bool reads(const clang::Expr *value,
                                  const clang::VarDecl &variable) {
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(stripLoad(value));
    return named != nullptr && named->getDecl() == &variable;
  }

  /// The field `next` of `cur->next`, for the local `cur`.
  [[nodiscard]] static const clang::FieldDecl *
  linkOf(const clang::Expr *value, const clang::VarDecl &variable) {
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(stripLoad(value));
    return member != nullptr && member->isArrow() &&
                   reads(member->getBase(), variable)
               ? llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl())
               : nullptr;
  }

  /// The statement after the one `by` is part of, past those that only set
  /// a number or a plain pointer in a struct (`l->count++; n->prev = p;`).
  [[nodiscard]] const clang::Stmt *storeAfter(const clang::Stmt *by) const {
    const auto [compound, statement] = statementOf(by);
    if (compound == nullptr || !llvm::isa<clang::Expr>(statement))
      return nullptr;
    const auto quiet = [&](const clang::Stmt *each) {
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
      const auto *step = llvm::dyn_cast<clang::UnaryOperator>(each);
      const clang::Expr *target = nullptr;
      if (assign != nullptr && assign->isAssignmentOp())
        target = assign->getLHS();
      else if (step != nullptr && step->isIncrementDecrementOp())
        target = step->getSubExpr();
      if (target == nullptr ||
          (!target->getType()->isArithmeticType() &&
           (!target->getType()->isPointerType() ||
            isOwnerType(target->getType()) ||
            !llvm::isa<clang::MemberExpr>(target->IgnoreParenImpCasts()))))
        return false;
      bool plain = true;
      forEachStatement(each, [&](const clang::Stmt *inner) {
        plain = plain && !llvm::isa<clang::CallExpr>(inner);
        if (const auto *other = llvm::dyn_cast<clang::BinaryOperator>(inner);
            other != nullptr && other != assign)
          plain = plain && !other->isAssignmentOp();
      });
      return plain;
    };
    const auto *it = llvm::find(compound->body(), statement);
    if (it == compound->body_end())
      return nullptr;
    for (++it; it != compound->body_end(); ++it)
      if (!quiet(*it))
        return *it;
    return nullptr;
  }

  [[nodiscard]] static bool within(const clang::Stmt *statement,
                                   const clang::Stmt *part) {
    bool found = false;
    if (statement != nullptr)
      forEachStatement(statement, [&](const clang::Stmt *each) {
        found = found || each == part;
      });
    return found;
  }

  /// Amendment 21: the local structs whose `WEAVEC_BORROWED` fields the flow
  /// follows.
  void findViews(const clang::Stmt *body) {
    forEachStatement(body, [&](const clang::Stmt *statement) {
      if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(statement))
        for (const clang::Decl *decl : declaration->decls())
          if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(decl);
              variable != nullptr && variable->hasLocalStorage() &&
              !variable->getType()->isPointerType() &&
              isViewType(variable->getType()))
            viewLocals.insert(variable);
    });
  }

  void noteIndexed(const clang::Expr *pointer) {
    const clang::Expr *base = pointer->IgnoreParenCasts();
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(base))
      indexed.insert(reference->getDecl());
    else if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(base))
      indexed.insert(member->getMemberDecl());
  }

  /// Amendment 104: whether a function of the file indexes the member
  /// `declared`: `clear(l); free(l->items);`, where only `clear` does.
  [[nodiscard]] bool indexedInFile(const clang::ValueDecl &declared) const {
    if (!llvm::isa<clang::FieldDecl>(declared))
      return false;
    if (!summaries.indexed) {
      summaries.indexed.emplace();
      for (const clang::Decl *each : ast.getTranslationUnitDecl()->decls())
        if (const auto *of = llvm::dyn_cast<clang::FunctionDecl>(each);
            of != nullptr && of->isThisDeclarationADefinition() &&
            !sources.isInSystemHeader(of->getLocation()))
          forEachStatement(of->getBody(), [&](const clang::Stmt *inner) {
            const auto *subscript =
                llvm::dyn_cast<clang::ArraySubscriptExpr>(inner);
            const auto *member =
                subscript == nullptr
                    ? nullptr
                    : llvm::dyn_cast<clang::MemberExpr>(
                          subscript->getBase()->IgnoreParenCasts());
            if (member != nullptr)
              summaries.indexed->insert(member->getMemberDecl());
          });
    }
    return summaries.indexed->contains(&declared);
  }

  /// Whether the block an owner holds is an array: its declaration counts
  /// it, or the function indexes it.
  [[nodiscard]] bool holdsArray(const Located &owner) const {
    const clang::ValueDecl *declared = owner.place.root;
    if (!owner.place.path.empty()) {
      const std::uintptr_t last = owner.place.path.back();
      declared =
          last == StepDeref || last == StepIndex ? nullptr : fieldOf(last);
    }
    if (declared != nullptr &&
        (indexed.contains(declared) || indexedInFile(*declared)))
      return true;
    return llvm::any_of(annotationsOf(owner.type, ast),
                        [](const TypeAnnotation &annotation) {
                          return annotation.name == CountedByAnnotation ||
                                 annotation.name == CountedByOrNullAnnotation ||
                                 annotation.name == SizedByAnnotation ||
                                 annotation.name == SizedByOrNullAnnotation ||
                                 annotation.name == EndedByAnnotation;
                        });
  }

  /// `c ? &a->p : &b->q` is on a path when both arms are.
  [[nodiscard]] bool onPathExpr(const clang::Expr *expression) const {
    if (const auto *conditional =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(
                stripCasts(expression)))
      return onPathExpr(conditional->getTrueExpr()) &&
             onPathExpr(conditional->getFalseExpr());
    const Value value = classify(expression);
    // What a call returns through a `lifetimebound` parameter is below its
    // argument (amendment 9), kept in a local or not.
    if (value.kind == Value::Kind::Other && value.call != nullptr &&
        value.call->getDirectCallee() != nullptr) {
      bool bound = false;
      for (unsigned i = 0; i < value.call->getNumArgs(); ++i)
        if (resultBelow(*value.call, i)) {
          const clang::Expr *argument = value.call->getArg(i);
          const clang::QualType given =
              argument->IgnoreParenImpCasts()->getType();
          if (!onPathExpr(argument) ||
              (given->isPointerType() &&
               given->getPointeeType().isConstQualified()))
            return false;
          bound = true;
        }
      return bound;
    }
    return onPath(value);
  }

  [[nodiscard]] bool onPath(const Value &value) const {
    switch (value.kind) {
    case Value::Kind::Null:
      return true;
    case Value::Kind::Load:
    case Value::Kind::Address: {
      const Located &place = value.place;
      if (place.barrier != Barrier::None)
        return false;
      if (place.place.path.empty() && !place.place.root->hasLocalStorage())
        return false;
      if (value.kind == Value::Kind::Load && !place.owner &&
          !place.place.path.empty())
        return false;
      return true;
    }
    case Value::Kind::Arithmetic: {
      Value inner;
      inner.kind = value.inner;
      inner.place = value.place;
      return onPath(inner);
    }
    default:
      return false;
    }
  }

  //===--------------------------------------------------------------------===//
  // States
  //===--------------------------------------------------------------------===//

  /// Whether `place` is below a pointer that holds no block here: a null
  /// owner or parameter, or an owner whose block was given up. It names no
  /// memory on this path.
  [[nodiscard]] static bool nowhere(const Flow &flow, const Place &place) {
    if (!place.path.empty() && place.path.front() == StepDeref &&
        flow.nulls.contains(place.root))
      return true;
    Place holder{.root = place.root};
    for (const std::uintptr_t step : place.path) {
      if (step == StepDeref)
        if (const auto found = flow.owners.find(holder);
            found != flow.owners.end() && found->second.bits != 0 &&
            (found->second.bits & (StateHolds | StatePending)) == 0)
          return true;
      holder.path.push_back(step);
    }
    return false;
  }

  /// The state of a named owner place the flow has not recorded.
  [[nodiscard]] OwnerState absent(const Flow &flow, const Place &place) const {
    OwnerState state;
    if (place.path.empty()) {
      // A local before its declaration; a parameter is recorded at entry.
      state.bits = StateNull;
      if (llvm::isa<clang::ParmVarDecl>(place.root))
        state.bits = StateHolds | StateNull;
      if (unlinked.contains(place.root) &&
          llvm::isa<clang::ParmVarDecl>(place.root)) {
        state.bits = StateMoved;
        state.how = How::Lent;
      }
      return state;
    }
    if (nowhere(flow, place)) {
      state.bits = StateNull;
      return state;
    }
    // The owner (or the local) whose bytes hold the place.
    std::size_t container = 0;
    for (std::size_t i = place.path.size(); i-- > 0;)
      if (place.path[i] == StepDeref || place.path[i] == StepIndex) {
        container = i;
        break;
      }
    Place holder{
        .root = place.root,
        .path = {place.path.begin(),
                 place.path.begin() + static_cast<std::ptrdiff_t>(container)}};
    bool fresh = false;
    if (container == 0 && place.path[0] != StepDeref &&
        place.path[0] != StepIndex) {
      // A field of a local struct: zeroed, unless it was copied from
      // somewhere (recorded at its root); a parameter's is the caller's.
      const auto found = flow.owners.find(Place{.root = place.root});
      fresh = llvm::isa<clang::ParmVarDecl>(place.root)
                  ? false
                  : (found == flow.owners.end() || found->second.fresh);
    } else {
      const auto found = flow.owners.find(holder);
      fresh = found != flow.owners.end() ? found->second.fresh
                                         : absent(flow, holder).fresh;
    }
    state.bits = fresh ? StateNull : (StateHolds | StateNull);
    return state;
  }

  [[nodiscard]] OwnerState stateOf(const Flow &flow, const Place &place) const {
    const auto found = flow.owners.find(place);
    return found != flow.owners.end() ? found->second : absent(flow, place);
  }

  /// What is known of the owners below `from`, as places below `to`.
  [[nodiscard]] static std::map<Place, OwnerState>
  statesBelow(const Flow &flow, const Place &from, const Place &to) {
    std::map<Place, OwnerState> below;
    for (const auto &[place, state] : flow.owners)
      if (from.covers(place) && !(place == from)) {
        Place moved = to;
        moved.path.append(place.path.begin() +
                              static_cast<std::ptrdiff_t>(from.path.size()),
                          place.path.end());
        below.emplace(std::move(moved), state);
      }
    return below;
  }

  static void eraseBelow(Flow &flow, const Place &place) {
    for (auto it = flow.owners.begin(); it != flow.owners.end();)
      if (place.covers(it->first) && !(it->first == place))
        it = flow.owners.erase(it);
      else
        ++it;
  }

  //===--------------------------------------------------------------------===//
  // Borrows (§5)
  //===--------------------------------------------------------------------===//

  static void endBorrow(BorrowState &borrow, How how, const clang::Stmt *by,
                        const Place &at) {
    if (borrow.ended)
      return;
    borrow.ended = true;
    borrow.how = how;
    borrow.endedBy = by;
    borrow.endedAt = at;
    borrow.target.reset();
    borrow.answers.reset();
  }

  /// §5 rule 1: an owner the function names was moved, released or
  /// replaced.
  static void endBelow(Flow &flow, const Place &place, How how,
                       const clang::Stmt *by) {
    eachBorrow(flow,
               [&](const clang::VarDecl *, const Place *, BorrowState &borrow) {
                 for (const Anchor &anchor : borrow.anchors)
                   if (place.covers(anchor.place) ||
                       (anchor.below && anchor.place.covers(place)) ||
                       (borrow.walks && place.covers(*borrow.walks))) {
                     endBorrow(borrow, how, by, place);
                     break;
                   }
               });
  }

  /// Every borrow the flow follows: a borrow local's, and a local struct's
  /// field's (with its place).
  static void eachBorrow(Flow &flow,
                         llvm::function_ref<void(const clang::VarDecl *,
                                                 const Place *, BorrowState &)>
                             visit) {
    for (auto &[variable, borrow] : flow.borrows)
      visit(variable, nullptr, borrow);
    for (auto &[place, borrow] : flow.views)
      visit(place.root, &place, borrow);
  }

  /// Something a borrow points to, by its path below a place.
  struct Anchored {
    const clang::VarDecl *variable = nullptr;
    std::optional<Place> view;
    Anchor anchor;
  };

  /// Takes from the borrows that have not ended what they point to at or
  /// below `place`.
  static llvm::SmallVector<Anchored, 2> detach(Flow &flow, const Place &place) {
    llvm::SmallVector<Anchored, 2> detached;
    eachBorrow(flow, [&](const clang::VarDecl *variable, const Place *view,
                         BorrowState &borrow) {
      if (borrow.ended)
        return;
      llvm::erase_if(borrow.anchors, [&](const Anchor &anchor) {
        if (!place.covers(anchor.place))
          return false;
        Anchored follower{.variable = variable,
                          .view = view != nullptr ? std::optional<Place>(*view)
                                                  : std::nullopt,
                          .anchor = anchor};
        follower.anchor.place.root = nullptr;
        follower.anchor.place.path.erase(
            follower.anchor.place.path.begin(),
            follower.anchor.place.path.begin() +
                static_cast<std::ptrdiff_t>(place.path.size()));
        detached.push_back(std::move(follower));
        borrow.target.reset();
        borrow.walks.reset();
        // (The block has another owner than the place it was read from.)
        borrow.slot.reset();
        borrow.element.reset();
        borrow.behind = {};
        return true;
      });
    });
    return detached;
  }

  /// Whether a place is reached from its variable through owners alone: it is
  /// the same place until one of them, or the variable, changes.
  /// `elements`: or through elements of arrays. `known`: or a pointer to the
  /// variable, which a call may have.
  [[nodiscard]] bool throughOwners(const Place &place, bool elements = false,
                                   bool known = true) const {
    if (place.root == nullptr || !place.root->hasLocalStorage() ||
        (known && addressed.contains(place.root)))
      return false;
    clang::QualType type = place.root->getType();
    bool first = true;
    bool pointed = false;
    for (const std::uintptr_t step : place.path) {
      const bool behind = std::exchange(pointed, step == StepDeref);
      // (An element of what a pointer points to: `w->entries[i]`.)
      if (step == StepIndex && behind) {
        if (!elements)
          return false;
        continue;
      }
      if (step == StepIndex) {
        const auto *array = ast.getAsArrayType(type);
        if (!elements || (array == nullptr && !type->isPointerType()))
          return false;
        type =
            array != nullptr ? array->getElementType() : type->getPointeeType();
        first = false;
        continue;
      }
      if (step != StepDeref) {
        type = fieldOf(step)->getType();
        first = false;
        continue;
      }
      if (!type->isPointerType() || (!first && !isOwnerType(type)))
        return false;
      type = type->getPointeeType();
      first = false;
    }
    return true;
  }

  /// Whether two places that owners lead to are in different fields of one
  /// struct: what one owns is not below the other.
  [[nodiscard]] bool apart(const Place &a, const Place &b) const {
    if (a.root != b.root || !throughOwners(a) || !throughOwners(b))
      return false;
    const auto [x, y] = std::ranges::mismatch(a.path, b.path);
    return x != a.path.end() && y != b.path.end() && *x != StepDeref &&
           *y != StepDeref && !fieldOf(*x)->getParent()->isUnion();
  }

  /// The variable has another value: a place read through it is another.
  /// `below`: only of the places below what `variable` held.
  static void forgetFrom(Flow &flow, const clang::VarDecl *variable,
                         bool below = false) {
    const auto gone = [&](const Place &place) {
      return place.root == variable && !(below && place.path.empty());
    };
    eachBorrow(flow,
               [&](const clang::VarDecl *, const Place *, BorrowState &borrow) {
                 if (borrow.from && borrow.from->root == variable)
                   borrow.from.reset();
                 if (!below && borrow.after == variable)
                   borrow.after = nullptr;
                 if (!below)
                   llvm::erase(borrow.above, variable);
                 if (borrow.walks && gone(*borrow.walks))
                   borrow.walks.reset();
                 if (borrow.slot && gone(borrow.slot->place))
                   borrow.slot.reset();
                 if (borrow.element && gone(borrow.element->place))
                   borrow.element.reset();
                 if (gone(borrow.behind.head.place))
                   borrow.behind = {};
               });
  }

  /// Whether a block that the owners in a `type` lead to may hold a `record`.
  [[nodiscard]] bool leadsTo(clang::QualType type,
                             const clang::RecordDecl *record) const {
    // What to look at, and whether it stands in such a block.
    std::set<std::pair<const clang::RecordDecl *, bool>> seen;
    llvm::SmallVector<std::pair<clang::QualType, bool>, 8> left = {
        {type, false}};
    while (!left.empty()) {
      const auto [next, block] = left.pop_back_val();
      if (const auto *array = ast.getAsArrayType(next)) {
        left.emplace_back(array->getElementType(), block);
        continue;
      }
      if (isOwnerType(next))
        left.emplace_back(next->getPointeeType(), true);
      if (block && (next->isVoidType() || next->isIncompleteType()))
        return true;
      const clang::RecordDecl *found = next->getAsRecordDecl();
      if (found == nullptr)
        continue;
      found = llvm::cast<clang::RecordDecl>(found->getCanonicalDecl());
      if (block && found == record)
        return true;
      if (found->getDefinition() != nullptr &&
          seen.emplace(found, block).second)
        for (const clang::FieldDecl *field : found->getDefinition()->fields())
          left.emplace_back(field->getType(), block);
    }
    return false;
  }

  /// Amendment 80: the element that `read` names, by local variables that
  /// nothing else changes.
  [[nodiscard]] std::optional<Slot> elementSlot(const Place &place,
                                                const clang::Expr *read) const {
    while (const auto *cast = llvm::dyn_cast<clang::CastExpr>(read))
      read = cast->getSubExpr()->IgnoreParens();
    const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(read);
    if (subscript == nullptr || !throughOwners(place, /*elements=*/true) ||
        subscript->HasSideEffects(ast))
      return std::nullopt;
    bool steady = true;
    forEachStatement(subscript, [&](const clang::Stmt *each) {
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(each);
      const auto *variable =
          named == nullptr ? nullptr
                           : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
      steady = steady &&
               (variable == nullptr ||
                (variable->hasLocalStorage() && !addressed.contains(variable)));
    });
    // (A member that says which element is one that a call may change.)
    forEachStatement(subscript, [&](const clang::Stmt *each) {
      if (const auto *inner = llvm::dyn_cast<clang::ArraySubscriptExpr>(each))
        forEachStatement(inner->getIdx(), [&](const clang::Stmt *index) {
          steady = steady && !llvm::isa<clang::MemberExpr, clang::CallExpr,
                                        clang::ArraySubscriptExpr>(index);
        });
    });
    if (!steady)
      return std::nullopt;
    return Slot{.place = place, .written = subscript};
  }

  [[nodiscard]] static bool mentions(const clang::Stmt *in,
                                     const clang::VarDecl &variable) {
    bool found = false;
    forEachStatement(in, [&](const clang::Stmt *each) {
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(each);
      found = found || (named != nullptr && named->getDecl() == &variable);
    });
    return found;
  }

  /// Whether `a` and `b` are two elements of one array, as written: `a[i]`
  /// and `a[i + 1]`.
  [[nodiscard]] bool otherElement(const clang::Expr *a,
                                  const clang::Expr *b) const {
    const auto *first = llvm::dyn_cast<clang::ArraySubscriptExpr>(stripLoad(a));
    const auto *second =
        llvm::dyn_cast<clang::ArraySubscriptExpr>(stripLoad(b));
    if (first == nullptr || second == nullptr ||
        !sameSlot(first->getBase(), second->getBase()) ||
        second->HasSideEffects(ast) || narrows(first->getIdx()) ||
        narrows(second->getIdx()))
      return false;
    Linear one;
    Linear other;
    if (!addLinear(one, first->getIdx(), 1) ||
        !addLinear(other, second->getIdx(), 1))
      return false;
    const Linear between = less(one, other);
    // (`i + 0xffffffffu + 1u` is `i`: an index of 32 bits wraps.)
    constexpr std::int64_t Most = std::numeric_limits<std::int32_t>::max();
    return between.terms.empty() && between.constant != 0 &&
           between.constant <= Most && between.constant >= -Most;
  }

  /// Amendment 80: whether `borrow` points to the block of an element other
  /// than `element`, which is given up, or than the one that the block
  /// `located` is in was read from: no block is below two of them.
  [[nodiscard]] bool inAnother(const Flow &flow, const BorrowState &borrow,
                               const Located &located,
                               const clang::Expr *element) const {
    if (!borrow.element)
      return false;
    if (element != nullptr && otherElement(borrow.element->written, element))
      return true;
    return llvm::any_of(located.through, [&](const clang::VarDecl *via) {
      const auto found = flow.borrows.find(via);
      return found != flow.borrows.end() && !found->second.ended &&
             found->second.element &&
             otherElement(borrow.element->written,
                          found->second.element->written);
    });
  }

  /// An element was moved within its array: which one holds what is not known.
  static void forgetElements(Flow &flow) {
    eachBorrow(flow, [](const clang::VarDecl *, const Place *,
                        BorrowState &borrow) { borrow.element.reset(); });
  }
  /// Something else than the places of `Slot::apart` may have changed them.
  /// `all`: every slot, for a change through a reference.
  static void forgetReferred(Flow &flow, bool all = false) {
    eachBorrow(flow,
               [&](const clang::VarDecl *, const Place *, BorrowState &borrow) {
                 if (borrow.slot && (all || !borrow.slot->apart))
                   borrow.slot.reset();
               });
  }

  /// Whether `call` is given, to change, what may lead to an array of owners
  /// (`qsort(v->items, …)`, `rotate(v)`): each may hold another block then.
  [[nodiscard]] bool mayReorder(const clang::CallExpr &call) const {
    return llvm::any_of(llvm::seq(call.getNumArgs()),
                        [&](unsigned i) { return mayReorder(call, i); });
  }
  [[nodiscard]] bool mayReorder(const clang::CallExpr &call, unsigned i) const {
    const Effect effect = effectOf(call, i);
    if (effect == Effect::Release || effect == Effect::Consume)
      return false;
    const clang::QualType type =
        call.getArg(i)->IgnoreParenImpCasts()->getType();
    const clang::QualType given = call.getArg(i)->getType();
    if (!given->isPointerType() || given->getPointeeType().isConstQualified())
      return false;
    clang::QualType pointee = type->getPointeeType();
    if (type->isArrayType())
      pointee = ast.getAsArrayType(type)->getElementType();
    // (The bytes of a string lead to none.)
    return pointee.isNull() || pointee->isRecordType() ||
           pointee->isPointerType() || pointee->isVoidType() ||
           pointee->isArrayType();
  }
  /// Amendment 130: after `call`, the element that a local borrows the block
  /// of may hold another, unless the call was only given that block (`remove(
  /// next, key);`): what a block owns is below the array.
  void forgetSlots(Flow &flow, const clang::CallExpr &call) const {
    eachBorrow(flow, [&](const clang::VarDecl *variable, const Place *,
                         BorrowState &borrow) {
      if (borrow.slot && borrow.slot->written != nullptr &&
          llvm::any_of(llvm::seq(call.getNumArgs()), [&](unsigned i) {
            return mayReorder(call, i) &&
                   variableOf(call.getArg(i)->IgnoreParenCasts()) != variable;
          }))
        borrow.slot.reset();
    });
  }

  /// The same of the array that `moved`, an element, is in. An array below a
  /// block that an element of another owns is not that one, nor is another
  /// member that is one itself.
  void forgetElements(Flow &flow, const Located &located,
                      const clang::Expr *moved) const {
    const auto *element =
        llvm::dyn_cast<clang::ArraySubscriptExpr>(stripLoad(moved));
    const clang::Expr *base =
        element == nullptr ? nullptr : element->getBase()->IgnoreParenCasts();
    const auto arrayOf = [&](const BorrowState &borrow) {
      return llvm::cast<clang::ArraySubscriptExpr>(
                 stripCasts(borrow.element->written))
          ->getBase()
          ->IgnoreParenCasts();
    };
    llvm::SmallVector<const clang::Expr *, 2> above;
    for (const clang::VarDecl *via : located.through)
      if (const auto found = flow.borrows.find(via);
          found != flow.borrows.end() && !found->second.ended &&
          found->second.element)
        above.push_back(arrayOf(found->second));
    eachBorrow(
        flow, [&](const clang::VarDecl *, const Place *, BorrowState &borrow) {
          if (!borrow.element)
            return;
          const clang::Expr *array = arrayOf(borrow);
          const auto *one = llvm::dyn_cast<clang::MemberExpr>(array);
          const auto *other = llvm::dyn_cast_or_null<clang::MemberExpr>(base);
          if (llvm::any_of(above,
                           [&](const clang::Expr *each) {
                             return sameSlot(each, array);
                           }) ||
              (one != nullptr && other != nullptr &&
               one->getMemberDecl() != other->getMemberDecl() &&
               other->getType()->isArrayType()))
            return;
          borrow.element.reset();
        });
  }

  /// §5 rule 2: an owner the function does not name exactly: every borrow
  /// below the same root ends but those it was reached through, and those to
  /// a struct with owners that no block it leads to holds: `struct entry *e =
  /// m->entries;` stays as `e[i] = e[j]` moves an entry's strings.
  /// `element`: the expression, if it is an element of an array. What is read
  /// from another one stays (amendment 80).
  void endUnnamed(Flow &flow, const Located &located, How how,
                  const clang::Stmt *by, const clang::Expr *element = nullptr) {
    llvm::SmallVector<const clang::VarDecl *, 4> roots{located.place.root};
    for (const clang::VarDecl *via : located.through)
      if (const auto found = flow.borrows.find(via);
          found != flow.borrows.end())
        for (const clang::VarDecl *root : found->second.roots)
          addUnique(roots, root);
    // Amendment 22: what it changes is below a place that owns the block it
    // is in, where all it was reached through is known by one.
    const bool known = !located.through.empty() || located.storage.has_value();
    const llvm::SmallVector<Anchor, 2> region = regionOf(flow, located);
    const bool bounded =
        known && !region.empty() &&
        llvm::all_of(located.through, [&](const clang::VarDecl *via) {
          const auto found = flow.borrows.find(via);
          return found != flow.borrows.end() && !found->second.isLoose() &&
                 !found->second.anchors.empty();
        });
    const auto above = flow.holders.find(located.place.root);
    const clang::VarDecl *holder =
        above != flow.holders.end() && !located.place.path.empty() &&
                located.place.path.front() == StepDeref
            ? above->second
            : nullptr;
    eachBorrow(flow, [&](const clang::VarDecl *variable, const Place *view,
                         BorrowState &borrow) {
      if (llvm::is_contained(located.through, variable) ||
          (view == nullptr && holder == variable) ||
          (borrow.from && apart(*borrow.from, located.place)) ||
          (borrow.walks && apart(*borrow.walks, located.place)) ||
          inAnother(flow, borrow, located, element))
        return;
      if (const clang::RecordDecl *record =
              view != nullptr || !variable->getType()->isPointerType()
                  ? nullptr
                  : variable->getType()->getPointeeType()->getAsRecordDecl();
          record != nullptr &&
          holdsOwners(variable->getType()->getPointeeType()) &&
          !leadsTo(located.type,
                   llvm::cast<clang::RecordDecl>(record->getCanonicalDecl())))
        return;
      if (bounded && !borrow.isLoose()) {
        for (const Anchor &anchor : borrow.anchors)
          if (llvm::any_of(region, [&](const Anchor &changed) {
                return changed.place.covers(anchor.place) ||
                       (anchor.below && anchor.place.covers(changed.place));
              })) {
            endBorrow(borrow, how, by, located.place);
            return;
          }
        return;
      }
      const bool hit = llvm::any_of(borrow.roots,
                                    [&](const clang::VarDecl *root) {
                                      return llvm::is_contained(roots, root);
                                    }) ||
                       llvm::any_of(borrow.anchors, [&](const Anchor &anchor) {
                         return llvm::is_contained(roots, anchor.place.root);
                       });
      if (hit)
        endBorrow(borrow, how, by, located.place);
    });
  }

  /// The function gives up owners at `located`, which it does not name: the
  /// array that holds them, or what the borrow it went through points below.
  static void noteEmptied(Flow &flow, const Located &located) {
    if (located.storage && !located.storage->below) {
      flow.emptied.insert(located.storage->place);
      return;
    }
    const auto via = located.storageVia != nullptr
                         ? flow.borrows.find(located.storageVia)
                         : flow.borrows.end();
    if (via == flow.borrows.end()) {
      flow.emptied.insert(Place{.root = located.place.root});
      return;
    }
    for (const Anchor &anchor : via->second.anchors)
      flow.emptied.insert(anchor.place);
    if (via->second.anchors.empty())
      for (const clang::VarDecl *root : via->second.roots)
        flow.emptied.insert(Place{.root = root});
  }

  /// Whether the elements of the array `owner` holds, or some of them, were
  /// given up: a loop's, whose count the flow does not follow.
  [[nodiscard]] static bool wasEmptied(const Flow &flow, const Place &owner) {
    return llvm::any_of(flow.emptied, [&](const Place &place) {
      return place.covers(owner) || owner.covers(place);
    });
  }

  /// Where a pointer the function does not name exactly points: a borrow's
  /// anchors, or its roots if it has none; an unnamed place's region.
  [[nodiscard]] llvm::SmallVector<Anchor, 2>
  anchorsOf(const Flow &flow, const Value &value) const {
    llvm::SmallVector<Anchor, 2> anchors;
    if (value.kind == Value::Kind::Arithmetic) {
      Value inner;
      inner.kind = value.inner;
      inner.place = value.place;
      return anchorsOf(flow, inner);
    }
    const bool borrow = value.kind == Value::Kind::Load &&
                        value.place.place.path.empty() &&
                        borrows(value.place.place.root);
    if ((value.kind != Value::Kind::Load &&
         value.kind != Value::Kind::Address) ||
        (value.place.named && !borrow) || !value.place.known)
      return anchors;
    if (!borrow)
      return value.kind == Value::Kind::Address || value.place.owner
                 ? regionOf(flow, value.place)
                 : anchors;
    const auto found = flow.borrows.find(value.place.place.root);
    if (found == flow.borrows.end())
      return anchors;
    anchors.append(found->second.anchors.begin(), found->second.anchors.end());
    if (anchors.empty())
      for (const clang::VarDecl *root : found->second.roots)
        anchors.push_back({.place = Place{.root = root}, .below = true});
    return anchors;
  }

  /// Amendment 103: for an element, or something in one, that owners lead to
  /// (`w->entries[i]`), the array; for another place, its variable.
  [[nodiscard]] Place elementsOf(const Place &place) const {
    return throughOwners(place, /*elements=*/true) &&
                   llvm::is_contained(place.path, StepIndex)
               ? arrayOf(place)
               : Place{.root = place.root};
  }

  /// The values `expression` may have: its own, or those of the arms of a
  /// `?:`.
  static void eachArm(const clang::Expr &expression,
                      llvm::function_ref<void(const clang::Expr &)> visit) {
    const auto *conditional =
        llvm::dyn_cast<clang::AbstractConditionalOperator>(
            stripCasts(&expression));
    if (conditional == nullptr) {
      visit(expression);
      return;
    }
    const auto *elvis =
        llvm::dyn_cast<clang::BinaryConditionalOperator>(conditional);
    eachArm(elvis != nullptr ? *elvis->getCommon()
                             : *conditional->getTrueExpr(),
            visit);
    eachArm(*conditional->getFalseExpr(), visit);
  }

  /// Where a pointer argument can reach: the places at or below which a
  /// callee given it can change owners.
  [[nodiscard]] llvm::SmallVector<Anchor, 2> reachOf(const Flow &flow,
                                                     const Value &value) const {
    llvm::SmallVector<Anchor, 2> reach;
    switch (value.kind) {
    case Value::Kind::Load: {
      const Located &place = value.place;
      if (place.place.path.empty() && borrows(place.place.root)) {
        if (const auto found = flow.borrows.find(place.place.root);
            found != flow.borrows.end()) {
          for (const Anchor &anchor : found->second.anchors)
            reach.push_back({.place = anchor.place, .below = true});
          // (Amendment 103: the anchors say where below the others.)
          for (const clang::VarDecl *root : found->second.roots)
            if (found->second.isVague(root))
              reach.push_back({.place = found->second.part &&
                                                found->second.part->root == root
                                            ? *found->second.part
                                            : Place{.root = root},
                               .below = true});
        }
        return reach;
      }
      if (place.barrier != Barrier::None || !place.known)
        return reach;
      reach.push_back({.place = place.named ? place.place.with(StepDeref)
                                            : Place{.root = place.place.root},
                       .below = true});
      return reach;
    }
    case Value::Kind::Address:
      if (value.place.known && value.place.barrier == Barrier::None)
        reach.push_back({.place = value.place.named
                                      ? value.place.place
                                      : elementsOf(value.place.place),
                         .below = true});
      return reach;
    case Value::Kind::Arithmetic: {
      Value inner;
      inner.kind = value.inner;
      inner.place = value.place;
      return reachOf(flow, inner);
    }
    case Value::Kind::Other:
      // (What it returns is below an argument, or an owner there.)
      for (unsigned i = 0;
           value.call != nullptr && i < value.call->getNumArgs(); ++i)
        if (resultBelow(*value.call, i))
          eachArm(*value.call->getArg(i), [&](const clang::Expr &arm) {
            for (const Anchor &each : reachOf(flow, classify(&arm)))
              addUnique(reach, Anchor{.place = each.place, .below = true});
          });
      return reach;
    default:
      return reach;
    }
  }

  [[nodiscard]] static bool overlaps(llvm::ArrayRef<Anchor> a,
                                     llvm::ArrayRef<Anchor> b) {
    for (const Anchor &x : a)
      for (const Anchor &y : b)
        if (x.place.covers(y.place) || y.place.covers(x.place))
          return true;
    return false;
  }

  /// Amendment 73: where a cursor that is given `value`, which is `source`,
  /// walks on from: where the local that it was reached through does (`t =
  /// *link;`, `link = &t->next;`), or the owner that it names.
  [[nodiscard]] std::optional<Place>
  walksFrom(const Flow &flow, const Value &value,
            const clang::Expr *source) const {
    const Located &place = value.place;
    if ((value.kind != Value::Kind::Load &&
         value.kind != Value::Kind::Address) ||
        !place.owner || !throughOwners(place.place))
      return std::nullopt;
    const clang::Expr *written = stripCasts(source);
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(written);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf)
      written = address->getSubExpr();
    const Place at = writtenPlace(stripLoad(written));
    if (const auto via = flow.borrows.find(at.root);
        via != flow.borrows.end() && !via->second.ended && !via->second.gone &&
        via->second.walks && throughOwners(at))
      return via->second.walks;
    return place.named ? std::optional<Place>(place.place) : std::nullopt;
  }

  /// §5: the borrow a value gives the local `variable`.
  /// Amendment 141: `n`, where `expression`, which `variable` is given, is an
  /// owner in what it points to: `n->next`, `n->links.next`.
  [[nodiscard]] const clang::VarDecl *
  readAfter(const clang::Expr *expression,
            const clang::VarDecl &variable) const {
    const auto *load = llvm::dyn_cast<clang::CastExpr>(stripCasts(expression));
    if (load == nullptr || load->getCastKind() != clang::CK_LValueToRValue)
      return nullptr;
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(load->getSubExpr()->IgnoreParens());
    if (member == nullptr || !isOwnerType(member->getType()))
      return nullptr;
    while (!member->isArrow()) {
      member =
          llvm::dyn_cast<clang::MemberExpr>(member->getBase()->IgnoreParens());
      if (member == nullptr)
        return nullptr;
    }
    const clang::VarDecl *of =
        variableOf(member->getBase()->IgnoreParenImpCasts());
    return of != nullptr && of != &variable && of->hasLocalStorage() &&
                   !addressed.contains(of)
               ? of
               : nullptr;
  }

  [[nodiscard]] BorrowState borrowOf(const Flow &flow,
                                     const clang::Expr *expression,
                                     const clang::VarDecl &variable) const {
    BorrowState borrow = borrowOf(flow, expression);
    borrow.target.reset();
    borrow.slot.reset();
    borrow.behind = {};
    borrow.given = false;
    const Value value = classify(expression);
    if (value.kind == Value::Kind::Load && value.place.owner &&
        !value.place.named)
      borrow.element = elementSlot(value.place.place, stripCasts(expression));
    if (value.kind == Value::Kind::Load && value.place.owner &&
        !value.place.named && value.place.place.root != &variable &&
        throughOwners(value.place.place))
      borrow.from = value.place.place;
    borrow.after = readAfter(expression, variable);
    borrow.walks = walksFrom(flow, value, expression);
    borrow.above = aboveResult(flow, value, variable);
    if (const Place &at = value.place.place;
        value.kind == Value::Kind::Address && value.place.known &&
        value.place.barrier == Barrier::None &&
        llvm::is_contained(at.path, StepIndex) &&
        !llvm::is_contained(at.path, StepDeref))
      borrow.part = arrayOf(at);
    if (borrow.ended || addressed.contains(&variable) ||
        (value.kind != Value::Kind::Load && value.kind != Value::Kind::Address))
      return borrow;
    Located target = pointeeOf(expression);
    const clang::QualType type = variable.getType()->getPointeeType();
    // (Two views of one place would name its members in two ways, and a
    // pointer whose address is taken may point elsewhere after any call.)
    if (!target.known ||
        (target.place.root != nullptr &&
         target.place.root->getType()->isPointerType() &&
         addressed.contains(target.place.root)) ||
        !target.named || target.type.isNull() || target.type->isArrayType() ||
        (!clang::ASTContext::hasSameUnqualifiedType(
             target.type.getCanonicalType(), type.getCanonicalType()) &&
         (value.kind != Value::Kind::Load || !value.place.place.path.empty() ||
          !renamed.contains(value.place.place.root))))
      return borrow;
    target.type = type;
    borrow.target = std::move(target);
    return borrow;
  }

  /// Amendment 102: the locals at or above whose block the result of a
  /// function of the file is, given to `variable`; or what is read below one
  /// (amendment 124: `inner = outer->child;`).
  [[nodiscard]] llvm::SmallVector<const clang::VarDecl *, 2>
  aboveResult(const Flow &flow, const Value &value,
              const clang::VarDecl &variable) const {
    const clang::VarDecl *given = nullptr;
    if (const Place &read = value.place.place;
        value.kind == Value::Kind::Load || value.kind == Value::Kind::Address) {
      if (value.place.known &&
          (value.kind == Value::Kind::Address || value.place.owner) &&
          !read.path.empty() && read.path.front() == StepDeref &&
          throughOwners(read, /*elements=*/true))
        given = read.root;
    } else if (value.kind == Value::Kind::Other && value.call != nullptr) {
      std::optional<unsigned> within = summaryOf(*value.call).inside();
      if (!within)
        within = declaredWithin(*value.call);
      if (within && *within < value.call->getNumArgs())
        given = variableOf(value.call->getArg(*within)->IgnoreParenCasts());
    }
    if (given == nullptr || given == &variable || addressed.contains(given) ||
        addressed.contains(&variable))
      return {};
    llvm::SmallVector<const clang::VarDecl *, 2> above = {given};
    if (const auto found = flow.borrows.find(given);
        found != flow.borrows.end())
      for (const clang::VarDecl *each : found->second.above)
        if (each != &variable)
          addUnique(above, each);
    return above;
  }
  /// Amendment 124: the one parameter that a function of another file says its
  /// result points into. (One that returns what is above it, `p->parent`, is
  /// a change no rule follows: RFC 0062 keeps the block.)
  [[nodiscard]] std::optional<unsigned>
  declaredWithin(const clang::CallExpr &call) const {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    if (callee == nullptr || definitionOf(callee) != nullptr ||
        rowOf(call).entry != nullptr)
      return std::nullopt;
    std::optional<unsigned> within;
    for (const clang::ParmVarDecl *parameter : callee->parameters()) {
      if (!parameter->hasAttr<clang::LifetimeBoundAttr>())
        continue;
      if (within)
        return std::nullopt;
      within = parameter->getFunctionScopeIndex();
    }
    return within;
  }

  /// What owns what changes: no local is known to be above another.
  static void forgetAbove(Flow &flow) {
    for (auto &[variable, borrow] : flow.borrows)
      borrow.above.clear();
  }

  /// `place`, up to its first element: the array that holds it.
  [[nodiscard]] static Place arrayOf(const Place &place) {
    Place array{.root = place.root};
    for (const std::uintptr_t step : place.path) {
      if (step == StepIndex)
        break;
      array.path.push_back(step);
    }
    return array;
  }

  /// §5: the borrow a value gives.
  [[nodiscard]] BorrowState borrowOf(const Flow &flow,
                                     const clang::Expr *expression) const {
    BorrowState borrow;
    const Value value = classify(expression);
    switch (value.kind) {
    case Value::Kind::Load: {
      const Located &place = value.place;
      if (place.place.path.empty() && borrows(place.place.root)) {
        if (const auto found = flow.borrows.find(place.place.root);
            found != flow.borrows.end())
          return found->second;
        return borrow;
      }
      if (place.owner) {
        Anchor in{.place = place.place};
        if (!place.named) {
          in = {.place = Place{.root = place.place.root}, .below = true};
          if (place.storage)
            in.place = place.storage->place;
          else if (place.barrier == Barrier::None && !borrows(place.place.root))
            in.place = arrayOf(place.place);
        }
        borrow.anchors.push_back(std::move(in));
      }
      // What a local struct's field holds is what it was given.
      if (const std::vector<Located> places = viewsAt(flow, place);
          !places.empty()) {
        for (const Located &each : places)
          forViews(flow, each.place,
                   [&](const BorrowState &view) { addBorrow(borrow, view); });
        return borrow;
      }
      // A pointer read from a reference field is a reference: nothing the
      // function does to its own owners ends it.
      if (!place.owner && !place.place.path.empty())
        return borrow;
      if (place.barrier == Barrier::None && place.place.root != nullptr &&
          place.place.root->hasLocalStorage())
        borrow.roots.push_back(place.place.root);
      if (place.storageVia != nullptr)
        addVia(flow, place.storageVia, borrow);
      return borrow;
    }
    case Value::Kind::Address:
      return storageBorrow(flow, value.place);
    case Value::Kind::Arithmetic: {
      if (value.inner == Value::Kind::Load ||
          value.inner == Value::Kind::Address) {
        const auto *binary =
            llvm::dyn_cast<clang::BinaryOperator>(stripCasts(expression));
        const auto *unary =
            llvm::dyn_cast<clang::UnaryOperator>(stripCasts(expression));
        const clang::Expr *base = nullptr;
        if (binary != nullptr)
          base = binary->getLHS()->getType()->isPointerType()
                     ? binary->getLHS()
                     : binary->getRHS();
        else if (unary != nullptr)
          base = unary->getSubExpr();
        if (base != nullptr)
          return borrowOf(flow, base);
      }
      return borrow;
    }
    case Value::Kind::Conditional: {
      const auto *conditional = llvm::cast<clang::AbstractConditionalOperator>(
          expression->IgnoreParenCasts());
      BorrowState a = borrowOf(flow, conditional->getTrueExpr());
      addBorrow(a, borrowOf(flow, conditional->getFalseExpr()));
      return a;
    }
    case Value::Kind::Other:
      if (value.call != nullptr)
        return lifetimeBorrow(flow, *value.call);
      return borrow;
    default:
      return borrow;
    }
  }

  static void addVia(const Flow &flow, const clang::VarDecl *via,
                     BorrowState &borrow) {
    const auto found = flow.borrows.find(via);
    if (found == flow.borrows.end())
      return;
    BorrowState below = found->second;
    for (const clang::VarDecl *root : below.roots)
      if (below.isVague(root))
        addUnique(below.vague, root);
    for (Anchor &anchor : below.anchors)
      anchor.below = true;
    addBorrow(borrow, below);
  }

  /// `borrow` may point where `other` does, too.
  static void addBorrow(BorrowState &borrow, const BorrowState &other) {
    borrow.loose = borrow.isLoose() || other.isLoose();
    borrow.above.clear();
    borrow.part.reset();
    borrow.assumed = borrow.assumed || other.assumed;
    borrow.from.reset();
    borrow.after = nullptr;
    borrow.element.reset();
    borrow.walks.reset();
    for (const Anchor &anchor : other.anchors)
      addUnique(borrow.anchors, anchor);
    for (const clang::VarDecl *root : other.roots)
      addUnique(borrow.roots, root);
    for (const clang::VarDecl *root : other.vague)
      addUnique(borrow.vague, root);
    if (other.ended && !borrow.ended) {
      borrow.ended = true;
      borrow.how = other.how;
      borrow.endedBy = other.endedBy;
      borrow.endedAt = other.endedAt;
    }
    borrow.target.reset();
  }

  //===--------------------------------------------------------------------===//
  // Local structs that hold borrows (amendment 21)
  //===--------------------------------------------------------------------===//

  /// A `WEAVEC_BORROWED` pointer, or what holds one.
  [[nodiscard]] bool isViewType(clang::QualType type) const {
    return !type.isNull() &&
           (type->isPointerType()
                ? hasAnnotation(annotationsOf(type, ast), BorrowedAnnotation)
                : holdsBorrowed(type, ast));
  }

  /// The local structs whose fields `located` is, or is in: the one it names,
  /// or every one that the pointer it is reached through may point to.
  [[nodiscard]] std::vector<Located> viewsAt(const Flow &flow,
                                             const Located &located) const {
    if (!located.known || located.place.root == nullptr ||
        !isViewType(located.type))
      return {};
    if (viewLocals.contains(located.place.root))
      return {located};
    const clang::QualType holder = located.place.root->getType();
    const auto borrow = flow.borrows.find(located.place.root);
    if (!holder->isPointerType() || borrow == flow.borrows.end())
      return {};
    std::vector<Located> places;
    for (const clang::VarDecl *root : borrow->second.roots) {
      if (!viewLocals.contains(root))
        continue;
      Located each = located;
      each.named = false;
      each.place.root = root;
      // (One that points into the struct may name any of its fields.)
      auto &path = each.place.path;
      if (!path.empty() && path.front() == StepDeref &&
          clang::ASTContext::hasSameUnqualifiedType(holder->getPointeeType(),
                                                    root->getType()))
        path.erase(path.begin());
      else
        path.clear();
      places.push_back(std::move(each));
    }
    return places;
  }

  /// The local structs (or parts of them) that an argument gives the address
  /// of: `&c`, `&c.at`, an array of them, a pointer to one.
  [[nodiscard]] std::vector<Located>
  viewsGiven(const Flow &flow, const clang::Expr *argument) const {
    Located given = pointeeOf(argument);
    if (!given.known)
      return {};
    if (const auto *array = ast.getAsArrayType(given.type))
      given.type = array->getElementType();
    return viewsAt(flow, given);
  }

  /// What is recorded for the fields at `place`, below it, or for a struct
  /// it is in.
  template <typename FlowT, typename VisitT>
  static void forViews(FlowT &flow, const Place &place, VisitT visit) {
    for (auto &[at, borrow] : flow.views)
      if (at.covers(place) || place.covers(at))
        visit(borrow);
  }

  static void dropViews(Flow &flow, const Place &place) {
    for (auto it = flow.views.begin(); it != flow.views.end();)
      it = place.covers(it->first) ? flow.views.erase(it) : std::next(it);
  }

  /// What `value` puts in the fields of a struct of `type`, by their path
  /// below `path`.
  void viewsIn(const Flow &flow, clang::QualType type, const clang::Expr *value,
               const Place &path,
               std::vector<std::pair<Place, BorrowState>> &out) const {
    if (value == nullptr || !isViewType(type))
      return;
    if (type->isPointerType()) {
      BorrowState borrow = borrowOf(flow, value);
      borrow.target.reset();
      if (!borrow.anchors.empty() || !borrow.roots.empty() || borrow.ended)
        out.emplace_back(path, std::move(borrow));
      return;
    }
    const clang::Expr *e = value->IgnoreParens();
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e)) {
      viewsIn(flow, type, cast->getSubExpr(), path, out);
      return;
    }
    if (const auto *made = llvm::dyn_cast<clang::MaterializeTemporaryExpr>(e)) {
      viewsIn(flow, type, made->getSubExpr(), path, out);
      return;
    }
    if (const auto *literal = llvm::dyn_cast<clang::CompoundLiteralExpr>(e)) {
      viewsIn(flow, type, literal->getInitializer(), path, out);
      return;
    }
    if (const auto *conditional =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(e)) {
      viewsIn(flow, type, conditional->getTrueExpr(), path, out);
      viewsIn(flow, type, conditional->getFalseExpr(), path, out);
      return;
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      viewsIn(flow, type, binary->getRHS(), path, out);
      return;
    }
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(e)) {
      if (list->isSyntacticForm() && list->getSemanticForm() != nullptr)
        list = list->getSemanticForm();
      if (const auto *array = ast.getAsArrayType(type)) {
        for (const clang::Expr *element : list->inits())
          viewsIn(flow, array->getElementType(), element, path.with(StepIndex),
                  out);
        return;
      }
      const clang::RecordDecl *record = type->getAsRecordDecl();
      if (record == nullptr)
        return;
      if (record->isUnion()) {
        if (const clang::FieldDecl *chosen = list->getInitializedFieldInUnion();
            chosen != nullptr && list->getNumInits() != 0)
          viewsIn(flow, chosen->getType(), list->getInit(0),
                  path.with(stepOf(chosen)), out);
        return;
      }
      unsigned index = 0;
      for (const clang::FieldDecl *each : record->getDefinition()->fields()) {
        if (each->isUnnamedBitField())
          continue;
        if (index >= list->getNumInits())
          break;
        viewsIn(flow, each->getType(), list->getInit(index++),
                path.with(stepOf(each)), out);
      }
      return;
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
      if (BorrowState borrow = lifetimeBorrow(flow, *call);
          !borrow.anchors.empty() || !borrow.roots.empty() || borrow.ended)
        out.emplace_back(path, std::move(borrow));
      return;
    }
    // A copy of another local struct, or of a part of one.
    for (const Located &from : viewsAt(flow, placeOf(e)))
      for (const auto &[at, borrow] : flow.views) {
        Place to = path;
        if (from.place.covers(at))
          to.path.append(at.path.begin() + static_cast<std::ptrdiff_t>(
                                               from.place.path.size()),
                         at.path.end());
        else if (!at.covers(from.place))
          continue;
        out.emplace_back(std::move(to), borrow);
      }
  }

  /// `value` is stored in a field of a local struct, or in the struct.
  void storeViews(Flow &flow, const Located &destination,
                  const clang::Expr *value) {
    const std::vector<Located> places = viewsAt(flow, destination);
    std::vector<std::pair<Place, BorrowState>> stored;
    for (const Located &each : places)
      viewsIn(flow, each.type, value, each.place, stored);
    // (Which element of an array it is, or which struct a pointer is to, the
    // flow does not know.)
    if (places.size() == 1 && places[0].place == destination.place &&
        !llvm::is_contained(destination.place.path, StepIndex))
      dropViews(flow, destination.place);
    for (const auto &[place, borrow] : stored)
      addBorrow(flow.views[place], borrow);
  }

  void useViews(Flow &flow, const Located &located, const clang::Expr *at) {
    BorrowState *stale = nullptr;
    forViews(flow, located.place, [&](BorrowState &borrow) {
      if (borrow.ended && stale == nullptr)
        stale = &borrow;
    });
    if (stale == nullptr)
      return;
    reportStale(*stale, text(located.place), at);
    forViews(flow, located.place,
             [](BorrowState &borrow) { borrow.ended = false; });
  }

  /// The WEAVEC_BORROWED fields of a `type` at `path`.
  void viewFields(clang::QualType type, const Place &path,
                  std::vector<Place> &out) const {
    if (!isViewType(type))
      return;
    if (type->isPointerType()) {
      out.push_back(path);
      return;
    }
    if (const auto *array = ast.getAsArrayType(type)) {
      viewFields(array->getElementType(), path.with(StepIndex), out);
      return;
    }
    if (const clang::RecordDecl *record = type->getAsRecordDecl();
        record != nullptr && record->getDefinition() != nullptr)
      for (const clang::FieldDecl *each : record->getDefinition()->fields())
        viewFields(each->getType(), path.with(stepOf(each)), out);
  }

  /// RFC 0041 amendment 30: a call given the address of a struct may store
  /// what one of its fields holds in another one.
  void shareViews(Flow &flow, const Located &given) {
    std::vector<Place> fields;
    viewFields(given.type, given.place, fields);
    if (fields.size() < 2)
      return;
    BorrowState held;
    forViews(flow, given.place,
             [&](const BorrowState &borrow) { addBorrow(held, borrow); });
    if (held.anchors.empty() && held.roots.empty())
      return;
    for (const Place &field : fields)
      addBorrow(flow.views[field], held);
  }

  /// A call given a local struct's address may read what it holds, and store
  /// the pointers it is given that escape.
  void callViews(Flow &flow, const clang::CallExpr &call) {
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      const std::vector<Located> places = viewsGiven(flow, call.getArg(i));
      for (const Located &given : places)
        callView(flow, call, i, given, places.size() == 1 && given.named);
    }
  }

  /// `exact`: argument `i` points to `given` and nothing else.
  void callView(Flow &flow, const clang::CallExpr &call, unsigned i,
                const Located &given, bool exact) {
    if (i == 0 && isFill(call)) {
      if (exact)
        dropViews(flow, given.place);
      return;
    }
    // `strtol(c.at, &c.at, 10)`: the pointer it stores.
    if (const clang::Expr *into = storedInto(call, i)) {
      BorrowState stored = borrowOf(flow, into);
      stored.target.reset();
      if (exact)
        dropViews(flow, given.place);
      addBorrow(flow.views[given.place], stored);
      return;
    }
    if (const clang::QualType type = parameterType(call, i);
        !type.isNull() && type->isPointerType() &&
        type->getPointeeType().isConstQualified()) {
      useViews(flow, given, call.getArg(i));
      return;
    }
    BorrowState kept;
    bool escapes = false;
    for (unsigned j = 0; j < call.getNumArgs(); ++j)
      if (const clang::QualType type = parameterType(call, j);
          j != i && !type.isNull() &&
          hasAnnotation(annotationsOf(type, ast), EscapesAnnotation)) {
        escapes = true;
        addBorrow(kept, borrowOf(flow, call.getArg(j)));
      }
    if (!escapes) {
      useViews(flow, given, call.getArg(i));
      shareViews(flow, given);
      return;
    }
    // (It may be given a new value whole: `cursor_init(&c, text)`.)
    forViews(flow, given.place,
             [](BorrowState &borrow) { borrow.ended = false; });
    if (!kept.anchors.empty() || !kept.roots.empty())
      addBorrow(flow.views[given.place], kept);
  }

  /// A pointer to a place: below the owner whose block holds the place.
  [[nodiscard]] static BorrowState storageBorrow(const Flow &flow,
                                                 const Located &place) {
    BorrowState borrow;
    if (!place.known)
      return borrow;
    if (place.storage)
      borrow.anchors.push_back(*place.storage);
    if (place.storageVia != nullptr)
      addVia(flow, place.storageVia, borrow);
    if (place.barrier == Barrier::None && place.place.root->hasLocalStorage())
      addUnique(borrow.roots, place.place.root);
    return borrow;
  }

  /// The types of the blocks that an object of type `type` owns, and those own.
  void ownedTypes(clang::QualType type, std::set<const clang::Type *> &found,
                  unsigned depth = 0) const {
    type = ast.getBaseElementType(type);
    const clang::RecordDecl *record = type->getAsRecordDecl();
    if (record == nullptr || record->getDefinition() == nullptr || depth > 8)
      return;
    for (const clang::FieldDecl *field : record->getDefinition()->fields()) {
      const clang::QualType held = ast.getBaseElementType(field->getType());
      if (!isOwnerType(held)) {
        ownedTypes(held, found, depth + 1);
        continue;
      }
      clang::QualType block = held->getPointeeType();
      while (true) {
        const bool added =
            found.insert(block.getCanonicalType().getTypePtr()).second;
        if (!added)
          break;
        if (!isOwnerType(block)) {
          ownedTypes(block, found, depth + 1);
          break;
        }
        block = block->getPointeeType();
      }
    }
  }

  /// Amendment 144: whether each pointer in `result`, which a function made
  /// from a pointer of type `given`, points to that struct itself, or a part
  /// of it, if it points to anything of it: by the types, to none of the blocks
  /// that the struct owns.
  [[nodiscard]] bool pointsAtItself(clang::QualType result,
                                    clang::QualType given) const {
    if (given.isNull() || !given->isPointerType() ||
        !given->getPointeeType()->isRecordType() ||
        given->getPointeeType()->isIncompleteType() || isOwnerType(result))
      return false;
    std::set<const clang::Type *> owned;
    ownedTypes(given->getPointeeType(), owned);
    const std::function<bool(clang::QualType, unsigned)> all =
        [&](clang::QualType type, unsigned depth) {
          type = ast.getBaseElementType(type);
          if (depth > 8 || type->isUnionType())
            return false;
          if (type->isFunctionPointerType())
            return true;
          if (type->isPointerType()) {
            const clang::QualType to = type->getPointeeType();
            return to->isRecordType() && !to->isIncompleteType() &&
                   !mayBeIn(to, owned);
          }
          const clang::RecordDecl *record = type->getAsRecordDecl();
          return record == nullptr ||
                 (record->getDefinition() != nullptr &&
                  llvm::all_of(record->getDefinition()->fields(),
                               [&](const clang::FieldDecl *field) {
                                 return all(field->getType(), depth + 1);
                               }));
        };
    return all(result, 0);
  }

  /// The result of a call that took a `lifetimebound` argument is below it.
  [[nodiscard]] BorrowState lifetimeBorrow(const Flow &flow,
                                           const clang::CallExpr &call) const {
    BorrowState borrow;
    const clang::FunctionDecl *callee = call.getDirectCallee();
    if (callee == nullptr)
      return borrow;
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      if (!resultBelow(call, i))
        continue;
      borrow.assumed = borrow.assumed || summaryOf(call).inside() != i;
      // (Amendment 144: at the struct itself, whatever it owns.)
      if (pointsAtItself(call.getType(), parameterType(call, i))) {
        const BorrowState itself = borrowOf(flow, call.getArg(i));
        if (borrow.anchors.empty() && borrow.roots.empty())
          borrow = itself;
        else
          addBorrow(borrow, itself);
        continue;
      }
      const Value value = classify(call.getArg(i));
      // (Below one member of what the argument points to: `s->table`.)
      if (const std::map<unsigned, OwnerMembers> *below =
              returnedBelow(definitionOf(call));
          below != nullptr && viewsGiven(flow, call.getArg(i)).empty())
        if (const auto found = below->find(i); found != below->end())
          if (const llvm::SmallVector<Anchor, 2> places =
                  membersOf(call, i, found->second);
              !places.empty()) {
            for (const Anchor &anchor : places)
              addUnique(borrow.anchors, anchor);
            continue;
          }
      for (const Anchor &anchor : reachOf(flow, value))
        addUnique(borrow.anchors, anchor);
      const BorrowState from = borrowOf(flow, call.getArg(i));
      for (const clang::VarDecl *root : from.roots)
        addUnique(borrow.roots, root);
      // (`rest(&c)` points where what `c` holds does.)
      for (const Located &given : viewsGiven(flow, call.getArg(i)))
        forViews(flow, given.place,
                 [&](const BorrowState &view) { addBorrow(borrow, view); });
    }
    return borrow;
  }

  void useBorrow(Flow &flow, const clang::VarDecl *variable,
                 const clang::Expr *at) {
    const auto found = flow.borrows.find(variable);
    if (found == flow.borrows.end() || !found->second.ended || onlyNullTest(at))
      return;
    if (!explained.contains(found->second.endedAt.root))
      reportStale(found->second, variable->getName().str(), at);
    found->second.ended = false;
  }

  /// The type a call's parameter would have with `const`, for a call through
  /// a function pointer, whose type says it.
  [[nodiscard]] std::string constOf(const clang::CallExpr &call,
                                    unsigned index) const {
    const clang::QualType type = parameterType(call, index);
    if (call.getDirectCallee() != nullptr || type.isNull() ||
        !type->isPointerType())
      return "'const'";
    return cat("'const ", shownType(type->getPointeeType(), ast),
               " *' in the type of '", calleeName(call),
               "' and in the functions it is given");
  }

  void reportStale(const BorrowState &borrow, const std::string &name,
                   const clang::Expr *at) {
    const std::string owner = text(borrow.endedAt);
    const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(borrow.endedBy);
    std::string message;
    std::string note;
    std::optional<Want> wanted;
    if (borrow.how == How::Call && call != nullptr) {
      // (`inner = add(outer); add(inner);`: what `add` returned is below
      // `outer`, or, for all that its declaration says, above it.)
      const auto ended = here == nullptr || !borrow.endedAt.path.empty()
                             ? decltype(here->borrows.end()){}
                             : here->borrows.find(borrow.endedAt.root);
      const bool beside =
          here != nullptr && borrow.endedAt.path.empty() &&
          ended != here->borrows.end() &&
          !llvm::is_contained(borrow.roots, borrow.endedAt.root);
      message = beside
                    ? "'" + name + "' may point into what '" + owner +
                          "' owned before the call to '" + calleeName(*call) +
                          "', which may release or replace it"
                    : "'" + name + "' was taken from '" + owner +
                          "' before the call to '" + calleeName(*call) +
                          "', which may release or replace what '" + owner +
                          "' owns";
      // The arguments through which the call may have done it.
      llvm::SmallVector<unsigned, 2> changing;
      for (unsigned i = 0; i < call->getNumArgs(); ++i) {
        const clang::QualType type = parameterType(*call, i);
        if (!type.isNull() && type->isPointerType() &&
            !type->getPointeeType().isConstQualified() &&
            owns(type->getPointeeType()))
          changing.push_back(i);
      }
      if (changing.size() == 1 && fixes != nullptr && emit)
        wanted = constWant(*call, changing.front(), ast);
      note = cat("take '", name,
                 "' again after the call, or declare the parameter ",
                 changing.size() == 1 ? constOf(*call, changing.front())
                                      : std::string("'const'"),
                 " if '", calleeName(*call), "' changes no owner");
    } else if (owner == name) {
      // Amendment 70: the call released the block itself.
      message = "'" + name + "' is used after it was " +
                described(borrow.how, borrow.endedBy);
      note = "released here; use it before this";
    } else {
      message = "'" + name + "' points into what '" + owner +
                "' owned before " +
                (borrow.how == How::Replaced
                     ? std::string("it was replaced")
                     : "it was " + described(borrow.how, borrow.endedBy));
      note = "the block was given up here; take '" + name +
             "' again afterwards, or use it before";
    }
    error(at->getExprLoc(), rule::StaleBorrow, message,
          locationOf(borrow.endedBy), note, std::move(wanted));
  }

  //===--------------------------------------------------------------------===//
  // Two ways to one place (§4)
  //===--------------------------------------------------------------------===//

  /// Where a place the function does not name may lie: in the block an owner
  /// holds, or (`below`) anywhere below a place.
  [[nodiscard]] static llvm::SmallVector<Anchor, 2>
  regionOf(const Flow &flow, const Located &located) {
    llvm::SmallVector<Anchor, 2> region;
    if (located.storage && !located.storage->below) {
      region.push_back(*located.storage);
      return region;
    }
    for (const clang::VarDecl *via : located.through) {
      const auto found = flow.borrows.find(via);
      if (found == flow.borrows.end())
        continue;
      for (Anchor anchor : found->second.anchors) {
        anchor.below = anchor.below || via != located.storageVia;
        addUnique(region, anchor);
      }
      if (found->second.anchors.empty())
        for (const clang::VarDecl *root : found->second.roots)
          addUnique(region,
                    Anchor{.place = Place{.root = root}, .below = true});
    }
    if (located.through.empty() && located.barrier == Barrier::None &&
        located.place.root != nullptr)
      region.push_back(
          {.place = Place{.root = located.place.root}, .below = true});
    return region;
  }

  [[nodiscard]] static bool inRegion(llvm::ArrayRef<Anchor> region,
                                     const Place &place) {
    return llvm::any_of(region, [&](const Anchor &anchor) {
      if (anchor.below)
        return anchor.place.covers(place);
      const Place block = anchor.place.with(StepDeref);
      return block.covers(place) &&
             !llvm::is_contained(
                 llvm::drop_begin(place.path, block.path.size()), StepDeref);
    });
  }

  /// The steps of `path` after its last pointer.
  [[nodiscard]] static llvm::ArrayRef<std::uintptr_t>
  inBlock(llvm::ArrayRef<std::uintptr_t> path) {
    while (true) {
      const auto *step = llvm::find_if(path, [](std::uintptr_t each) {
        return each == StepDeref || each == StepIndex;
      });
      if (step == path.end())
        return path;
      path = path.drop_front(static_cast<std::size_t>(step - path.begin()) + 1);
    }
  }

  /// The declared type of a variable's or a field's place; null for another.
  [[nodiscard]] static clang::QualType declaredType(const Place &place) {
    if (place.path.empty())
      return place.root->getType();
    return place.path.back() > StepIndex ? fieldOf(place.path.back())->getType()
                                         : clang::QualType();
  }

  /// The type of any place (null: not known).
  [[nodiscard]] static clang::QualType typeAt(Place place) {
    unsigned inner = 0;
    while (!place.path.empty() && place.path.back() <= StepIndex) {
      place.path.pop_back();
      ++inner;
    }
    clang::QualType type = declaredType(place);
    for (; inner != 0 && !type.isNull(); --inner)
      if (const clang::ArrayType *array = type->getAsArrayTypeUnsafe())
        type = array->getElementType();
      else
        type =
            type->isPointerType() ? type->getPointeeType() : clang::QualType();
    return type;
  }

  /// Whether `unnamed`, which lies in `region`, may be the owner place
  /// `named` is (`it->name`, with `it` taken from `b->it`, and
  /// `b->it->name`): the same members of what they are in.
  [[nodiscard]] bool mayBe(const Located &unnamed,
                           llvm::ArrayRef<Anchor> region,
                           const Place &named) const {
    // (A local whose address nothing takes has no other name.)
    if (!inRegion(region, named) ||
        (named.path.empty() && !addressed.contains(named.root)))
      return false;
    const llvm::ArrayRef<std::uintptr_t> a = inBlock(unnamed.place.path);
    const llvm::ArrayRef<std::uintptr_t> b = inBlock(named.path);
    const std::size_t common = std::min(a.size(), b.size());
    if (common != 0)
      return a.take_back(common) == b.take_back(common);
    // `*p`: an owner of the same type.
    const clang::QualType type = declaredType(named);
    return type.isNull() ||
           clang::ASTContext::hasSameUnqualifiedType(type, unnamed.type);
  }

  /// `cursor` points somewhere else: maybe to what it was past.
  static void startAgain(Flow &flow, const clang::VarDecl *cursor) {
    for (auto &[place, state] : flow.owners)
      if (state.by == cursor)
        state.by = nullptr;
  }

  /// Whether `cursor` starts somewhere once and only steps forward.
  [[nodiscard]] bool onlySteps(const clang::VarDecl &cursor) const {
    bool only = !addressed.contains(&cursor);
    unsigned starts = cursor.hasInit() ? 1 : 0;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(each);
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
      if (unary != nullptr && unary->isDecrementOp() &&
          variableOf(unary->getSubExpr()) == &cursor)
        only = false;
      if (assign == nullptr || !assign->isAssignmentOp() ||
          variableOf(assign->getLHS()) != &cursor)
        return;
      only = only && assign->getOpcode() == clang::BO_Assign;
      ++starts;
    });
    return only && starts == 1;
  }

  /// An owner the function names in one way was given up, and is read in
  /// another: `free(b->it->name); puts(it->name);`.
  void useAlias(Flow &flow, const Located &unnamed, const clang::Expr *at) {
    const llvm::SmallVector<Anchor, 2> region = regionOf(flow, unnamed);
    if (region.empty())
      return;
    for (auto &[place, state] : flow.owners) {
      if ((state.bits & (StateMoved | StatePending)) == 0 ||
          (place.path.empty() && lent(place.root)) ||
          !mayBe(unnamed, region, place) ||
          (state.past && state.by != nullptr &&
           unnamed.storageVia == state.by && onlySteps(*state.by)) ||
          releasedAbove(flow, place, Place{.root = place.root}))
        continue;
      const std::string name = text(place);
      error(at->getExprLoc(), rule::OwnerMoved,
            cat("'", text(at), "' may be '", name, "', which ",
                (state.bits & (StateHolds | StateNull)) != 0 ? "may have been "
                                                             : "was ",
                described(state.how, state.cause)),
            locationOf(state.cause),
            cat("given up here; assign '", name,
                "' before anything reaches it another way: '",
                assignment(place)));
      state.bits = StateNull;
      state.pending = nullptr;
      return;
    }
  }

  /// The same for all of a struct's owners: `*it`, copied or passed.
  void checkAliases(const Flow &flow, llvm::ArrayRef<Anchor> region,
                    const clang::Expr *at,
                    const std::function<std::string()> &what) {
    if (!emit)
      return;
    for (const Anchor &anchor : region) {
      Place top = anchor.place;
      if (!anchor.below)
        top.path.push_back(StepDeref);
      if (const auto found = flow.owners.find(anchor.place);
          found != flow.owners.end() && (found->second.bits & StateMoved) != 0)
        continue;
      checkWhole(flow, top, at, what);
    }
  }

  /// Something was stored where it may be an owner the function also names:
  /// `it->name = p` may set `b->it->name`, and a call given `it` may set
  /// anything below. What the flow knows of those is no longer so.
  void forget(Flow &flow, const Located *unnamed, llvm::ArrayRef<Anchor> region,
              unsigned stored) {
    if (region.empty())
      return;
    llvm::SmallVector<Place, 4> set;
    llvm::SmallVector<Place, 4> stated;
    for (auto &[place, state] : flow.owners) {
      if (unnamed != nullptr ? mayBe(*unnamed, region, place)
                             : inRegion(region, place))
        set.push_back(place);
      // An owner whose block may hold the place: its fields are not all
      // null now. The one stored is said to be so, if it can be told.
      if ((stored & StateHolds) == 0 || !state.fresh ||
          llvm::none_of(region, [&](const Anchor &anchor) {
            return anchor.below ? anchor.place.covers(place) ||
                                      place.covers(anchor.place)
                                : anchor.place == place;
          }))
        continue;
      llvm::SmallVector<Place, 8> fields;
      if (const clang::QualType type = declaredType(place);
          unnamed != nullptr && !type.isNull() && type->isPointerType())
        ownerFields(type->getPointeeType(), place.with(StepDeref), fields);
      llvm::erase_if(fields, [&](const Place &field) {
        return !mayBe(*unnamed, region, field);
      });
      if (fields.empty())
        state.fresh = false;
      stated.append(fields.begin(), fields.end());
    }
    for (const Place &place : stated) {
      set.push_back(place);
      flow.owners.try_emplace(place, stateOf(flow, place));
    }
    for (auto &[place, state] : flow.owners)
      if ((state.bits & (StateNull | StateHolds)) != 0 &&
          llvm::any_of(set,
                       [&](const Place &each) { return each.covers(place); })) {
        state.bits |= stored;
        state.left = nullptr;
        state.nullWith = 0;
        state.keptWith = 0;
      }
  }

  //===--------------------------------------------------------------------===//
  // Owners (§3, §4)
  //===--------------------------------------------------------------------===//

  /// Amendment 60: `p->next = n->next; if (n->next) n->next->prev = p;`: the
  /// load `at` of a member whose block was just stored in another place, which
  /// keeps nothing of it: compared, tested, or the way to a member that is no
  /// owner.
  [[nodiscard]] bool looksAt(const clang::Expr *at) const {
    const clang::Stmt *parent = parents.getParentIgnoreParenImpCasts(
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        const_cast<clang::Expr *>(at));
    if (const auto *member =
            llvm::dyn_cast_or_null<clang::MemberExpr>(parent)) {
      const clang::Stmt *above = parents.getParentIgnoreParens(
          // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
          const_cast<clang::MemberExpr *>(member));
      const auto *cast = llvm::dyn_cast_or_null<clang::ImplicitCastExpr>(above);
      const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(above);
      return member->isArrow() && !isOwnerType(member->getType()) &&
             !holdsOwners(member->getType()) &&
             ((cast != nullptr &&
               cast->getCastKind() == clang::CK_LValueToRValue) ||
              (assign != nullptr && assign->isAssignmentOp() &&
               assign->getLHS()->IgnoreParens() == member));
    }
    if (const auto *binary =
            llvm::dyn_cast_or_null<clang::BinaryOperator>(parent))
      return binary->isComparisonOp() || binary->isLogicalOp();
    if (const auto *unary =
            llvm::dyn_cast_or_null<clang::UnaryOperator>(parent))
      return unary->getOpcode() == clang::UO_LNot;
    if (const auto *branch = llvm::dyn_cast_or_null<clang::IfStmt>(parent))
      return branch->getCond()->IgnoreParenImpCasts() ==
             at->IgnoreParenImpCasts();
    return false;
  }

  /// Amendment 101: whether the load `at` only compares a pointer with null
  /// (`free(s); return s ? 0 : -1;`), which reads nothing through it.
  [[nodiscard]] bool onlyNullTest(const clang::Expr *at) const {
    const clang::Stmt *below = at;
    const clang::Stmt *parent = parents.getParent(at);
    while (const auto *same = llvm::dyn_cast_or_null<clang::Expr>(parent)) {
      const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(same);
      if (!llvm::isa<clang::ParenExpr>(same) &&
          (cast == nullptr ||
           (cast->getCastKind() != clang::CK_PointerToBoolean &&
            cast->getCastKind() != clang::CK_NoOp &&
            cast->getCastKind() != clang::CK_BitCast)))
        break;
      if (cast != nullptr && cast->getCastKind() == clang::CK_PointerToBoolean)
        return true;
      below = parent;
      parent = parents.getParent(parent);
    }
    if (const auto *binary =
            llvm::dyn_cast_or_null<clang::BinaryOperator>(parent)) {
      if (binary->isLogicalOp())
        return true;
      const clang::Expr *other =
          binary->getLHS() == below ? binary->getRHS() : binary->getLHS();
      return binary->isEqualityOp() &&
             classify(other).kind == Value::Kind::Null;
    }
    if (const auto *unary =
            llvm::dyn_cast_or_null<clang::UnaryOperator>(parent))
      return unary->getOpcode() == clang::UO_LNot;
    if (const auto *choice =
            llvm::dyn_cast_or_null<clang::ConditionalOperator>(parent))
      return choice->getCond() == below;
    if (const auto *branch = llvm::dyn_cast_or_null<clang::IfStmt>(parent))
      return branch->getCond() == below;
    if (const auto *loop = llvm::dyn_cast_or_null<clang::WhileStmt>(parent))
      return loop->getCond() == below;
    if (const auto *loop = llvm::dyn_cast_or_null<clang::DoStmt>(parent))
      return loop->getCond() == below;
    const auto *loop = llvm::dyn_cast_or_null<clang::ForStmt>(parent);
    return loop != nullptr && loop->getCond() == below;
  }

  void useOwner(Flow &flow, const Located &located, const clang::Expr *at) {
    if ((!located.named || located.barrier == Barrier::Reference ||
         located.barrier == Barrier::Global) &&
        !located.type.isNull() && located.type->isPointerType())
      leavesPlaces(flow, nullptr, located.type->getPointeeType());
    if (!located.named) {
      useAlias(flow, located, at);
      return;
    }
    const auto [known, added] = flow.owners.try_emplace(located.place);
    OwnerState &state = known->second;
    if (state.bits == 0)
      state = absent(flow, located.place);
    state.untold = state.untold || (added && !located.place.path.empty());
    if ((state.bits & StateMoved) != 0 && flow.stored == located.place &&
        looksAt(at))
      return;
    if ((state.bits & (StateMoved | StatePending)) == StateMoved &&
        (onlyNullTest(at) || readsCount(state, at)))
      return;
    const std::string name = text(located.place);
    if ((state.bits & StatePending) != 0) {
      const std::string result = state.pending != nullptr
                                     ? state.pending->getName().str()
                                     : std::string("its result");
      error(at->getExprLoc(), rule::OwnerMoved,
            "'" + name + "' is used before '" + result +
                "', the result of 'realloc', was tested: the call released '" +
                name + "' if '" + result + "' is not null",
            locationOf(state.cause),
            "test '" + result + "' first: on null '" + name +
                "' still owns its block, otherwise use '" + result + "'");
    } else if ((state.bits & StateMoved) != 0) {
      const bool maybe = (state.bits & (StateHolds | StateNull)) != 0;
      const std::string spelled = located.aliased ? text(at) : name;
      // Amendment 70: on one path only.
      if (state.cause == nullptr && located.place.path.empty() &&
          unlinked.contains(located.place.root)) {
        error(at->getExprLoc(), rule::OwnerMoved,
              "'" + name +
                  "' is used after it was taken out of the place "
                  "that owns it on some paths only",
              {},
              "take it out on every path that leads here: 'if (prev) "
              "prev->next = n->next; else head = n->next;'");
        state.bits = StateNull;
        eraseBelow(flow, located.place);
        return;
      }
      // Amendment 114: a borrow on one path, an owner on another.
      if (state.how == How::Lent && (state.bits & StateHolds) != 0 &&
          located.place.path.empty()) {
        error(at->getExprLoc(), rule::OwnerMoved,
              "'" + name +
                  "' owns its block on some paths that lead here and only "
                  "borrows one on others",
              locationOf(state.cause),
              "it borrows from here; give it a copy on this path too, or keep "
              "the block in an owner of its own, null where there is none, "
              "and release that one",
              Want{.kind = Want::Kind::Subject,
                   .declaration = located.place.root,
                   .subjects = {}});
        state.bits = StateNull;
        if (emit)
          explained.insert(located.place.root);
        return;
      }
      std::optional<Want> wanted = releasedAgain(state, at)
                                       ? againWant(state, at)
                                       : heldWant(flow, located, state, at);
      if (!wanted)
        wanted = splitWant(state, at);
      if (!wanted)
        wanted = keptWant(located, state, at);
      if (!wanted)
        wanted = againFilled(located, state, at);
      // (No fix: a release that was written for it may be what is wrong.)
      if (!wanted)
        wanted = Want{.kind = Want::Kind::Subject,
                      .declaration = located.place.root,
                      .subjects = {}};
      std::string gone = "moved";
      if (state.how == How::Released)
        gone = "released";
      else if (givesShare(state.cause))
        gone = "given up";
      error(at->getExprLoc(), rule::OwnerMoved,
            (spelled == name ? "'" + name + "' is used after it "
                             : "'" + spelled + "' is '" + name + "', which ") +
                (maybe ? "may have been " : "was ") +
                described(state.how, state.cause),
            locationOf(state.cause),
            releasedAgain(state, at)
                ? takesNote(state, at, spelled)
                : gone +
                      " here; use it before this, or keep what you need from "
                      "it in a local first",
            std::move(wanted));
    } else {
      return;
    }
    // One error per move: the place says nothing more.
    state.bits = StateNull;
    state.pending = nullptr;
  }

  /// RFC 0061 amendment 23: `close(f); … open(&f);`: null in the local after
  /// the call that took its block, if nothing reads it before a call is given
  /// its address, to put another there.
  [[nodiscard]] std::optional<Want> againFilled(const Located &located,
                                                const OwnerState &state,
                                                const clang::Expr *at) const {
    const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(state.cause);
    const auto *address =
        llvm::dyn_cast<clang::UnaryOperator>(at->IgnoreParenCasts());
    const clang::VarDecl *local = located.place.root;
    if (fixes == nullptr || !emit || call == nullptr || address == nullptr ||
        address->getOpcode() != clang::UO_AddrOf ||
        !located.place.path.empty() || !local->hasLocalStorage() ||
        variableOf(address->getSubExpr()) != local)
      return std::nullopt;
    const bool around = !sources.isBeforeInTranslationUnit(call->getEndLoc(),
                                                           at->getBeginLoc());
    bool read = false;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      const auto *load = llvm::dyn_cast<clang::ImplicitCastExpr>(each);
      read = read || (load != nullptr &&
                      load->getCastKind() == clang::CK_LValueToRValue &&
                      variableOf(load->getSubExpr()) == local &&
                      sources.isBeforeInTranslationUnit(load->getBeginLoc(),
                                                        at->getBeginLoc()) &&
                      (around || sources.isBeforeInTranslationUnit(
                                     call->getEndLoc(), load->getBeginLoc())));
    });
    if (read)
      return std::nullopt;
    std::optional<Want> wanted =
        assignedWant(local->getName().str(), call, "NULL", local);
    if (wanted)
      wanted->level = "likely";
    return wanted;
  }

  /// The release that `at`, an owner a call took on every path here on which
  /// it is not null, is given to, and nothing else: `if (push(v, key) != 0) {
  /// free(key); … }`.
  [[nodiscard]] const clang::CallExpr *
  releasedAgain(const OwnerState &state, const clang::Expr *at) const {
    if ((state.bits & ~StateNull) != StateMoved || state.how == How::Released ||
        !llvm::isa_and_nonnull<clang::CallExpr>(state.cause))
      return nullptr;
    const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(
        parents.getParentIgnoreParenCasts(at));
    return call != nullptr && call != state.cause && releasedBy(call) != nullptr
               ? call
               : nullptr;
  }

  /// What `againWant` says where there is nothing to write.
  [[nodiscard]] std::string takesNote(const OwnerState &state,
                                      const clang::Expr *at,
                                      const std::string &spelled) const {
    const auto &taker = *llvm::cast<clang::CallExpr>(state.cause);
    if (isGiven(taker)) {
      const CountStep &step = givenAway.at(&taker)->step;
      return cat("'", spelled, "' is the last share where '", text(step.at),
                 step.before ? "' is 1" : "' is 0",
                 ": the block is whole there, and nowhere else");
    }
    const std::string callee = calleeName(taker);
    for (unsigned i = 0; i < taker.getNumArgs(); ++i)
      if (const clang::QualType type = parameterType(taker, i);
          sameSlot(taker.getArg(i)->IgnoreParenCasts(), at) &&
          ownedIf(type, ast))
        return cat("'", callee, "' took '", spelled,
                   "' where its result was this one, as '",
                   ownedCondition(type, ast),
                   "' says: release it only where "
                   "the result was another");
    std::string note =
        cat("'", callee, "' takes '", spelled,
            "' whatever it returns: release it there where it fails, and not "
            "here");
    if (!taker.getCallReturnType(ast)->isVoidType() &&
        definitionOf(taker.getDirectCallee()) == nullptr)
      note += "; or, if it leaves it to you then, declare its parameter "
              "'WEAVEC_OWNED_IF(return == 0)', or as its results say";
    return note;
  }

  /// The fix of a second release: without it, the function that took the
  /// owner is the one that releases it.
  [[nodiscard]] std::optional<Want> againWant(const OwnerState &state,
                                              const clang::Expr *at) const {
    const clang::CallExpr *release = releasedAgain(state, at);
    if (release == nullptr || release->getBeginLoc().isMacroID() ||
        release->getEndLoc().isMacroID() ||
        !llvm::isa_and_nonnull<clang::CompoundStmt>(parents.getParent(release)))
      return std::nullopt;
    const std::optional<clang::Token> semicolon = clang::Lexer::findNextToken(
        release->getEndLoc(), ast.getSourceManager(), ast.getLangOpts());
    if (!semicolon || semicolon->isNot(clang::tok::semi))
      return std::nullopt;
    const std::string spelled = text(release) + ";";
    // The whole line, where the statement is alone on it.
    clang::SourceLocation begin = release->getBeginLoc();
    clang::SourceLocation end = semicolon->getLocation().getLocWithOffset(1);
    const llvm::StringRef buffer =
        sources.getBufferData(sources.getFileID(begin));
    const unsigned first = sources.getFileOffset(begin);
    const std::size_t line = buffer.rfind('\n', first);
    const std::size_t next = sources.getFileOffset(end);
    if (line != llvm::StringRef::npos &&
        buffer.slice(line, first).trim().empty() && next < buffer.size() &&
        buffer[next] == '\n') {
      begin = begin.getLocWithOffset(-static_cast<int>(first - line - 1));
      end = end.getLocWithOffset(1);
    }
    Want wanted;
    wanted.kind = Want::Kind::Write;
    wanted.level = "likely";
    wanted.aspect = "removal";
    wanted.fact = "removal";
    wanted.removal = clang::CharSourceRange::getCharRange(begin, end);
    const auto &taker = *llvm::cast<clang::CallExpr>(state.cause);
    bool stated = false;
    // RFC 0063 §5: a release that only runs after some results says that the
    // function leaves the block with those.
    if (underResult(taker, *release)) {
      const clang::FunctionDecl *callee = taker.getDirectCallee();
      std::optional<unsigned> index;
      for (unsigned i = 0; i < taker.getNumArgs(); ++i)
        if (sameSlot(taker.getArg(i)->IgnoreParenCasts(), at))
          index = i;
      if (index && ownedIf(parameterType(taker, *index), ast)) {
        stated = true;
      } else if (definitionOf(callee) != nullptr) {
        if (index && leavesWith(summaryOf(callee), *index) != 0)
          return std::nullopt;
      } else {
        wanted.level = "choice";
        if (fixes != nullptr && callee != nullptr && index &&
            *index < callee->getNumParams())
          wanted.rests = {
              fixes->factOf("takes", *callee->getParamDecl(*index))};
      }
    }
    wanted.description = cat("remove '", spelled, "'; '", calleeName(taker),
                             stated ? "' took it where it returned this"
                                    : "' releases it, whatever it returns");
    wanted.because = takers(&taker);
    return wanted;
  }

  /// Whether `at` runs only after a test of the result of `call`, or of a
  /// local that was given it.
  [[nodiscard]] bool underResult(const clang::CallExpr &call,
                                 const clang::Stmt &at) const {
    const clang::VarDecl *local = resultLocal(call);
    const auto tests = [&](const clang::Expr *condition) {
      bool found = within(condition, &call);
      forEachStatement(condition, [&](const clang::Stmt *part) {
        const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(part);
        found = found || (local != nullptr && named != nullptr &&
                          named->getDecl() == local);
      });
      return found;
    };
    for (const clang::Stmt *each = &at; each != nullptr;
         each = parents.getParent(each))
      if (const auto *test =
              llvm::dyn_cast_or_null<clang::IfStmt>(parents.getParent(each));
          test != nullptr && each != test->getCond() && tests(test->getCond()))
        return true;
    return false;
  }

  /// RFC 0063 §5: `T *WEAVEC_OWNED p` of a function that takes the block with
  /// some results and leaves it with others: `WEAVEC_OWNED_IF(return == 0)`,
  /// on each declaration.
  /// `release`: the fix of a function that releases the block itself where it
  /// fails, which its callers may show to be meant: no one of them does
  /// anything about it, and one loses it.
  [[nodiscard]] std::optional<Want>
  conditionWant(const clang::ParmVarDecl &parameter, Want release) const {
    const unsigned index = parameter.getFunctionScopeIndex();
    unsigned takes = 0;
    const unsigned leaves = leavesWith(summaryOf(&function), index, &takes);
    // (What a `static` function does is read from its body.)
    if (leaves == 0 || !function.isExternallyVisible())
      return std::nullopt;
    const clang::QualType result = function.getReturnType();
    std::string condition;
    if (result->isBooleanType() || result->isPointerType()) {
      condition = (takes & ResultZero) != 0 ? "!return" : "return";
    } else {
      std::string zero = "0";
      if (const clang::EnumDecl *named = result->getAsEnumDecl())
        for (const clang::EnumConstantDecl *each : named->enumerators())
          if (each->getInitVal().isZero()) {
            zero = each->getName().str();
            break;
          }
      constexpr std::array<std::pair<const char *, unsigned>, 6> Forms = {
          {{"==", ResultZero},
           {"!=", ResultNegative | ResultPositive},
           {">", ResultPositive},
           {">=", ResultZero | ResultPositive},
           {"<", ResultNegative},
           {"<=", ResultNegative | ResultZero}}};
      const auto *const form = llvm::find_if(Forms, [&](const auto &each) {
        return (takes & ~each.second) == 0 && (leaves & each.second) == 0;
      });
      if (form == Forms.end())
        return std::nullopt;
      condition = cat("return ", form->first, " ", zero);
    }
    Want wanted;
    wanted.kind = Want::Kind::Write;
    wanted.declaration = &parameter;
    wanted.level = "likely";
    wanted.aspect = "if";
    wanted.fact = cat("owned_if(", condition, ")");
    wanted.macros = true;
    wanted.because = {&parameter};
    wanted.description =
        cat("say with which results '", function.getName(), "' takes '",
            parameter.getName(), "': 'WEAVEC_OWNED_IF(", condition, ")'");
    for (const clang::FunctionDecl *each : function.redecls()) {
      const clang::ParmVarDecl *own = each->getParamDecl(index);
      if (!isOwnerType(own->getType()))
        continue;
      const std::optional<clang::SourceLocation> after = ownedToken(*own);
      if (!after)
        return std::nullopt;
      wanted.insertions.emplace_back(*after, cat("_IF(", condition, ")"));
    }
    if (wanted.insertions.empty())
      return std::nullopt;
    if (fixes == nullptr ||
        uses().givenUpAfter.contains({function.getCanonicalDecl(), index}))
      return wanted;
    wanted.level = "choice";
    wanted.rests = {fixes->factOf("leaves", parameter)};
    if (release.kind == Want::Kind::Drops && release.otherwise != nullptr)
      release = Want(*release.otherwise);
    if (release.kind == Want::Kind::Write) {
      release.level = "choice";
      release.rests = {fixes->factOf("releases", parameter)};
      wanted.also = std::make_shared<const Want>(std::move(release));
    }
    return wanted;
  }

  /// RFC 0063 §5, for other files: for each block that a call is given, whether
  /// the function gives it up after the call, or forgets it.
  void reportGiven(const clang::Stmt *body) const {
    if (fixes == nullptr)
      return;
    forEachStatement(body, [&](const clang::Stmt *each) {
      const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
      const clang::FunctionDecl *callee =
          call == nullptr ? nullptr : call->getDirectCallee();
      if (callee == nullptr || !callee->isExternallyVisible() ||
          rowOf(*call).entry != nullptr)
        return;
      for (const clang::ParmVarDecl *parameter : callee->parameters()) {
        const unsigned index = parameter->getFunctionScopeIndex();
        if (index >= call->getNumArgs() || !isOwnerType(parameter->getType()) ||
            isZero(call->getArg(index)->IgnoreParenImpCasts()))
          continue;
        if (uses().givenUpAfter.contains({callee->getCanonicalDecl(), index}))
          fixes->report(fixes->factOf("left", *parameter));
        else if (const clang::VarDecl *given =
                     variableOf(call->getArg(index)->IgnoreParenCasts());
                 given == nullptr || !llvm::isa<clang::ParmVarDecl>(given))
          fixes->report(fixes->factOf("forgotten", *parameter));
      }
    });
  }

  /// Where the `WEAVEC_OWNED` of a parameter's own pointer ends.
  [[nodiscard]] std::optional<clang::SourceLocation>
  ownedToken(const clang::ParmVarDecl &parameter) const {
    const clang::SourceLocation name = parameter.getLocation();
    std::optional<clang::SourceLocation> found;
    clang::SourceLocation at = parameter.getBeginLoc();
    if (at.isMacroID() || name.isMacroID())
      return std::nullopt;
    for (unsigned steps = 0; steps < 64; ++steps) {
      const std::optional<clang::Token> token =
          clang::Lexer::findNextToken(at, sources, ast.getLangOpts());
      if (!token || token->isOneOf(clang::tok::comma, clang::tok::r_paren) ||
          token->getLocation() == name)
        break;
      at = token->getLocation();
      if (token->is(clang::tok::raw_identifier) &&
          token->getRawIdentifier() == "WEAVEC_OWNED")
        found = token->getEndLoc();
    }
    return found;
  }

  /// RFC 0063 §5, for other files: the parameters whose block the function
  /// takes whatever it returns.
  void reportTaken() const {
    if (fixes == nullptr || !function.isExternallyVisible())
      return;
    for (const clang::ParmVarDecl *parameter : function.parameters()) {
      if (!isOwnerType(parameter->getType()) ||
          ownedIf(parameter->getType(), ast))
        continue;
      const OwnerSummary &made = summaryOf(&function);
      if (made.settled &&
          llvm::all_of(made.outcomes, [&](const OwnerSummary::Outcome &each) {
            const auto found =
                each.owned.find(parameter->getFunctionScopeIndex());
            return !each.seen || (found != each.owned.end() &&
                                  (found->second & StateHolds) == 0);
          }))
        fixes->report(fixes->factOf("takes", *parameter));
    }
  }

  /// RFC 0061 amendment 13: `if (!k || !v || !add(t, k, v)) { free(k);
  /// free(v); return -1; }`, where `add` takes both: the block runs where the
  /// call was not made, and without the releases where it failed.
  [[nodiscard]] std::optional<Want> splitWant(const OwnerState &state,
                                              const clang::Expr *at) const {
    const auto *taker = llvm::dyn_cast_or_null<clang::CallExpr>(state.cause);
    if (taker == nullptr || state.how == How::Released)
      return std::nullopt;
    const clang::Stmt *branch = at;
    while (branch != nullptr && !llvm::isa<clang::IfStmt>(branch))
      branch = parents.getParent(branch);
    const auto *test = llvm::cast_or_null<clang::IfStmt>(branch);
    const auto *either = test == nullptr || test->getInit() != nullptr ||
                                 test->getConditionVariable() != nullptr ||
                                 test->getElse() != nullptr
                             ? nullptr
                             : llvm::dyn_cast<clang::BinaryOperator>(
                                   test->getCond()->IgnoreParenImpCasts());
    const auto *body =
        test == nullptr ? nullptr
                        : llvm::dyn_cast<clang::CompoundStmt>(test->getThen());
    if (either == nullptr || either->getOpcode() != clang::BO_LOr ||
        body == nullptr || !within(body, at) ||
        !within(either->getRHS(), taker) || !ends(body, /*leaves=*/true) ||
        !llvm::isa_and_nonnull<clang::CompoundStmt>(parents.getParent(test)) ||
        test->getBeginLoc().isMacroID() || body->getEndLoc().isMacroID() ||
        either->getOperatorLoc().isMacroID() ||
        either->getRHS()->getBeginLoc().isMacroID() ||
        test->getRParenLoc().isMacroID())
      return std::nullopt;
    // The block's text, and the same without what releases what was taken.
    const unsigned start = sources.getFileOffset(body->getBeginLoc());
    const auto source = [&](clang::SourceLocation from,
                            clang::SourceLocation to) {
      return clang::Lexer::getSourceText(
                 clang::CharSourceRange::getCharRange(from, to), sources,
                 ast.getLangOpts())
          .str();
    };
    const clang::SourceLocation end = body->getEndLoc().getLocWithOffset(1);
    const std::string whole = source(body->getBeginLoc(), end);
    std::string rest = whole;
    bool gone = false;
    for (const clang::Stmt *each : llvm::reverse(body->body())) {
      const clang::Expr *released = releasedBy(each);
      if (released == nullptr ||
          llvm::none_of(taker->arguments(), [&](const clang::Expr *given) {
            return sameSlot(given->IgnoreParenCasts(), released);
          }))
        continue;
      const std::optional<clang::Token> semicolon = clang::Lexer::findNextToken(
          each->getEndLoc(), sources, ast.getLangOpts());
      if (each->getBeginLoc().isMacroID() || !semicolon ||
          semicolon->isNot(clang::tok::semi))
        return std::nullopt;
      std::size_t first = sources.getFileOffset(each->getBeginLoc()) - start;
      const std::size_t last =
          sources.getFileOffset(semicolon->getLocation()) + 1 - start;
      if (first >= rest.size() || last > rest.size())
        return std::nullopt;
      while (first > 1 && llvm::isSpace(rest[first - 1]))
        --first;
      rest.erase(first, last - first);
      gone = gone || within(each, at);
    }
    if (whole.empty() || !gone)
      return std::nullopt;
    bool alone = false;
    const std::string indent = indentation(test->getBeginLoc(), alone);
    if (!alone)
      return std::nullopt;
    // (`||` and the space before it.)
    const clang::SourceLocation begin = clang::Lexer::getLocForEndOfToken(
        either->getLHS()->getEndLoc(), 0, sources, ast.getLangOpts());
    if (begin.isInvalid() || begin.isMacroID())
      return std::nullopt;
    Want wanted;
    wanted.kind = Want::Kind::Write;
    wanted.level = "likely";
    wanted.aspect = "removal";
    wanted.fact = "removal";
    wanted.removal = clang::CharSourceRange::getCharRange(begin, end);
    wanted.insertions.emplace_back(
        begin,
        cat(") ", whole, "\n", indent, "if (",
            source(either->getRHS()->getBeginLoc(), test->getRParenLoc()), ") ",
            rest));
    wanted.description =
        cat("test '", text(either->getRHS()),
            "' in an 'if' of its own, which "
            "releases nothing that '",
            calleeName(*taker), "' takes, whatever it returns");
    wanted.because = takers(taker);
    return wanted;
  }

  /// The fix of a use of an owner that was moved into a local, which still
  /// holds its block: use the local, or the member of it that does
  /// (`struct field f = {name}; … free(name);`).
  [[nodiscard]] static std::optional<Want> heldWant(const Flow &flow,
                                                    const Located &located,
                                                    const OwnerState &state,
                                                    const clang::Expr *at) {
    if (state.bits != StateMoved || state.cause == nullptr || located.aliased)
      return std::nullopt;
    const clang::VarDecl *holder = takenBy(state.cause);
    for (const auto &[place, owner] : flow.owners)
      if (owner.took == state.cause && owner.from &&
          *owner.from == located.place && !place.path.empty() &&
          place.root->hasLocalStorage() &&
          !llvm::is_contained(place.path, StepDeref) &&
          !llvm::is_contained(place.path, StepIndex) &&
          (owner.bits & (StateMoved | StatePending)) == 0)
        return readFrom(
            clang::CharSourceRange::getTokenRange(at->getSourceRange()),
            text(place), *place.root);
    if (holder == nullptr)
      return std::nullopt;
    const auto held = flow.owners.find(Place{.root = holder});
    if (held == flow.owners.end() || held->second.took != state.cause ||
        !held->second.from || !(*held->second.from == located.place) ||
        (held->second.bits & (StateMoved | StatePending)) != 0)
      return std::nullopt;
    return readFrom(clang::CharSourceRange::getTokenRange(at->getSourceRange()),
                    holder->getName().str(), *holder);
  }

  /// Amendment 112: `free(n)`, where the function knows nothing of
  /// `n->next`, takes `n`, and is only called in this file: the call that
  /// gives it a node whose `next` may own a block, or null if each of them
  /// leaves none there. (One that moved it out and did not clear it is an
  /// error at the call.) Nothing for any other.
  [[nodiscard]] std::optional<const clang::CallExpr *>
  givenBelow(const Flow &flow, const Located &released, const Place &field) {
    const auto *parameter =
        llvm::dyn_cast<clang::ParmVarDecl>(released.place.root);
    if (summary != nullptr || parameter == nullptr ||
        !released.place.path.empty() || !isOwnerType(parameter->getType()) ||
        reassigned.contains(parameter) || addressed.contains(parameter) ||
        flow.owners.contains(field) || !onlyCalled(&function))
      return std::nullopt;
    const OwnerSummaries::Taken taken{
        .callee = function.getCanonicalDecl(),
        .parameter = parameter->getFunctionScopeIndex(),
        .path = {field.path.begin(), field.path.end()}};
    const auto [known, added] = summaries.holding.try_emplace(taken, nullptr);
    if (!added)
      return known->second;
    const auto callers = uses().callers.find(taken.callee);
    if (callers == uses().callers.end()) {
      summaries.holding.erase(known);
      return std::nullopt;
    }
    const RuleReport silent = [](clang::SourceLocation, llvm::StringRef,
                                 llvm::StringRef, clang::SourceLocation,
                                 llvm::StringRef) {};
    for (const clang::FunctionDecl *caller : callers->second) {
      if (definitionOf(caller) == nullptr) {
        summaries.holding.erase(known);
        return std::nullopt;
      }
      OwnerSummary made;
      Ownership inner(ast, *caller, unit, silent, summaries, nullptr);
      inner.summary = &made;
      inner.question = &taken;
      inner.run();
      if (!made.settled) {
        summaries.holding.erase(known);
        return std::nullopt;
      }
      if (inner.answer != nullptr) {
        known->second = inner.answer;
        break;
      }
    }
    return known->second;
  }

  /// Whether `call`, of the function that is asked for, may give it a block
  /// in which the owner asked for holds one.
  [[nodiscard]] bool givesHolding(const Flow &flow,
                                  const clang::CallExpr &call) {
    if (question->parameter >= call.getNumArgs())
      return true;
    const clang::Expr *given = call.getArg(question->parameter);
    const Value value = classify(given);
    if (value.kind == Value::Kind::Null)
      return false;
    if (value.kind == Value::Kind::OwnedCall) {
      std::set<Place> nulls;
      nullsOf(given, nulls);
      Place path;
      path.path = {question->path.begin() + 1, question->path.end()};
      return !nulls.contains(path);
    }
    if (value.kind != Value::Kind::Load || !value.place.named ||
        !value.place.owner)
      return true;
    Place place = value.place.place;
    place.path.append(question->path.begin(), question->path.end());
    return (stateOf(flow, place).bits & (StateHolds | StatePending)) != 0;
  }

  /// Something takes the block an owner holds: a call, a store, a return.
  void moveOut(Flow &flow, const Located &located, const clang::Expr *expr,
               How how, const clang::Stmt *by,
               const clang::VarDecl *pending = nullptr) {
    flow.stored.reset();
    forgetAbove(flow);
    if (!checkPath(located, expr, how))
      return;
    loosen(flow, located.place);
    if (const auto *parameter =
            llvm::dyn_cast_or_null<clang::ParmVarDecl>(located.place.root);
        summary != nullptr && parameter != nullptr &&
        located.place.path.empty()) {
      const bool ends = endsBlock(how, by, [&](const clang::Expr *argument) {
        return argument == expr;
      });
      const auto [found, first] = summary->releases.try_emplace(
          parameter->getFunctionScopeIndex(), ends);
      found->second = found->second && ends;
    }
    if (!located.named) {
      checkShare(flow, located, expr, how, by);
      checkSlot(expr, by, how);
      noteEmptied(flow, located);
      if (withinArray)
        forgetElements(flow, located, expr);
      else
        endUnnamed(flow, located, how, by, expr);
      return;
    }
    if ((stateOf(flow, located.place).bits & StateInside) != 0) {
      const std::string name = text(located.place);
      const std::string array =
          insideLocals.lookup(located.place.root)->getName().str();
      error(expr->getExprLoc(), rule::OwnerSource,
            "'" + name + "' may point to '" + array + "' here, which is no " +
                "block of the heap",
            {}, "test it first: 'if (" + name + " != " + array + ")'");
      flow.owners[located.place].bits &= ~StateInside;
    }
    checkShare(flow, located, expr, how, by);
    // (Its load was looked at when it was evaluated: one moved since, by the
    // same statement, is `{p, p}`.)
    if ((stateOf(flow, located.place).bits & StateMoved) != 0)
      useOwner(flow, located, expr);
    // A null owner releases nothing.
    if (emit && how == How::Released &&
        (stateOf(flow, located.place).bits & (StateHolds | StatePending)) !=
            0) {
      const std::string name = text(located.place);
      // The fields of an array's block are its first element's alone.
      const bool array = holdsArray(located);
      llvm::SmallVector<Place, 8> fields;
      if (!array || !wasEmptied(flow, located.place))
        ownerFields(located.type->isPointerType()
                        ? located.type->getPointeeType()
                        : located.type,
                    located.place.with(StepDeref), fields);
      if (!array && located.place.path.empty())
        checkUnions(*located.place.root, *expr);
      for (const Place &field : fields) {
        const OwnerState state = stateOf(flow, field);
        if (!state.mayLeak())
          continue;
        if (array) {
          const std::string inner =
              cat(name, "[i]", text(field, located.place.path.size() + 1));
          error(expr->getExprLoc(), rule::OwnerLeak,
                cat("the elements of '", name, "' may still own blocks when '",
                    name, "' is released: '", inner, "'"),
                {},
                cat("release each element's first: '",
                    freeing(field, inner, state), " ", inner,
                    " = NULL;' for every 'i'"));
          continue;
        }
        const std::string inner = text(field);
        const std::optional<const clang::CallExpr *> given =
            givenBelow(flow, located, field);
        if (given && *given == nullptr)
          continue;
        if (!given && dropsLink(flow, located, field, by))
          continue;
        error(
            expr->getExprLoc(), rule::OwnerLeak,
            cat("'", inner, "' may still own its block when '", name,
                "' is released"),
            given ? locationOf(*given) : clang::SourceLocation(),
            cat(given
                    ? cat("this call gives it a block whose '",
                          text(field, located.place.path.size() + 1).substr(1),
                          "' may own one; ")
                    : std::string(),
                "release '", inner, "' first: '", freeing(field, inner, state),
                "'; or, if it is always null here, say so: 'if (", inner,
                ") abort();'"),
            stoppedWant(state, field, by));
      }
    } else {
      checkWhole(flow, located.place, expr, [&] {
        return cat("'", text(located.place), "' is ", described(how, by));
      });
    }
    const auto [known, added] = flow.owners.try_emplace(located.place);
    OwnerState &state = known->second;
    state.bits = StateMoved;
    state.how = how;
    state.cause = by;
    state.by = located.alias;
    state.past = false;
    if (how == How::Realloc && pending != nullptr) {
      state.bits = StatePending;
      state.pending = pending;
      state.untold = state.untold || (added && !located.place.path.empty());
    } else {
      state.untold = false;
    }
    if (located.place.path.empty()) {
      BorrowState none;
      none.gone = true;
      flow.borrows[located.place.root] = std::move(none);
    }
    eraseBelow(flow, located.place);
    endBelow(flow, located.place, how, by);
  }

  /// A struct is not moved, passed or left while an owner in it is moved.
  void checkWhole(const Flow &flow, const Place &place, const clang::Expr *at,
                  const std::function<std::string()> &what) {
    if (!emit || explained.contains(place.root))
      return;
    for (const auto &[inner, state] : flow.owners) {
      if (!place.covers(inner) || inner == place ||
          (state.bits & StateMoved) == 0 || inner == refilled ||
          llvm::is_contained(filledLate, inner) ||
          releasedAbove(flow, inner, place))
        continue;
      std::optional<Want> lent = lentTo(state.cause, inner);
      const std::string name = text(inner);
      error(at->getExprLoc(), rule::OwnerMoved,
            cat(what(), " while '", name,
                "' was moved out of it and not assigned"),
            locationOf(state.cause),
            cat("'", name, "' was moved here; before this, assign it: '",
                assignmentAfter(inner, state.cause)),
            lent ? std::move(lent) : clearWant(inner, state.cause, state.how));
      return;
    }
  }

  /// Whether an owner between `top` (excluded) and `inner` (excluded) was
  /// moved or released: what is below it no longer matters.
  [[nodiscard]] static bool releasedAbove(const Flow &flow, const Place &inner,
                                          const Place &top) {
    for (std::size_t length = top.path.size() + 1; length < inner.path.size();
         ++length) {
      Place prefix{
          .root = inner.root,
          .path = {inner.path.begin(),
                   inner.path.begin() + static_cast<std::ptrdiff_t>(length)}};
      if (const auto found = flow.owners.find(prefix);
          found != flow.owners.end() && (found->second.bits & StateMoved) != 0)
        return true;
    }
    return false;
  }

  /// The borrows that were given a block of their own, which is an error
  /// already: what is then done with it through them is no other one.
  llvm::SmallPtrSet<const clang::VarDecl *, 4> lostBlocks;

  [[nodiscard]] bool lost(const clang::Expr *borrow) const {
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(borrow->IgnoreParenCasts());
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    return variable != nullptr && lostBlocks.contains(variable);
  }

  /// `owner-path`: an owner is moved, released or replaced only along the
  /// path that owns it.
  bool checkPath(const Located &located, const clang::Expr *expr, How how) {
    if (located.barrier == Barrier::None)
      return true;
    const std::string name = text(expr);
    const std::string base =
        located.barrierAt != nullptr ? text(located.barrierAt) : name;
    const char *verb = how == How::Replaced ? "replaced" : "moved or released";
    switch (located.barrier) {
    case Barrier::Const:
      error(expr->getExprLoc(), rule::OwnerPath,
            "'" + name + "' is reached through a pointer to const ('" + base +
                "') and cannot be " + verb,
            {},
            "take the parameter without 'const' if the function changes "
            "its owners");
      return false;
    // RFC 0062: what is borrowed there is kept.
    case Barrier::Reference:
    case Barrier::Global:
    case Barrier::None:
      return true;
    }
    return true;
  }

  /// Amendment 53: whether the block or the place that `given` points to was
  /// reached through a pointer to `const`, which `then` would change.
  [[nodiscard]] bool throughConst(const clang::Expr *given) const {
    const clang::QualType pointee = pointeeGiven(given);
    const clang::Expr *e = stripCasts(given);
    const Value value = classify(given);
    // (One that takes the block over has it, whatever it says of it.)
    const bool own = isOwnerType(e->getType()) ||
                     (value.kind == Value::Kind::Load && value.place.owner &&
                      value.place.barrier == Barrier::None);
    return (!own && !pointee.isNull() && pointee.isConstQualified() &&
            owns(pointee)) ||
           (((value.kind == Value::Kind::Load && value.place.owner) ||
             value.kind == Value::Kind::Address) &&
            value.place.known && value.place.barrier == Barrier::Const);
  }

  /// A call that may change the owners below `arm` is given it by a function
  /// that only borrows them.
  bool checkConst(const clang::Expr &arm, const clang::CallExpr &call,
                  unsigned index) {
    if (!throughConst(&arm))
      return true;
    error(arm.getExprLoc(), rule::OwnerPath,
          "'" + text(&arm) + "' is reached through a pointer to const, and '" +
              calleeName(call) +
              "' may change the owners below what it points to",
          {},
          "take the parameter without 'const' if the function changes its "
          "owners, or declare the parameter " +
              (call.getDirectCallee() != nullptr
                   ? cat("of '", calleeName(call), "' 'const'")
                   : constOf(call, index)) +
              " if it changes none",
          fixes != nullptr && emit ? constWant(call, index, ast)
                                   : std::nullopt);
    return false;
  }

  /// Amendment 118: whether what a function of `types` returns, a pointer to
  /// `result` through which owners may change, is taken to point below its
  /// parameter `i`, a pointer to `const`: the one it says, or, if it says none,
  /// any that leads there where no other pointer does.
  struct Signature {
    llvm::SmallVector<clang::QualType, 6> types;
    llvm::SmallVector<bool, 6> bound;
    clang::QualType result;
  };
  [[nodiscard]] bool leadsToResult(const Signature &of, unsigned i) const {
    const clang::QualType type = of.types[i];
    if (type.isNull() || !type->isPointerType() ||
        !owns(type->getPointeeType()))
      return false;
    const clang::RecordDecl *result = of.result->getAsRecordDecl();
    const clang::RecordDecl *given = type->getPointeeType()->getAsRecordDecl();
    return result == nullptr ||
           (given != nullptr &&
            given->getCanonicalDecl() == result->getCanonicalDecl()) ||
           leadsTo(type->getPointeeType(),
                   llvm::cast<clang::RecordDecl>(result->getCanonicalDecl()));
  }
  [[nodiscard]] bool returnsConst(const Signature &of, unsigned i) const {
    if (!leadsToResult(of, i) ||
        !of.types[i]->getPointeeType().isConstQualified())
      return false;
    if (llvm::is_contained(of.bound, true))
      return of.bound[i];
    for (unsigned other = 0; other < of.types.size(); ++other)
      if (leadsToResult(of, other) &&
          !of.types[other]->getPointeeType().isConstQualified())
        return false;
    return true;
  }

  /// Whether a function with the result `type` may give a pointer through
  /// which owners change.
  [[nodiscard]] bool returnsChanging(clang::QualType type) const {
    return type->isPointerType() && !isOwnerType(type) &&
           !type->getPointeeType().isConstQualified() &&
           (owns(type->getPointeeType()) || type->isVoidPointerType());
  }

  /// The argument of `call`, reached through a pointer to `const` here, that
  /// its result, through which owners may change, points below; null if none.
  [[nodiscard]] const clang::Expr *
  constGiven(const clang::CallExpr &call) const {
    if (!returnsChanging(call.getType()) || rowOf(call).entry != nullptr)
      return nullptr;
    const clang::FunctionDecl *callee = call.getDirectCallee();
    Signature of;
    of.result = call.getType()->getPointeeType();
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      of.types.push_back(parameterType(call, i));
      of.bound.push_back(
          callee != nullptr && i < callee->getNumParams() &&
          callee->getParamDecl(i)->hasAttr<clang::LifetimeBoundAttr>());
    }
    for (unsigned i = 0; i < call.getNumArgs(); ++i)
      if (returnsConst(of, i) && throughConst(call.getArg(i)))
        return call.getArg(i);
    return nullptr;
  }

  using Locals = llvm::SmallPtrSet<const clang::VarDecl *, 4>;

  /// Whether every use of `local`, which nothing else can change, is as
  /// `onlyReads` says.
  [[nodiscard]] bool onlyReads(const clang::VarDecl &local,
                               Locals &seen) const {
    if (!local.hasLocalStorage() || addressed.contains(&local) ||
        !local.getType()->isPointerType())
      return false;
    if (!seen.insert(&local).second)
      return true;
    bool reads = true;
    forEachStatement(function.getBody(), [&](const clang::Stmt *statement) {
      const auto *use = llvm::dyn_cast<clang::DeclRefExpr>(statement);
      if (!reads || use == nullptr || use->getDecl() != &local)
        return;
      const auto *load = llvm::dyn_cast_or_null<clang::ImplicitCastExpr>(
          parents.getParentIgnoreParens(use));
      const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(
          parents.getParentIgnoreParens(use));
      reads = load != nullptr && load->getCastKind() == clang::CK_LValueToRValue
                  ? onlyReads(load, seen)
                  : assign != nullptr &&
                        assign->getOpcode() == clang::BO_Assign &&
                        assign->getLHS()->IgnoreParens() == use;
    });
    return reads;
  }

  /// Whether `value`, a pointer through which owners may change to what is
  /// `const`, is only read through, compared, or made
  /// a pointer to `const`; so is what it is stored in, if a local.
  [[nodiscard]] bool onlyReads(const clang::Expr *value, Locals &seen) const {
    const clang::Expr *at = value;
    while (true) {
      const clang::Stmt *above = parents.getParent(at);
      const auto *expression = llvm::dyn_cast_or_null<clang::Expr>(above);
      if (const auto *cast =
              llvm::dyn_cast_or_null<clang::CastExpr>(expression)) {
        const clang::QualType type = cast->getType();
        if (!type->isPointerType() ||
            type->getPointeeType().isConstQualified() ||
            (!type->isVoidPointerType() && !owns(type->getPointeeType()) &&
             !isOwnerType(type)))
          return true;
        at = cast;
        continue;
      }
      if (llvm::isa_and_nonnull<clang::ParenExpr>(expression)) {
        at = expression;
        continue;
      }
      if (const auto *choice =
              llvm::dyn_cast_or_null<clang::AbstractConditionalOperator>(
                  expression)) {
        if (choice->getCond() == at)
          return true;
        at = choice;
        continue;
      }
      if (const auto *member =
              llvm::dyn_cast_or_null<clang::MemberExpr>(expression)) {
        // (What it refers to is not its own.)
        if (!owns(member->getType()))
          return true;
        at = member;
        continue;
      }
      if (const auto *binary =
              llvm::dyn_cast_or_null<clang::BinaryOperator>(expression)) {
        if (binary->getOpcode() == clang::BO_Comma && binary->getRHS() == at) {
          at = binary;
          continue;
        }
        if (binary->getOpcode() != clang::BO_Assign)
          return true;
        const clang::VarDecl *to = variableOf(binary->getLHS());
        return binary->getRHS() == at && to != nullptr && onlyReads(*to, seen);
      }
      if (const auto *unary =
              llvm::dyn_cast_or_null<clang::UnaryOperator>(expression)) {
        if (unary->getOpcode() == clang::UO_LNot)
          return true;
        at = unary;
        continue;
      }
      if (const auto *subscript =
              llvm::dyn_cast_or_null<clang::ArraySubscriptExpr>(expression)) {
        at = subscript;
        continue;
      }
      if (const auto *declared =
              llvm::dyn_cast_or_null<clang::DeclStmt>(above)) {
        for (const clang::Decl *each : declared->decls())
          if (const auto *local = llvm::dyn_cast<clang::VarDecl>(each);
              local != nullptr && local->getInit() == at)
            return onlyReads(*local, seen);
        return false;
      }
      // (A result is below that parameter for the callers too: the function's
      // declaration says so, or its body, amendment 24 of RFC 0041.)
      return expression == nullptr;
    }
  }
  [[nodiscard]] bool onlyReads(const clang::Expr *value) const {
    Locals seen;
    return onlyReads(value, seen);
  }

  /// Amendment 118: a call that gives back, as a pointer through which owners
  /// may change, what it was given as `const`.
  void checkConstResults(const clang::Stmt *body) {
    forEachStatement(body, [&](const clang::Stmt *statement) {
      const auto *call = llvm::dyn_cast<clang::CallExpr>(statement);
      const clang::Expr *given = call == nullptr ? nullptr : constGiven(*call);
      if (given == nullptr || onlyReads(call))
        return;
      error(call->getExprLoc(), rule::OwnerPath,
            cat("'", calleeName(*call), "' returns a pointer to what '",
                text(stripCasts(given)),
                "' points to, which is const, and the owners below it could "
                "change through it"),
            {},
            "make it a pointer to 'const' here, or take the parameter without "
            "'const' if the function changes its owners");
    });
  }

  /// Amendment 53: a pointer to `const` is not made one through which owners
  /// change: a caller goes by the `const`. (A result may be: it points below
  /// what the caller gave, which knows whether that is `const`.)
  void checkConstKept(const clang::Stmt *body) {
    const llvm::SaveAndRestore<bool> reporting(emit, true);
    checkConstResults(body);
    eachGiven(body, [&](clang::QualType taken, const clang::Expr *value,
                        const std::string &destination, const clang::Decl *,
                        unsigned) {
      if (taken.isNull() || value == nullptr || !taken->isPointerType() ||
          taken->getPointeeType().isConstQualified() ||
          (!owns(taken->getPointeeType()) &&
           // (Amendment 143: a handle becomes any pointer again.)
           !taken->isVoidPointerType()))
        return;
      const clang::Stmt *above =
          // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
          parents.getParentIgnoreParenCasts(const_cast<clang::Expr *>(value));
      if (llvm::isa_and_nonnull<clang::CallExpr, clang::ReturnStmt>(above))
        return;
      eachValue(value, [&](const clang::Expr *each) {
        const clang::QualType pointee = pointeeGiven(each);
        if (pointee.isNull() || !pointee.isConstQualified() ||
            (!owns(pointee) && !pointee->isVoidType()) ||
            isOwnerType(stripCasts(each)->getType()) ||
            each->IgnoreParenCasts()->isNullPointerConstant(
                ast, clang::Expr::NPC_ValueDependentIsNotNull) ||
            onlyReads(each))
          return;
        error(each->getExprLoc(), rule::OwnerPath,
              "'" + text(each->IgnoreParenImpCasts()) +
                  "' points to const, and " + destination +
                  " would let the owners below it change",
              {},
              "declare it a pointer to 'const' too, or take the parameter "
              "without 'const' if the function changes its owners");
      });
    });
  }

  /// The statement of a compound that `expression` is part of.
  [[nodiscard]] std::pair<const clang::CompoundStmt *, const clang::Stmt *>
  statementOf(const clang::Stmt *expression) const {
    const clang::Stmt *current = expression;
    while (current != nullptr) {
      const clang::Stmt *parent = parents.getParent(current);
      if (parent == nullptr)
        return {};
      if (const auto *compound = llvm::dyn_cast<clang::CompoundStmt>(parent))
        return {compound, current};
      current = parent;
    }
    return {};
  }

  /// Whether two lvalues name one slot: the same expression, `--n` or
  /// `n++` in the first standing for `n` in the second.
  [[nodiscard]] bool sameSlot(const clang::Expr *a,
                              const clang::Expr *b) const {
    a = a->IgnoreParenImpCasts();
    b = b->IgnoreParenImpCasts();
    if (const auto *step = llvm::dyn_cast<clang::UnaryOperator>(a);
        step != nullptr && step->isIncrementDecrementOp())
      return sameSlot(step->getSubExpr(), b);
    if (a->getStmtClass() != b->getStmtClass())
      return false;
    if (const auto *x = llvm::dyn_cast<clang::DeclRefExpr>(a))
      return x->getDecl() == llvm::cast<clang::DeclRefExpr>(b)->getDecl();
    if (const auto *x = llvm::dyn_cast<clang::MemberExpr>(a)) {
      const auto *y = llvm::cast<clang::MemberExpr>(b);
      return x->getMemberDecl() == y->getMemberDecl() &&
             x->isArrow() == y->isArrow() &&
             sameSlot(x->getBase(), y->getBase());
    }
    if (const auto *x = llvm::dyn_cast<clang::ArraySubscriptExpr>(a)) {
      const auto *y = llvm::cast<clang::ArraySubscriptExpr>(b);
      return sameSlot(x->getBase(), y->getBase()) &&
             sameSlot(x->getIdx(), y->getIdx());
    }
    if (const auto *x = llvm::dyn_cast<clang::UnaryOperator>(a))
      return x->getOpcode() ==
                 llvm::cast<clang::UnaryOperator>(b)->getOpcode() &&
             sameSlot(x->getSubExpr(),
                      llvm::cast<clang::UnaryOperator>(b)->getSubExpr());
    if (const auto *x = llvm::dyn_cast<clang::IntegerLiteral>(a))
      return x->getValue() == llvm::cast<clang::IntegerLiteral>(b)->getValue();
    if (const auto *x = llvm::dyn_cast<clang::BinaryOperator>(a)) {
      const auto *y = llvm::cast<clang::BinaryOperator>(b);
      return x->getOpcode() == y->getOpcode() &&
             sameSlot(x->getLHS(), y->getLHS()) &&
             sameSlot(x->getRHS(), y->getRHS());
    }
    return false;
  }

  /// Whether the expression statement `statement` can come between the move
  /// out of `slot` and its assignment: it only releases blocks and assigns
  /// values, calls nothing else, reads no place that could be the slot, and
  /// leaves what names the slot alone.
  [[nodiscard]] bool keepsAway(const clang::Stmt *statement,
                               const clang::Expr *slot) const {
    if (!llvm::isa<clang::Expr>(statement))
      return false;
    const clang::Expr *place = slot->IgnoreParenImpCasts();
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(place);
    const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(place);
    if (member == nullptr && element == nullptr)
      return false;
    llvm::DenseSet<const clang::ValueDecl *> names;
    forEachStatement(place, [&](const clang::Stmt *each) {
      if (each == member)
        return;
      if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(each))
        names.insert(reference->getDecl());
      else if (const auto *field = llvm::dyn_cast<clang::MemberExpr>(each))
        names.insert(field->getMemberDecl());
    });
    const auto changes = [&](const clang::Expr *lvalue) {
      const clang::Expr *at = lvalue->IgnoreParens();
      if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(at))
        return names.contains(reference->getDecl());
      if (const auto *field = llvm::dyn_cast<clang::MemberExpr>(at))
        return names.contains(field->getMemberDecl());
      return true;
    };
    const auto dereferences = [](const clang::Stmt *each) {
      const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(each);
      return unary != nullptr && unary->getOpcode() == clang::UO_Deref;
    };
    bool away = true;
    forEachStatement(statement, [&](const clang::Stmt *each) {
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each))
        away = away && call->getNumArgs() == 1 &&
               effectOf(*call, 0) == Effect::Release;
      else if (const auto *field = llvm::dyn_cast<clang::MemberExpr>(each);
               field != nullptr && member != nullptr)
        away = away && field->getMemberDecl() != member->getMemberDecl();
      else if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
               assign != nullptr && assign->isAssignmentOp())
        away = away && !changes(assign->getLHS()) &&
               !assign->getType()->isRecordType();
      else if (const auto *step = llvm::dyn_cast<clang::UnaryOperator>(each);
               step != nullptr && step->isIncrementDecrementOp())
        away = away && !changes(step->getSubExpr());
      else if (llvm::isa<clang::StmtExpr>(each) ||
               (element != nullptr &&
                (llvm::isa<clang::ArraySubscriptExpr>(each) ||
                 dereferences(each))))
        away = false;
    });
    return away;
  }

  /// Whether nothing in `statement`, which may loop and branch, can read
  /// `slot`, which was moved out, or leave the function: what it calls only
  /// takes blocks over (or, where `library`, is any library function), and it
  /// names nothing that could be the slot. (A function of the program may
  /// reach a global.)
  [[nodiscard]] bool leavesAlone(const clang::Stmt *statement,
                                 const clang::Expr *slot,
                                 bool library = false) const {
    if (statement == nullptr)
      return true;
    const clang::Expr *place = slot->IgnoreParenImpCasts();
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(place);
    const auto *variable = llvm::dyn_cast<clang::DeclRefExpr>(place);
    llvm::DenseSet<const clang::Decl *> names;
    forEachStatement(place, [&](const clang::Stmt *each) {
      if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(each))
        names.insert(reference->getDecl());
      else if (const auto *field = llvm::dyn_cast<clang::MemberExpr>(each))
        names.insert(field->getMemberDecl());
    });
    const auto changes = [&](const clang::Expr *lvalue) {
      const clang::Expr *at = lvalue->IgnoreParens();
      if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(at))
        return names.contains(reference->getDecl());
      const auto *field = llvm::dyn_cast<clang::MemberExpr>(at);
      return field == nullptr || names.contains(field->getMemberDecl());
    };
    const bool global = llvm::any_of(names, [](const clang::Decl *name) {
      const auto *named = llvm::dyn_cast<clang::VarDecl>(name);
      return named != nullptr && named->hasGlobalStorage();
    });
    const auto takes = [&](const clang::CallExpr &call) {
      if (call.getNumArgs() != 1)
        return false;
      const Effect effect = effectOf(call, 0);
      return effect == Effect::Release ||
             (effect == Effect::Consume && !global);
    };
    bool alone = true;
    forEachStatement(statement, [&](const clang::Stmt *each) {
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each)) {
        alone = alone &&
                ((library && rowOf(*call).entry != nullptr) || takes(*call));
      } else if (const auto *field = llvm::dyn_cast<clang::MemberExpr>(each)) {
        alone = alone && (member == nullptr ||
                          field->getMemberDecl() != member->getMemberDecl());
      } else if (const auto *reference =
                     llvm::dyn_cast<clang::DeclRefExpr>(each)) {
        alone = alone && (variable == nullptr ||
                          reference->getDecl() != variable->getDecl());
      } else if (llvm::isa<clang::ArraySubscriptExpr>(each) ||
                 (llvm::isa<clang::UnaryOperator>(each) &&
                  llvm::cast<clang::UnaryOperator>(each)->getOpcode() ==
                      clang::UO_Deref)) {
        // (One that names a block's owner may be the slot by another name.)
        const clang::QualType type = llvm::cast<clang::Expr>(each)->getType();
        alone = alone && !isOwnerType(type) && !holdsOwners(type);
      } else if (const auto *assign =
                     llvm::dyn_cast<clang::BinaryOperator>(each);
                 assign != nullptr && assign->isAssignmentOp()) {
        alone = alone && !changes(assign->getLHS()) &&
                !assign->getType()->isRecordType();
      } else if (const auto *step = llvm::dyn_cast<clang::UnaryOperator>(each);
                 step != nullptr && step->isIncrementDecrementOp()) {
        alone = alone && !changes(step->getSubExpr());
      } else if (llvm::isa<clang::ReturnStmt, clang::GotoStmt,
                           clang::IndirectGotoStmt, clang::LabelStmt,
                           clang::StmtExpr>(each)) {
        alone = false;
      }
    });
    return alone;
  }

  /// Whether what runs after `by`, up to the end of the statement of
  /// `compound` that it is in, leaves `slot` alone: `for (n = l->head; n; n =
  /// next) { next = n->next; free(n); }`, `if ((n = l->head)) free(n);`.
  [[nodiscard]] bool restKeepsAway(const clang::Stmt *by,
                                   const clang::CompoundStmt *compound,
                                   const clang::Expr *slot) const {
    const clang::Stmt *child = by;
    for (const clang::Stmt *parent = parents.getParent(child);
         parent != nullptr && parent != compound;
         child = parent, parent = parents.getParent(child)) {
      if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(parent)) {
        if (child != branch->getThen() && child != branch->getElse() &&
            (!leavesAlone(branch->getThen(), slot) ||
             !leavesAlone(branch->getElse(), slot)))
          return false;
      } else if (const auto *loop = llvm::dyn_cast<clang::ForStmt>(parent)) {
        if (child != loop->getInit() || !leavesAlone(loop->getCond(), slot) ||
            !leavesAlone(loop->getInc(), slot) ||
            !leavesAlone(loop->getBody(), slot))
          return false;
      } else if (llvm::isa<clang::WhileStmt, clang::DoStmt, clang::SwitchStmt,
                           clang::ReturnStmt>(parent)) {
        return false;
      } else if (llvm::isa<clang::Expr>(parent)) {
        if (const auto *call = llvm::dyn_cast<clang::CallExpr>(parent);
            call != nullptr && rowOf(*call).entry == nullptr)
          return false;
        for (const clang::Stmt *other : parent->children())
          if (other != child && !leavesAlone(other, slot, /*library=*/true))
            return false;
      }
    }
    return true;
  }

  /// The path of the member of `slot` that `lvalue` names, if it is one.
  [[nodiscard]] std::optional<Place> memberOf(const clang::Expr *lvalue,
                                              const clang::Expr *slot) const {
    const clang::Expr *at = lvalue->IgnoreParenImpCasts();
    if (sameSlot(slot, at))
      return Place{};
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(at);
    if (member == nullptr)
      return std::nullopt;
    const auto *field =
        llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    if (field == nullptr)
      return std::nullopt;
    if (member->isArrow()) {
      // `p->name` for the slot `*p`.
      const auto *deref =
          llvm::dyn_cast<clang::UnaryOperator>(slot->IgnoreParenImpCasts());
      if (deref == nullptr || deref->getOpcode() != clang::UO_Deref ||
          !sameSlot(deref->getSubExpr(), member->getBase()))
        return std::nullopt;
      return Place{}.with(stepOf(field));
    }
    const std::optional<Place> base = memberOf(member->getBase(), slot);
    return base ? std::optional(base->with(stepOf(field))) : std::nullopt;
  }

  /// Whether `value`, which is about to be stored over `slot`, reads the
  /// slot, or gives a call what the slot is reached from.
  [[nodiscard]] bool readsSlot(const clang::Expr *value,
                               const clang::Expr *slot) const {
    llvm::SmallVector<const clang::Expr *, 4> path;
    for (const clang::Expr *at = slot->IgnoreParenImpCasts(); at != nullptr;) {
      path.push_back(at);
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(at))
        at = member->getBase()->IgnoreParenImpCasts();
      else if (const auto *element =
                   llvm::dyn_cast<clang::ArraySubscriptExpr>(at))
        at = element->getBase()->IgnoreParenImpCasts();
      else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(at);
               unary != nullptr && unary->getOpcode() == clang::UO_Deref)
        at = unary->getSubExpr()->IgnoreParenImpCasts();
      else
        at = nullptr;
    }
    bool reads = false;
    forEachStatement(value, [&](const clang::Stmt *each) {
      const auto *e = llvm::dyn_cast<clang::Expr>(each);
      if (e == nullptr || reads)
        return;
      reads = sameSlot(slot, e);
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e))
        for (const clang::Expr *argument : call->arguments()) {
          argument = argument->IgnoreParenCasts();
          if (const auto *address =
                  llvm::dyn_cast<clang::UnaryOperator>(argument);
              address != nullptr && address->getOpcode() == clang::UO_AddrOf)
            argument = address->getSubExpr();
          reads = reads || llvm::any_of(path, [&](const clang::Expr *base) {
                    return sameSlot(base, argument);
                  });
        }
    });
    return reads;
  }

  /// `for (T *e = slot; e; …)`: the loop that `by`, its start, moves `slot`
  /// into a local for, and whose condition is that the local is not null:
  /// the loop's body runs unless the slot held null.
  [[nodiscard]] const clang::ForStmt *startOf(const clang::Expr *slot,
                                              const clang::Stmt *by) const {
    const clang::Stmt *start = by;
    while (llvm::isa_and_nonnull<clang::Expr, clang::DeclStmt>(
        parents.getParent(start)))
      start = parents.getParent(start);
    const auto *loop =
        llvm::dyn_cast_or_null<clang::ForStmt>(parents.getParent(start));
    if (loop == nullptr || loop->getInit() != start ||
        loop->getCond() == nullptr)
      return nullptr;
    const auto holds = [&](const clang::Expr *value) {
      return value != nullptr &&
             value->IgnoreParenCasts() == slot->IgnoreParenCasts();
    };
    const clang::VarDecl *holder = nullptr;
    if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(start)) {
      for (const clang::Decl *each : declared->decls())
        if (const auto *local = llvm::dyn_cast<clang::VarDecl>(each);
            local != nullptr && holds(local->getInit()))
          holder = local;
    } else if (const auto *assign =
                   llvm::dyn_cast<clang::BinaryOperator>(start);
               assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
               holds(assign->getRHS())) {
      holder = takenBy(assign);
    }
    const clang::Expr *condition = loop->getCond()->IgnoreParenImpCasts();
    if (const auto *compared = llvm::dyn_cast<clang::BinaryOperator>(condition);
        compared != nullptr && compared->getOpcode() == clang::BO_NE) {
      if (classify(compared->getRHS()).kind == Value::Kind::Null)
        condition = compared->getLHS()->IgnoreParenImpCasts();
      else if (classify(compared->getLHS()).kind == Value::Kind::Null)
        condition = compared->getRHS()->IgnoreParenImpCasts();
    }
    const auto *tested = llvm::dyn_cast<clang::DeclRefExpr>(condition);
    return holder != nullptr && tested != nullptr &&
                   tested->getDecl() == holder && !addressed.contains(holder)
               ? loop
               : nullptr;
  }

  /// Whether the statements after `by`, which moved the owners out of
  /// `slot`, assign them before anything can see the slot: the next one, or
  /// one after others that keep away from it. A struct's owners may each
  /// have their own assignment, a tagged union's its tag's.
  [[nodiscard]] bool assignedNext(const clang::Expr *slot,
                                  const clang::Stmt *by) const {
    // `a[i] = grow(a[i]);`, and `a[i] = a[i]` (the pair of a count that
    // shrank): what moves from the slot assigns it, wherever it stands
    // (`if (n > size) p = grow(p, n);`, `if ((p = grow(p, n)) == NULL)`).
    for (const clang::Stmt *each = by; llvm::isa_and_nonnull<clang::Expr>(each);
         each = parents.getParent(each))
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
          assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
          sameSlot(slot, assign->getLHS()))
        return true;
    const clang::ForStmt *loop = startOf(slot, by);
    // (`T *a = v[i], *b = v[i];`: what the same declaration goes on with.)
    if (const auto *all =
            llvm::dyn_cast_or_null<clang::DeclStmt>(parents.getParent(by));
        all != nullptr && llvm::isa<clang::DeclStmt>(by)) {
      const auto *own = llvm::find(
          all->decls(), llvm::cast<clang::DeclStmt>(by)->getSingleDecl());
      for (const clang::Decl *next :
           llvm::make_range(std::next(own), all->decl_end()))
        if (const auto *local = llvm::dyn_cast<clang::VarDecl>(next);
            local != nullptr && local->getInit() != nullptr &&
            !keepsAway(local->getInit(), slot))
          return false;
    }
    if (loop != nullptr)
      if (const auto *body =
              llvm::dyn_cast<clang::CompoundStmt>(loop->getBody());
          body != nullptr && assignedFrom(slot, *body, body->body_begin()))
        return true;
    // (The CFG makes a statement of its own for each of several
    // declarations: it may have no parent.)
    const clang::Stmt *from = parents.getParent(by) != nullptr ? by : slot;
    const auto [compound, statement] = statementOf(from);
    if (compound == nullptr || !restKeepsAway(from, compound, slot))
      return false;
    const auto *it = llvm::find(compound->body(), statement);
    return it != compound->body_end() &&
           (assignedFrom(slot, *compound, std::next(it)) ||
            removedAt(slot, from));
  }

  /// Amendment 134: the statement after `by` that assigns `node->link`,
  /// whichever branch of an `if` `by` is in, if nothing in between can see the
  /// link: `if (…) t->root = y; else …; y->left = x;`.
  [[nodiscard]] const clang::BinaryOperator *
  filledLater(const clang::VarDecl *node, std::uintptr_t link,
              const clang::Stmt *by) const {
    llvm::SmallVector<const clang::Stmt *, 4> between;
    const clang::Stmt *child = by;
    for (const clang::Stmt *parent = parents.getParent(child);
         parent != nullptr; child = parent, parent = parents.getParent(child)) {
      if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(parent)) {
        if (child != branch->getThen() && child != branch->getElse())
          return nullptr;
        continue;
      }
      const auto *compound = llvm::dyn_cast<clang::CompoundStmt>(parent);
      if (compound == nullptr)
        return nullptr;
      for (const clang::Stmt *next :
           llvm::make_range(std::next(llvm::find(compound->body(), child)),
                            compound->body_end())) {
        const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(next);
        const auto *target =
            assign == nullptr || assign->getOpcode() != clang::BO_Assign
                ? nullptr
                : llvm::dyn_cast<clang::MemberExpr>(
                      assign->getLHS()->IgnoreParens());
        if (target != nullptr && target->isArrow() &&
            variableOf(target->getBase()->IgnoreParenImpCasts()) == node &&
            stepOf(llvm::dyn_cast<clang::FieldDecl>(target->getMemberDecl())) ==
                link)
          return leavesAlone(assign->getRHS(), target) &&
                         llvm::all_of(between,
                                      [&](const clang::Stmt *each) {
                                        return leavesAlone(each, target);
                                      })
                     ? assign
                     : nullptr;
        between.push_back(next);
      }
    }
    return nullptr;
  }

  /// The owners in the block of `y`, moved out of it, where `assign` stores `y`
  /// and a later statement assigns them.
  [[nodiscard]] std::map<Place, OwnerState>
  holesIn(const Flow &flow, const clang::BinaryOperator &assign) const {
    std::map<Place, OwnerState> holes;
    const clang::VarDecl *node =
        variableOf(assign.getRHS()->IgnoreParenCasts());
    if (node == nullptr || !isOwnerVariable(*node) ||
        !node->hasLocalStorage() || addressed.contains(node))
      return holes;
    for (const auto &[place, state] : flow.owners)
      if (place.root == node && place.path.size() == 2 &&
          place.path.front() == StepDeref && place.path.back() != StepDeref &&
          place.path.back() != StepIndex && (state.bits & StateMoved) != 0 &&
          filledLater(node, place.path.back(), &assign) != nullptr)
        holes.emplace(place, state);
    return holes;
  }

  /// `y->left = x;`, where `y` borrows since it was stored, and its `left` was
  /// moved out before.
  void fillHole(Flow &flow, const clang::BinaryOperator &assign) {
    const auto *target =
        llvm::dyn_cast<clang::MemberExpr>(assign.getLHS()->IgnoreParens());
    const auto *field =
        target == nullptr || !target->isArrow()
            ? nullptr
            : llvm::dyn_cast<clang::FieldDecl>(target->getMemberDecl());
    const clang::VarDecl *node =
        field == nullptr ? nullptr
                         : variableOf(target->getBase()->IgnoreParenImpCasts());
    if (node == nullptr)
      return;
    const auto hole = flow.owners.find(
        Place{.root = node}.with(StepDeref).with(stepOf(field)));
    if (hole == flow.owners.end())
      return;
    const Located located = placeOf(target);
    // (Below a reference no store is checked; of this one, all is known.)
    if (!located.named && (hole->second.bits & StateMoved) != 0)
      dropCheck(flow, hole->first, target, "is assigned over", &assign);
    if (!located.known || located.place == hole->first)
      return;
    const OwnerState state = hole->second;
    flow.owners.erase(hole);
    flow.owners.insert_or_assign(located.place, state);
  }

  /// Amendment 29: whether `call`, a `memmove` within an array, writes the
  /// element that `slot` is, or is in, first: `memmove(&a[i], &a[i + 1], …)`
  /// after `free(a[i].name)`. If it moves none, the compiler clears that one.
  [[nodiscard]] bool closesGap(const clang::CallExpr &call,
                               const clang::Expr *slot) const {
    if (!movesElements(call, ast))
      return false;
    const clang::Expr *to = call.getArg(0)->IgnoreParenImpCasts();
    bool first = false;
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(to);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf) {
      first = memberOf(slot, address->getSubExpr()).has_value();
    } else if (const clang::ArraySubscriptExpr *element = elementOf(slot)) {
      // (`memmove(a + i, …)`, and `memmove(a, …)` for `a[0]`.)
      const auto *sum = llvm::dyn_cast<clang::BinaryOperator>(to);
      clang::Expr::EvalResult at;
      first = sum != nullptr
                  ? sum->getOpcode() == clang::BO_Add &&
                        sameSlot(element->getBase(), sum->getLHS()) &&
                        sameSlot(element->getIdx(), sum->getRHS())
                  : sameSlot(element->getBase(), to) &&
                        element->getIdx()->EvaluateAsInt(at, ast) &&
                        at.Val.getInt() == 0;
    } else {
      // (`struct item *it = &a[i]; free(it->name); memmove(it, it + 1, …)`.)
      const clang::Expr *base = slot->IgnoreParenImpCasts();
      while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(base)) {
        base = member->getBase()->IgnoreParenImpCasts();
        if (member->isArrow()) {
          first = sameSlot(base, to);
          break;
        }
      }
    }
    if (first && emit)
      unit.closes.push_back(&call);
    return first;
  }

  /// Whether the statements of `compound` from `it` on assign `slot` before
  /// anything can read it.
  [[nodiscard]] bool
  assignedFrom(const clang::Expr *slot, const clang::CompoundStmt &compound,
               clang::CompoundStmt::const_body_iterator it) const {
    llvm::SmallVector<Place, 8> left;
    if (slot->getType()->isRecordType())
      ownerFields(slot->getType(), Place{}, left, Members::Any);
    for (; it != compound.body_end(); ++it) {
      const clang::Stmt *next = *it;
      if (const auto *expression = llvm::dyn_cast<clang::Expr>(next))
        next = expression->IgnoreParenImpCasts();
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(next);
          call != nullptr && isFill(*call)) {
        const auto *address = llvm::dyn_cast<clang::UnaryOperator>(
            call->getArg(0)->IgnoreParenCasts());
        return address != nullptr && address->getOpcode() == clang::UO_AddrOf &&
               sameSlot(slot, address->getSubExpr());
      }
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(next);
          call != nullptr && closesGap(*call, slot))
        return true;
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(next);
          assign != nullptr && assign->getOpcode() == clang::BO_Assign) {
        // (`a[i] = a[n];` for the slot `a[i].name`.)
        if (memberOf(slot, assign->getLHS()))
          return !readsSlot(assign->getRHS(), slot);
        if (const std::optional<Place> member =
                memberOf(assign->getLHS(), slot)) {
          // (`x = a[i]; a[i] = a[i];` leaves it as it was.)
          if (member->path.empty())
            return !readsSlot(assign->getRHS(), slot);
          const auto *target = llvm::dyn_cast<clang::MemberExpr>(
              assign->getLHS()->IgnoreParenImpCasts());
          const auto *field =
              target != nullptr
                  ? llvm::dyn_cast<clang::FieldDecl>(target->getMemberDecl())
                  : nullptr;
          llvm::SmallVector<Place, 2> cleared{*member};
          if (field != nullptr)
            for (const TaggedUnion &tagged : taggedBy(*field)) {
              Place gone = *member;
              gone.path.back() = stepOf(tagged.field);
              cleared.push_back(std::move(gone));
            }
          llvm::erase_if(left, [&](const Place &owner) {
            return llvm::any_of(
                cleared, [&](const Place &gone) { return gone.covers(owner); });
          });
          if (left.empty() && slot->getType()->isRecordType())
            return true;
          if (slot->getType()->isRecordType())
            continue;
        }
      }
      if (!keepsAway(next, slot) &&
          (!llvm::isa<clang::ForStmt, clang::WhileStmt>(next) ||
           !leavesAlone(next, slot)))
        return false;
    }
    return false;
  }

  /// The step `e` is of `index` (`i++`, `--v->n`, `i += 2`), if it is one:
  /// after it `index` names another element.
  [[nodiscard]] bool stepsIndex(const clang::Expr *e,
                                const clang::Expr *index) const {
    e = e->IgnoreParenImpCasts();
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e))
      return unary->isIncrementDecrementOp() &&
             sameSlot(unary->getSubExpr(), index);
    const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e);
    if (binary == nullptr || (binary->getOpcode() != clang::BO_AddAssign &&
                              binary->getOpcode() != clang::BO_SubAssign))
      return false;
    clang::Expr::EvalResult by;
    return sameSlot(binary->getLHS(), index) &&
           binary->getRHS()->EvaluateAsInt(by, ast) && by.Val.getInt() != 0;
  }

  /// The only argument of a call that releases or takes it, and nothing
  /// else: `free(p)`, `item_free(it)`.
  [[nodiscard]] const clang::Expr *
  releasedBy(const clang::Stmt *statement) const {
    if (const clang::Expr *shared = droppedBy(statement))
      return shared;
    const auto *expression = llvm::dyn_cast_or_null<clang::Expr>(statement);
    const auto *call =
        expression != nullptr
            ? llvm::dyn_cast<clang::CallExpr>(expression->IgnoreParenImpCasts())
            : nullptr;
    if (call == nullptr || call->getNumArgs() != 1)
      return nullptr;
    const Effect effect = effectOf(*call, 0);
    // (`value_free(v[i]);`, of a struct that is taken by value.)
    const clang::QualType given = call->getArg(0)->getType();
    return effect == Effect::Release || effect == Effect::Consume ||
                   (given->isRecordType() && holdsOwners(given) &&
                    !isLent(parameterType(*call, 0)))
               ? call->getArg(0)->IgnoreParenCasts()
               : nullptr;
  }

  /// `for (i = 0; i < n; i++) free(a[i].name); free(a);`: the loop releases
  /// each element's owner once, and the array goes before anything else can
  /// read it. The loop's body only releases blocks, each step takes another
  /// element, and the next statement (after more loops like it) releases the
  /// array.
  [[nodiscard]] bool releasedWithArray(const clang::Expr *slot,
                                       const clang::Stmt *by) const {
    if (releasedBy(by) == nullptr)
      return movedWithArray(slot);
    const clang::ArraySubscriptExpr *subscript = elementOf(slot);
    const auto [array, index] =
        subscript != nullptr
            ? std::pair{subscript->getBase()->IgnoreParenImpCasts(),
                        subscript->getIdx()->IgnoreParenImpCasts()}
            : cursorOf(slot);
    if (array == nullptr)
      return false;
    // The loop, and the statement of its body that is the release.
    const clang::Stmt *loop = parents.getParentIgnoreParenCasts(
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        const_cast<clang::Stmt *>(by));
    if (llvm::isa_and_nonnull<clang::CompoundStmt>(loop))
      loop = parents.getParent(loop);
    const clang::Stmt *body = nullptr;
    const clang::Expr *condition = nullptr;
    const clang::Expr *step = nullptr;
    if (const auto *counted = llvm::dyn_cast_or_null<clang::ForStmt>(loop)) {
      body = counted->getBody();
      condition = counted->getCond();
      step = counted->getInc();
    } else if (const auto *tested =
                   llvm::dyn_cast_or_null<clang::WhileStmt>(loop)) {
      body = tested->getBody();
      condition = tested->getCond();
    } else {
      return false;
    }
    llvm::SmallVector<const clang::Stmt *, 4> statements;
    if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(body))
      statements.append(block->body_begin(), block->body_end());
    else
      statements.push_back(body);
    if (!llvm::is_contained(statements, by))
      return false;
    // One step an iteration: the loop's own, its condition's (`while
    // (n--)`), or the index's (`a[--n]`), the array's only one.
    bool stepped = false;
    unsigned steps = 0;
    const auto stepsOf = [&](const clang::Stmt *in) {
      forEachStatement(in, [&](const clang::Stmt *each) {
        const auto *e = llvm::dyn_cast<clang::Expr>(each);
        if (e == nullptr || countSteps.contains(e))
          return;
        const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
        const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(e);
        if ((unary != nullptr && unary->isIncrementDecrementOp()) ||
            (assign != nullptr && assign->isAssignmentOp())) {
          ++steps;
          stepped = stepped || stepsIndex(e, index) || e == index;
        }
      });
    };
    stepsOf(step);
    stepsOf(condition);
    // Nested loops step what they step; the body does not step this one.
    bool plain = true;
    bool after = false;
    for (const clang::Stmt *each : statements) {
      // (`while (p < end) { free(p->name); p++; }`.)
      if (const auto *last = llvm::dyn_cast<clang::Expr>(each);
          last != nullptr && each == statements.back() &&
          stepsIndex(last, index)) {
        stepsOf(each);
        continue;
      }
      if (releasedBy(each) == nullptr && !llvm::isa<clang::ForStmt>(each))
        plain = false;
      const bool self = each == by;
      if (self || releasedBy(each) != nullptr)
        stepsOf(each);
      forEachStatement(each, [&](const clang::Stmt *inner) {
        if (const auto *call = llvm::dyn_cast<clang::CallExpr>(inner))
          plain = plain && releasedBy(call) != nullptr;
        const auto *e = llvm::dyn_cast<clang::Expr>(inner);
        if (e == nullptr)
          return;
        if (const auto *other = llvm::dyn_cast<clang::ArraySubscriptExpr>(e);
            other != nullptr && sameSlot(other->getBase(), array))
          plain = plain && (other->getIdx()->IgnoreParenImpCasts() == index ||
                            (sameSlot(other->getIdx(), index) &&
                             sameSlot(index, other->getIdx())));
        if (after && sameSlot(slot, e))
          plain = false;
        if (!self && stepsIndex(e, index))
          plain = false;
      });
      after = after || self;
    }
    if (condition != nullptr)
      forEachStatement(condition, [&](const clang::Stmt *each) {
        plain = plain && !llvm::isa<clang::CallExpr>(each);
      });
    return plain && stepped && steps == 1 && releasedAfter(loop, slot, array);
  }

  /// Amendment 94: `v` and `p`, of `*p` or `p->name`, where the local `p`
  /// starts from `v` and is only stepped, once in the function.
  [[nodiscard]] std::pair<const clang::Expr *, const clang::Expr *>
  cursorOf(const clang::Expr *slot) const {
    const clang::Expr *element = slot->IgnoreParenImpCasts();
    const clang::Expr *at = nullptr;
    while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(element)) {
      element = member->getBase()->IgnoreParenImpCasts();
      if (member->isArrow()) {
        at = element;
        break;
      }
    }
    if (const auto *load = llvm::dyn_cast<clang::UnaryOperator>(element);
        at == nullptr && load != nullptr &&
        load->getOpcode() == clang::UO_Deref)
      at = load->getSubExpr()->IgnoreParenImpCasts();
    if (at == nullptr)
      return {};
    const auto *step = llvm::dyn_cast<clang::UnaryOperator>(at);
    const clang::VarDecl *cursor =
        variableOf(step != nullptr && step->isIncrementOp()
                       ? step->getSubExpr()->IgnoreParenImpCasts()
                       : at);
    if (cursor == nullptr || !borrowLocals.contains(cursor) ||
        addressed.contains(cursor))
      return {};
    unsigned steps = 0;
    const clang::Expr *start = cursor->getInit();
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(each);
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
      if (unary != nullptr && unary->isIncrementDecrementOp() &&
          variableOf(unary->getSubExpr()) == cursor)
        steps += unary->isIncrementOp() ? 1 : 2;
      if (assign == nullptr || !assign->isAssignmentOp() ||
          variableOf(assign->getLHS()) != cursor)
        return;
      steps += start != nullptr || assign->getOpcode() != clang::BO_Assign;
      start = assign->getRHS();
    });
    if (steps != 1 || start == nullptr || start->HasSideEffects(ast))
      return {};
    return {start->IgnoreParenImpCasts(), at};
  }

  /// `a[i]`, of `a[i].name`.
  [[nodiscard]] static const clang::ArraySubscriptExpr *
  elementOf(const clang::Expr *slot) {
    const clang::Expr *element = slot->IgnoreParenImpCasts();
    while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(element)) {
      if (member->isArrow())
        return nullptr;
      element = member->getBase()->IgnoreParenImpCasts();
    }
    return llvm::dyn_cast<clang::ArraySubscriptExpr>(element);
  }

  /// Amendment 38: `for (i = 0; i < n; i++) for (e = a[i]; e; e = next) {
  /// next = e->next; free(e); } free(a);`: the loop takes each element out
  /// once, into a local. Its body names the array nowhere else, calls only
  /// what releases a block, and is left by no other way than its end.
  [[nodiscard]] bool movedWithArray(const clang::Expr *slot) const {
    const clang::ArraySubscriptExpr *subscript = elementOf(slot);
    if (subscript == nullptr)
      return false;
    const clang::Expr *array = subscript->getBase()->IgnoreParenImpCasts();
    const auto *index = llvm::dyn_cast<clang::DeclRefExpr>(
        subscript->getIdx()->IgnoreParenImpCasts());
    if (index == nullptr || !index->getDecl()->getType()->isIntegerType())
      return false;
    // The loop that steps the index.
    // (Not from `by`: the CFG makes one for each of several declarations.)
    const clang::Stmt *at = slot;
    const clang::ForStmt *loop = nullptr;
    while (at != nullptr && loop == nullptr) {
      const clang::Stmt *parent = parents.getParent(at);
      if (const auto *counted = llvm::dyn_cast_or_null<clang::ForStmt>(parent);
          counted != nullptr && counted->getBody() == at &&
          counted->getInc() != nullptr && stepsIndex(counted->getInc(), index))
        loop = counted;
      else if (llvm::isa_and_nonnull<clang::ForStmt, clang::WhileStmt,
                                     clang::DoStmt>(parent) &&
               (!llvm::isa<clang::ForStmt>(parent) ||
                llvm::cast<clang::ForStmt>(parent)->getInit() != at))
        return false;
      at = parent;
    }
    if (loop == nullptr)
      return false;
    unsigned uses = 0;
    bool plain = true;
    forEachStatement(loop->getBody(), [&](const clang::Stmt *each) {
      if (const auto *other = llvm::dyn_cast<clang::ArraySubscriptExpr>(each)) {
        uses += sameSlot(other->getBase(), array) ? 1 : 0;
        plain = plain && (sameSlot(other->getBase(), array) ||
                          (!isOwnerType(other->getType()) &&
                           !holdsOwners(other->getType())));
      }
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each))
        plain = plain && releasedBy(call) != nullptr;
      if (const auto *e = llvm::dyn_cast<clang::Expr>(each))
        plain = plain && !stepsIndex(e, index);
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
          assign != nullptr && assign->isAssignmentOp())
        plain = plain && !sameSlot(assign->getLHS(), index) &&
                !sameSlot(assign->getLHS(), array);
      plain = plain && !llvm::isa<clang::ReturnStmt, clang::GotoStmt,
                                  clang::BreakStmt, clang::LabelStmt>(each);
    });
    if (loop->getCond() != nullptr)
      forEachStatement(loop->getCond(), [&](const clang::Stmt *each) {
        plain = plain && !llvm::isa<clang::CallExpr>(each);
      });
    return plain && uses == 1 && releasedAfter(loop, slot, array);
  }

  /// Amendment 78: `char *grown = realloc(line->text, n); if (!grown) return
  /// -1; … line->text = grown;`: where it failed the function leaves, and the
  /// place still owns its block; else nothing reads the place before it is
  /// assigned.
  [[nodiscard]] bool regrown(const clang::Expr *slot,
                             const clang::Stmt *by) const {
    const auto *call = llvm::dyn_cast<clang::CallExpr>(by);
    if (call == nullptr ||
        llvm::none_of(llvm::seq(call->getNumArgs()), [&](unsigned i) {
          return effectOf(*call, i) == Effect::Realloc;
        }))
      return false;
    const auto [list, statement] = statementOf(by);
    if (list == nullptr)
      return false;
    const clang::VarDecl *grown = nullptr;
    if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(statement);
        declared != nullptr && declared->isSingleDecl())
      grown = llvm::dyn_cast<clang::VarDecl>(declared->getSingleDecl());
    else if (const auto *assign =
                 llvm::dyn_cast<clang::BinaryOperator>(statement);
             assign != nullptr && assign->getOpcode() == clang::BO_Assign)
      grown = localOf(assign->getLHS());
    const clang::Expr *given = lentFrom(statement);
    if (grown == nullptr || given == nullptr ||
        given->IgnoreParenCasts() != call || addressed.contains(grown))
      return false;
    bool tested = false;
    // Whether the statements from `it` on assign the slot.
    const std::function<bool(const clang::CompoundStmt &,
                             clang::CompoundStmt::const_body_iterator)>
        assigned = [&](const clang::CompoundStmt &in,
                       clang::CompoundStmt::const_body_iterator it) {
          for (; it != in.body_end(); ++it) {
            const clang::Stmt *next = *it;
            if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(next);
                branch != nullptr && !tested) {
              const std::optional<bool> null =
                  testsNull(branch->getCond(), *grown);
              if (!null)
                return false;
              tested = true;
              if (*null) {
                if (!ends(branch->getThen(), /*leaves=*/true))
                  return false;
                if (branch->getElse() == nullptr)
                  continue;
              }
              const auto *block = llvm::dyn_cast<clang::CompoundStmt>(
                  *null ? branch->getElse() : branch->getThen());
              return block != nullptr && assigned(*block, block->body_begin());
            }
            if (const auto *assign =
                    llvm::dyn_cast<clang::BinaryOperator>(next);
                assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
                sameSlot(slot, assign->getLHS()))
              return tested && reads(assign->getRHS(), *grown);
            if (!tested || !leavesAlone(next, slot, /*library=*/true))
              return false;
          }
          return false;
        };
    return assigned(*list, std::next(llvm::find(list->body(), statement)));
  }

  /// Whether `condition` tests `variable` alone: true if it holds where that
  /// is null, false if it holds where that is not.
  [[nodiscard]] std::optional<bool>
  testsNull(const clang::Expr *condition,
            const clang::VarDecl &variable) const {
    const clang::Expr *tested = condition->IgnoreParenImpCasts();
    if (reads(tested, variable))
      return false;
    if (const auto *negated = llvm::dyn_cast<clang::UnaryOperator>(tested);
        negated != nullptr && negated->getOpcode() == clang::UO_LNot) {
      const std::optional<bool> inner =
          testsNull(negated->getSubExpr(), variable);
      return inner ? std::optional<bool>(!*inner) : std::nullopt;
    }
    const auto *compared = llvm::dyn_cast<clang::BinaryOperator>(tested);
    if (compared == nullptr || !compared->isEqualityOp())
      return std::nullopt;
    const clang::Expr *left = compared->getLHS();
    const clang::Expr *right = compared->getRHS();
    if ((reads(left, variable) && classify(right).kind == Value::Kind::Null) ||
        (reads(right, variable) && classify(left).kind == Value::Kind::Null))
      return compared->getOpcode() == clang::BO_EQ;
    return std::nullopt;
  }

  /// Amendment 79: `for (i = 0; i < m->cap; i++) { struct slot *old =
  /// &m->slots[i]; … *slot = *old; } free(m->slots);`, a table that grows:
  /// each element is moved once, through a local or by its index, nothing
  /// reads the array between there and the next element, no function that is
  /// called changes an owner, and the array goes after the loop.
  [[nodiscard]] bool movedThrough(const clang::Expr *slot,
                                  const clang::Stmt *by) {
    // The local that points to the element, or the element itself.
    const clang::Expr *element = slot->IgnoreParenImpCasts();
    const clang::VarDecl *through = nullptr;
    const clang::ArraySubscriptExpr *subscript = elementOf(slot);
    while (subscript == nullptr && through == nullptr) {
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(element)) {
        const clang::Expr *base = member->getBase()->IgnoreParenImpCasts();
        if (member->isArrow())
          through = variableOf(base);
        else
          element = base;
        if (member->isArrow() && through == nullptr)
          return false;
      } else if (const auto *unary =
                     llvm::dyn_cast<clang::UnaryOperator>(element);
                 unary != nullptr && unary->getOpcode() == clang::UO_Deref) {
        through = variableOf(unary->getSubExpr()->IgnoreParenImpCasts());
        if (through == nullptr)
          return false;
      } else {
        return false;
      }
    }
    // The one loop round it, whose body has no other way out.
    const clang::ForStmt *loop = nullptr;
    for (const clang::Stmt *at = slot, *parent = parents.getParent(at);
         parent != nullptr && loop == nullptr;
         at = parent, parent = parents.getParent(at)) {
      if (llvm::isa<clang::WhileStmt, clang::DoStmt, clang::SwitchStmt>(parent))
        return false;
      loop = llvm::dyn_cast<clang::ForStmt>(parent);
      if (loop != nullptr && loop->getBody() != at)
        return false;
    }
    if (loop == nullptr || loop->getInc() == nullptr)
      return false;
    const clang::Expr *array = nullptr;
    const clang::Expr *index = nullptr;
    if (through != nullptr) {
      if (!through->hasLocalStorage() || addressed.contains(through) ||
          through->getInit() == nullptr)
        return false;
      const clang::Expr *init = through->getInit()->IgnoreParenImpCasts();
      if (within(loop->getInit(), init)) {
        // (`for (struct slot *s = m->slots; s < end; s++)`.)
        array = init;
        forEachStatement(loop->getInc(), [&](const clang::Stmt *each) {
          const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(each);
          if (named != nullptr && named->getDecl() == through)
            index = named;
        });
      } else if (within(loop->getBody(), init)) {
        if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(init);
            address != nullptr && address->getOpcode() == clang::UO_AddrOf) {
          subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(
              address->getSubExpr()->IgnoreParenImpCasts());
        } else if (const auto *sum =
                       llvm::dyn_cast<clang::BinaryOperator>(init);
                   sum != nullptr && sum->getOpcode() == clang::BO_Add &&
                   sum->getLHS()->getType()->isPointerType()) {
          array = sum->getLHS()->IgnoreParenImpCasts();
          index = sum->getRHS()->IgnoreParenImpCasts();
        }
      }
    }
    if (subscript != nullptr) {
      array = subscript->getBase()->IgnoreParenImpCasts();
      index = subscript->getIdx()->IgnoreParenImpCasts();
    }
    if (array == nullptr || index == nullptr ||
        !llvm::isa<clang::DeclRefExpr>(index) ||
        !stepsIndex(loop->getInc(), index) || array->HasSideEffects(ast))
      return false;
    // (What the array is called: `m` and `slots`, of `m->slots`.)
    const clang::ValueDecl *named = nullptr;
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(array))
      named = member->getMemberDecl();
    else if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(array))
      named = reference->getDecl();
    if (named == nullptr)
      return false;
    bool plain = true;
    forEachStatement(loop->getBody(), [&](const clang::Stmt *each) {
      const bool after = sources.isBeforeInTranslationUnit(by->getEndLoc(),
                                                           each->getBeginLoc());
      if (llvm::isa<clang::ReturnStmt, clang::GotoStmt, clang::BreakStmt,
                    clang::LabelStmt>(each))
        plain = plain && llvm::isa<clang::BreakStmt>(each) &&
                leavesInner(each, loop);
      if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(each)) {
        plain = plain && (!after || (reference->getDecl() != through &&
                                     reference->getDecl() != named));
      }
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(each))
        plain = plain && (!after || member->getMemberDecl() != named);
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each))
        plain = plain && changesNothing(*call);
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
      if (assign != nullptr && assign->isAssignmentOp())
        plain = plain && !sameSlot(assign->getLHS(), index) &&
                (through == nullptr || variableOf(assign->getLHS()) != through);
      const auto *step = llvm::dyn_cast<clang::UnaryOperator>(each);
      if (step != nullptr && step->isIncrementDecrementOp())
        plain =
            plain && !sameSlot(step->getSubExpr(), index) &&
            (through == nullptr || variableOf(step->getSubExpr()) != through);
    });
    return plain && releasedAfter(loop, slot, array);
  }

  /// Whether the `break` leaves a loop or a `switch` inside `loop`.
  [[nodiscard]] bool leavesInner(const clang::Stmt *leave,
                                 const clang::Stmt *loop) const {
    for (const clang::Stmt *at = parents.getParent(leave);
         at != nullptr && at != loop; at = parents.getParent(at))
      if (llvm::isa<clang::ForStmt, clang::WhileStmt, clang::DoStmt,
                    clang::SwitchStmt>(at))
        return true;
    return false;
  }

  /// Whether a call changes no owner that is in memory: a function of the
  /// library that runs none of the program, or one of this file whose body,
  /// and all it calls, changes none.
  [[nodiscard]] bool changesNothing(const clang::CallExpr &call) {
    if (const core::LibraryMatch row = rowOf(call); row.entry != nullptr)
      return llvm::none_of(call.arguments(), [&](const clang::Expr *argument) {
        const clang::QualType type = argument->getType();
        return type->isFunctionPointerType() ||
               (type->isPointerType() && owns(pointeeGiven(argument)) &&
                !type->getPointeeType().isConstQualified());
      });
    const clang::FunctionDecl *definition = definitionOf(call);
    if (definition == nullptr)
      return false;
    const OwnerChanges &changes = changesOf(*definition);
    return !changes.all && changes.parameters.empty();
  }

  /// The pointer to the struct that `array` is in (`t` of `t->child`).
  [[nodiscard]] static const clang::Expr *holderOf(const clang::Expr *array) {
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(array->IgnoreParenImpCasts());
    while (member != nullptr && !member->isArrow())
      member = llvm::dyn_cast<clang::MemberExpr>(
          member->getBase()->IgnoreParenImpCasts());
    return member != nullptr ? member->getBase()->IgnoreParenImpCasts()
                             : nullptr;
  }

  /// Amendment 97: whether `array` is a local array that `block` declares and
  /// that nothing after its statement `loop` names: what its elements still
  /// hold ends with it. It is only indexed, or lent to a call: no pointer to
  /// it is left.
  [[nodiscard]] bool endsUnread(const clang::CompoundStmt &block,
                                clang::CompoundStmt::const_body_iterator loop,
                                const clang::Expr *array) const {
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(array->IgnoreParenImpCasts());
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (variable == nullptr || !variable->hasLocalStorage() ||
        !variable->getType()->isConstantArrayType() ||
        llvm::none_of(block.body(), [&](const clang::Stmt *each) {
          const auto *declared = llvm::dyn_cast<clang::DeclStmt>(each);
          return declared != nullptr &&
                 llvm::is_contained(declared->decls(), variable);
        }))
      return false;
    bool unread = true;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      if (llvm::isa<clang::GotoStmt, clang::IndirectGotoStmt>(each))
        unread = false;
      const auto *use = llvm::dyn_cast<clang::DeclRefExpr>(each);
      if (use == nullptr || use->getDecl() != variable)
        return;
      const clang::Stmt *above = parents.getParentIgnoreParenImpCasts(
          // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
          const_cast<clang::DeclRefExpr *>(use));
      unread = unread &&
               llvm::isa_and_nonnull<clang::ArraySubscriptExpr, clang::CallExpr,
                                     clang::UnaryExprOrTypeTraitExpr>(above);
    });
    for (++loop; unread && loop != block.body_end(); ++loop)
      forEachStatement(*loop, [&](const clang::Stmt *each) {
        const auto *use = llvm::dyn_cast<clang::DeclRefExpr>(each);
        unread = unread && (use == nullptr || use->getDecl() != variable);
      });
    return unread;
  }

  /// `t->n = 0;`, `t->head = NULL;`
  [[nodiscard]] bool clearsMember(const clang::Stmt *statement) const {
    const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(statement);
    return assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
           llvm::isa<clang::MemberExpr>(assign->getLHS()->IgnoreParens()) &&
           !assign->getLHS()->HasSideEffects(ast) &&
           assign->getRHS()->isEvaluatable(ast);
  }
  /// Whether `statement`, which releases `released` or clears a member, names
  /// neither `array` nor what it is reached through.
  [[nodiscard]] bool apartFrom(const clang::Stmt *statement,
                               const clang::Expr *released,
                               const clang::Expr *array) const {
    const auto names = [&](const clang::Stmt *in, const clang::Expr *what) {
      bool named = false;
      forEachStatement(in, [&](const clang::Stmt *each) {
        const auto *e = llvm::dyn_cast<clang::Expr>(each);
        named = named || (e != nullptr && sameSlot(e, what));
      });
      return named;
    };
    const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(statement);
    const clang::Expr *gone = released;
    if (gone == nullptr && assign != nullptr)
      gone = assign->getLHS();
    return gone != nullptr && !names(statement, array) &&
           !names(array, gone->IgnoreParenImpCasts());
  }

  /// Whether what follows `loop` releases `array` before anything reads
  /// `slot` again.
  [[nodiscard]] bool releasedAfter(const clang::Stmt *loop,
                                   const clang::Expr *slot,
                                   const clang::Expr *array) const {
    const auto *outer =
        llvm::dyn_cast_or_null<clang::CompoundStmt>(parents.getParent(loop));
    if (outer == nullptr)
      return false;
    const auto *next = llvm::find(outer->body(), loop);
    if (endsUnread(*outer, next, array))
      return true;
    for (++next; next != outer->body_end(); ++next) {
      const clang::Expr *released = releasedBy(*next);
      if (released != nullptr &&
          (sameSlot(array, released) ||
           (array->getType()->isConstantArrayType() &&
            holderOf(array) != nullptr && sameSlot(holderOf(array), released))))
        return true;
      // (`free(t->name);`, or `t->n = 0;`, in between.)
      if (released != nullptr || clearsMember(*next)) {
        if (!apartFrom(*next, released, array))
          return false;
        continue;
      }
      // Another loop over the array, checked as this one is, that does not
      // release the same owners.
      const auto *another = llvm::dyn_cast<clang::ForStmt>(*next);
      const auto *member =
          llvm::dyn_cast<clang::MemberExpr>(slot->IgnoreParenImpCasts());
      if (another == nullptr || member == nullptr)
        return false;
      bool apart = true;
      forEachStatement(another, [&](const clang::Stmt *each) {
        if (const auto *other = llvm::dyn_cast<clang::MemberExpr>(each))
          apart = apart && other->getMemberDecl() != member->getMemberDecl();
        if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each))
          apart = apart && releasedBy(call) != nullptr;
      });
      if (!apart)
        return false;
    }
    return false;
  }

  /// `cleared` as the first statement of the loop's body.
  [[nodiscard]] std::optional<Want>
  clearedIn(const clang::ForStmt &loop, const std::string &cleared) const {
    const clang::Stmt *body = loop.getBody();
    if (body->getBeginLoc().isMacroID() || body->getEndLoc().isMacroID())
      return std::nullopt;
    Want wanted;
    wanted.kind = Want::Kind::Write;
    wanted.level = "certain";
    wanted.aspect = "slot";
    wanted.fact = cleared;
    wanted.description = cat("write '", cleared, "' first in the loop");
    const auto *block = llvm::dyn_cast<clang::CompoundStmt>(body);
    if (block == nullptr) {
      if (!insertBefore(wanted, *body, "", cleared))
        return std::nullopt;
      return wanted;
    }
    bool first = false;
    const std::string indent =
        block->body_empty()
            ? ""
            : indentation((*block->body_begin())->getBeginLoc(), first);
    wanted.insertions.emplace_back(block->getLBracLoc().getLocWithOffset(1),
                                   first ? cat("\n", indent, cleared)
                                         : cat(" ", cleared));
    return wanted;
  }

  /// `owner-slot`: an owner the function does not name is moved out of only
  /// where the statements that follow assign the same place, before anything
  /// else can read it.
  /// The certain fix of `owner-slot`: the slot assigned `value` right after
  /// the statement `by` is part of, where naming it again names the same.
  /// RFC 0061 amendment 12: `return s->items[--s->n];`: the element in a
  /// local of its own, `value` in its place, and then the local returned.
  [[nodiscard]] std::optional<Want>
  returnedWant(const clang::Expr *slot, const std::string &name,
               const std::string &value) const {
    const clang::Stmt *parent = parents.getParentIgnoreParenCasts(slot);
    const auto *leaves = llvm::dyn_cast_or_null<clang::ReturnStmt>(parent);
    if (leaves == nullptr || leaves->getBeginLoc().isMacroID() ||
        leaves->getEndLoc().isMacroID() || slot->getBeginLoc().isMacroID())
      return std::nullopt;
    const std::optional<clang::Token> semicolon = clang::Lexer::findNextToken(
        leaves->getEndLoc(), sources, ast.getLangOpts());
    const std::string type =
        spelledPointer(slot->getType().getUnqualifiedType());
    if (type.empty() || !semicolon || semicolon->isNot(clang::tok::semi))
      return std::nullopt;
    const clang::Stmt *list = parents.getParent(leaves);
    const bool among = llvm::isa_and_nonnull<clang::CompoundStmt>(list);
    if (!among && !llvm::isa_and_nonnull<clang::IfStmt>(list))
      return std::nullopt;
    const std::string taken = unusedName("taken");
    bool first = false;
    const std::string indent = indentation(leaves->getBeginLoc(), first);
    const std::string next = among && first ? cat("\n", indent) : " ";
    const std::string held = clang::Lexer::getSourceText(
                                 clang::CharSourceRange::getTokenRange(
                                     leaves->getRetValue()->getSourceRange()),
                                 sources, ast.getLangOpts())
                                 .str();
    const clang::SourceLocation end =
        semicolon->getLocation().getLocWithOffset(1);
    Want wanted;
    wanted.kind = Want::Kind::Write;
    wanted.level = "certain";
    wanted.aspect = "slot";
    wanted.fact = cat("taken ", name);
    wanted.removal =
        clang::CharSourceRange::getCharRange(leaves->getBeginLoc(), end);
    wanted.insertions.emplace_back(
        leaves->getBeginLoc(),
        cat(among ? "" : "{ ", type, taken, " = ", held, ";", next, name, " = ",
            value, ";", next, "return ", taken, ";", among ? "" : " }"));
    wanted.description = cat("take it into a local, write '", name, " = ",
                             value, ";', and then return the local");
    if (const clang::Decl *owner = declarationOf(slot))
      wanted.because = {owner};
    return wanted;
  }

  void wantAssigned(const clang::Expr *slot, const clang::Stmt *by, How how,
                    const std::string &value) {
    // `a[--n]` is `a[n]` afterwards; other effects are not repeated.
    std::string name = text(slot);
    bool last = false;
    if (slot->HasSideEffects(ast)) {
      const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(
          slot->IgnoreParenImpCasts());
      const auto *step = subscript == nullptr
                             ? nullptr
                             : llvm::dyn_cast<clang::UnaryOperator>(
                                   subscript->getIdx()->IgnoreParenImpCasts());
      if (step == nullptr || !step->isPrefix() ||
          !step->isIncrementDecrementOp() ||
          subscript->getBase()->HasSideEffects(ast) ||
          step->getSubExpr()->HasSideEffects(ast))
        return;
      name =
          cat(text(subscript->getBase()), "[", text(step->getSubExpr()), "]");
      last = step->isDecrementOp();
    }
    if (name == "the value" || fixes == nullptr)
      return;
    if (const auto *either = llvm::dyn_cast_or_null<clang::ConditionalOperator>(
            parents.getParentIgnoreParenCasts(slot)))
      if (std::optional<Want> wanted = branchWant(either)) {
        fixes->want(slot->getExprLoc(), *std::move(wanted));
        return;
      }
    if (std::optional<Want> wanted = returnedWant(slot, name, value)) {
      if (!last && !unseen(slot, by)) {
        if (leavesArray(slot, by))
          wanted->level = "likely";
        else
          leaveToReader(wanted);
      }
      fixes->want(slot->getExprLoc(), *std::move(wanted));
      return;
    }
    const clang::ForStmt *loop = startOf(slot, by);
    if (loop != nullptr) {
      // (After the loop, if nothing in it reads the slot or leaves it.)
      const clang::Stmt *from = parents.getParent(by) != nullptr ? by : slot;
      const clang::CompoundStmt *compound = statementOf(from).first;
      if (compound != nullptr && restKeepsAway(from, compound, slot)) {
        by = loop;
        loop = nullptr;
      } else if (!llvm::isa<clang::DeclStmt>(loop->getInit()) ||
                 llvm::none_of(
                     llvm::cast<clang::DeclStmt>(loop->getInit())->decls(),
                     [&](const clang::Decl *each) {
                       const auto *local = llvm::dyn_cast<clang::VarDecl>(each);
                       return local != nullptr && local->getInit() != nullptr &&
                              sameSlot(slot, local->getInit()) &&
                              isOwnerType(local->getType());
                     })) {
        // (A local without an annotation borrows until the slot is assigned,
        // in the statement list that reads it.)
        return;
      }
    }
    if (loop != nullptr) {
      if (std::optional<Want> wanted =
              clearedIn(*loop, cat(name, " = ", value, ";"))) {
        wanted->because = {declarationOf(slot)};
        fixes->want(slot->getExprLoc(), *std::move(wanted));
      }
      return;
    }
    // (`last = a[n - 1]; … a[0] = last;`: `a[n - 1]` is cleared after that,
    // so that both name one element where there is only one.)
    const clang::Expr *on = movedOn(slot, by);
    const clang::Stmt *after = on != nullptr ? on : by;
    if (mayPutBack(slot, after))
      return;
    if (std::optional<Want> wanted =
            assignedWant(name, after, value, declarationOf(slot))) {
      if (on != nullptr)
        wanted->description =
            cat("write '", name, " = ", value, ";' after '", text(on), "'");
      const Later later = readLater(name, writtenFrom(slot), after);
      if (!later.reads.empty() || later.called) {
        // (What else reads a pointer to a block that is gone compares it.)
        if (later.reads.empty() &&
            endsBlock(how, by,
                      [&](const clang::Expr *given) { return given == slot; }))
          wanted->level = "likely";
        else
          wanted = readElsewhere(later, name, by, *std::move(wanted));
        fixes->want(slot->getExprLoc(), *std::move(wanted));
        return;
      }
      if (slot->getType()->isRecordType())
        wanted->description += ", or another of its elements to swap them";
      // (What a shifting loop leaves twice is what the next turn assigns, or
      // is past the new end. `a[i] = a[--n];`: the count says that the last
      // one went. A loop from the slot on gave each block away.)
      if (shiftOf(slot, by) || leavesArray(slot, by))
        wanted->level = "likely";
      else if (!llvm::isa<clang::ForStmt>(by) && !last && !intoLocal(by) &&
               !unseen(slot, by) &&
               !endsBlock(how, by, [&](const clang::Expr *given) {
                 return given == slot;
               }))
        leaveToReader(wanted);
      fixes->want(slot->getExprLoc(), *std::move(wanted));
    }
  }

  /// Whether `after`, `a[w++] = a[r];`, may assign the element `slot` that its
  /// block came from, so that `slot = NULL;` would lose it: unless the two
  /// indexes differ, or the function gave up what `a[w]` held.
  [[nodiscard]] bool mayPutBack(const clang::Expr *slot,
                                const clang::Stmt *after) const {
    const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(after);
    const clang::ArraySubscriptExpr *from = elementOf(slot);
    const clang::ArraySubscriptExpr *to =
        assign == nullptr || assign->getOpcode() != clang::BO_Assign
            ? nullptr
            : elementOf(assign->getLHS());
    if (from == nullptr || to == nullptr ||
        !sameSlot(from->getBase(), to->getBase()))
      return false;
    Linear apart;
    if (addLinear(apart, from->getIdx(), 1) &&
        addLinear(apart, to->getIdx(), -1) && apart.terms.empty() &&
        apart.constant != 0)
      return false;
    bool given = false;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      if (each == to || !sources.isBeforeInTranslationUnit(
                            each->getBeginLoc(), assign->getBeginLoc()))
        return;
      const auto *e = llvm::dyn_cast<clang::ArraySubscriptExpr>(each);
      given = given || (e != nullptr && e != from && sameSlot(e, to));
    });
    return !given;
  }

  /// RFC 0061 amendment 12: whether the function shows that `slot`, an element
  /// of a member (`y->children[j + T]`), is no element once `by` took it: it
  /// lowers a count beside the array (`y->n = T - 1`, `y->n--`), or releases
  /// the struct afterwards.
  [[nodiscard]] bool leavesArray(const clang::Expr *slot,
                                 const clang::Stmt *by) const {
    const clang::ArraySubscriptExpr *element = elementOf(slot);
    const auto *array = element == nullptr
                            ? nullptr
                            : llvm::dyn_cast<clang::MemberExpr>(
                                  element->getBase()->IgnoreParenImpCasts());
    if (array == nullptr)
      return false;
    const clang::Expr *holder = array->getBase()->IgnoreParenImpCasts();
    bool found = false;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      const clang::Expr *lowered = nullptr;
      if (const auto *step = llvm::dyn_cast<clang::UnaryOperator>(each);
          step != nullptr && step->isDecrementOp())
        lowered = step->getSubExpr();
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
          assign != nullptr && (assign->getOpcode() == clang::BO_Assign ||
                                assign->getOpcode() == clang::BO_SubAssign))
        lowered = assign->getLHS();
      if (lowered != nullptr) {
        const auto *count =
            llvm::dyn_cast<clang::MemberExpr>(lowered->IgnoreParens());
        found = found || (count != nullptr &&
                          count->getType()->isIntegralOrEnumerationType() &&
                          sameSlot(count->getBase(), holder));
        return;
      }
      const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
      if (call == nullptr || !sources.isBeforeInTranslationUnit(
                                 by->getEndLoc(), call->getBeginLoc()))
        return;
      for (unsigned i = 0; !found && i < call->getNumArgs(); ++i) {
        const Effect effect = effectOf(*call, i);
        found = (effect == Effect::Release || effect == Effect::Consume) &&
                array->isArrow() &&
                sameSlot(call->getArg(i)->IgnoreParenCasts(), holder);
      }
    });
    return found;
  }

  /// Whether `slot` is an element of an array of this function that nothing
  /// reads once `by` took it: no use of the array follows, but in the next
  /// turn of the loop `by` is in, where the index is another.
  [[nodiscard]] bool unseen(const clang::Expr *slot,
                            const clang::Stmt *by) const {
    const auto *element =
        llvm::dyn_cast<clang::ArraySubscriptExpr>(slot->IgnoreParenImpCasts());
    const auto *named = element == nullptr
                            ? nullptr
                            : llvm::dyn_cast<clang::DeclRefExpr>(
                                  element->getBase()->IgnoreParenImpCasts());
    const auto *array = named == nullptr
                            ? nullptr
                            : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (array == nullptr || !array->hasLocalStorage() ||
        !array->getType()->isConstantArrayType() || addressed.contains(array) ||
        by->getEndLoc().isMacroID())
      return false;
    const clang::Stmt *start = by;
    for (const clang::Stmt *at = by; at != nullptr;
         at = parents.getParent(at)) {
      if (llvm::isa<clang::WhileStmt, clang::DoStmt, clang::LabelStmt>(at))
        return false;
      if (const auto *loop = llvm::dyn_cast<clang::ForStmt>(at)) {
        // (An outer loop's next turn starts at the first element again.)
        if (start != by || loop->getInc() == nullptr ||
            !stepsIndex(loop->getInc(), element->getIdx()))
          return false;
        start = loop;
      }
    }
    // Within the loop, only what stands before `by` and names the same
    // element; after it, nothing.
    bool plain = true;
    const auto check = [&](const clang::Stmt *root, bool inside) {
      forEachStatement(root, [&](const clang::Stmt *each) {
        const auto *use = llvm::dyn_cast<clang::DeclRefExpr>(each);
        if (use == nullptr || use->getDecl() != array)
          return;
        const bool after = sources.isBeforeInTranslationUnit(
            by->getEndLoc(), use->getBeginLoc());
        const clang::Stmt *parent = parents.getParentIgnoreParenCasts(
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
            const_cast<clang::DeclRefExpr *>(use));
        const auto *other =
            llvm::dyn_cast_or_null<clang::ArraySubscriptExpr>(parent);
        plain = plain && !after &&
                (!inside || (other != nullptr && sameSlot(other, element)));
      });
    };
    check(function.getBody(), false);
    if (start != by)
      check(start, true);
    return plain;
  }

  /// The statement that puts the local that `by` reads the element `slot`
  /// into in another element of the same array, if it follows in the same
  /// block, and nothing before it can change which element `slot` is.
  [[nodiscard]] const clang::Expr *movedOn(const clang::Expr *slot,
                                           const clang::Stmt *by) const {
    const auto *element =
        llvm::dyn_cast<clang::ArraySubscriptExpr>(slot->IgnoreParenImpCasts());
    const clang::VarDecl *into = takenBy(by);
    const auto [compound, statement] = statementOf(by);
    if (element == nullptr || into == nullptr || compound == nullptr)
      return nullptr;
    const auto *given = llvm::dyn_cast_or_null<clang::BinaryOperator>(
        borrowedUntil(*compound, statement, slot, *into));
    if (given == nullptr || !reads(given->getRHS(), *into) ||
        !steady(slot, by, *into))
      return nullptr;
    const auto *other = llvm::dyn_cast<clang::ArraySubscriptExpr>(
        given->getLHS()->IgnoreParens());
    return other != nullptr && sameSlot(element->getBase(), other->getBase())
               ? given
               : nullptr;
  }

  /// `place` as `cause`, which moved it, writes it: `e->name`, where `e` goes
  /// along a list from the `head` that names the place. None if `cause` does
  /// not say which it is.
  struct Spelled {
    std::string name;
    const clang::VarDecl *root = nullptr;
  };
  [[nodiscard]] std::optional<Spelled>
  spelledIn(const Place &place, const clang::Stmt *cause) const {
    const std::string name = text(place);
    const clang::FieldDecl *last = place.path.empty() ||
                                           place.path.back() == StepDeref ||
                                           place.path.back() == StepIndex
                                       ? nullptr
                                       : fieldOf(place.path.back());
    const auto rootOf = [](const clang::Expr *e) -> const clang::VarDecl * {
      while (true) {
        e = e->IgnoreParenCasts();
        if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
          e = member->getBase();
        else if (const auto *element =
                     llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
          e = element->getBase();
        else if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e))
          e = op->getSubExpr();
        else
          break;
      }
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e);
      return named == nullptr
                 ? nullptr
                 : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    };
    bool same = false;
    bool rooted = false;
    std::map<std::string, const clang::VarDecl *> others;
    forEachStatement(cause, [&](const clang::Stmt *each) {
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(each))
        rooted = rooted || named->getDecl() == place.root;
      const auto *cast = llvm::dyn_cast<clang::CastExpr>(each);
      if (cast == nullptr || cast->getCastKind() != clang::CK_LValueToRValue)
        return;
      const clang::Expr *read = cast->getSubExpr()->IgnoreParens();
      const auto *member = llvm::dyn_cast<clang::MemberExpr>(read);
      if (text(read) == name)
        same = true;
      else if (last != nullptr && member != nullptr &&
               member->getMemberDecl()->getCanonicalDecl() ==
                   last->getCanonicalDecl())
        others.emplace(text(read), rootOf(read));
    });
    if (same || (others.empty() && rooted))
      return Spelled{.name = name, .root = place.root};
    if (others.size() != 1 || others.begin()->second == nullptr)
      return std::nullopt;
    return Spelled{.name = others.begin()->first,
                   .root = others.begin()->second};
  }

  /// `assignment`, of a place that `cause` moved, as `cause` writes it.
  [[nodiscard]] std::string assignmentAfter(const Place &place,
                                            const clang::Stmt *cause) const {
    std::string whole = assignment(place);
    if (cause == nullptr || whole != text(place) + " = NULL;'")
      return whole;
    const std::optional<Spelled> spelled = spelledIn(place, cause);
    return (spelled ? spelled->name : text(place)) + " = NULL;'";
  }

  /// RFC 0061 §4: null assigned to an owner that `cause` moved out, right
  /// after it.
  [[nodiscard]] std::optional<Want>
  clearWant(const Place &place, const clang::Stmt *cause, How how) const {
    if (cause == nullptr || llvm::is_contained(place.path, StepIndex) ||
        !llvm::StringRef(assignment(place)).ends_with(" = NULL;'"))
      return std::nullopt;
    const std::optional<Spelled> spelled = spelledIn(place, cause);
    if (!spelled)
      return std::nullopt;
    const std::string &name = spelled->name;
    const clang::Decl *owner = place.root;
    for (const std::uintptr_t step : place.path)
      if (step != StepDeref && step != StepIndex)
        owner = fieldOf(step);
    // (Where a loop starts with it, the loop is the statement.)
    const clang::Stmt *after = cause;
    while (llvm::isa_and_nonnull<clang::Expr, clang::DeclStmt>(
        parents.getParent(after)))
      after = parents.getParent(after);
    const auto *loop =
        llvm::dyn_cast_or_null<clang::ForStmt>(parents.getParent(after));
    if (loop == nullptr || loop->getInit() != after ||
        names(loop->getBody(), name))
      loop = nullptr;
    std::optional<Want> wanted =
        assignedWant(name, loop != nullptr ? loop : cause, "NULL", owner);
    if (!wanted)
      return std::nullopt;
    if (const Later later = readLater(name, spelled->root, cause);
        !later.reads.empty() || later.called) {
      if (!later.reads.empty() || how != How::Released)
        return readElsewhere(later, name, cause, *std::move(wanted));
      wanted->level = "likely";
    } else if (!later.rests.empty()) {
      wanted->level = "choice";
      wanted->rests = later.rests;
    }
    return wanted;
  }

  /// Whether `statement` reads or assigns what `name` spells.
  [[nodiscard]] bool names(const clang::Stmt *statement,
                           const std::string &name) const {
    bool found = false;
    forEachStatement(statement, [&](const clang::Stmt *each) {
      const auto *member = llvm::dyn_cast<clang::MemberExpr>(each);
      found = found || (member != nullptr && text(member) == name);
    });
    return found;
  }

  /// What reads a place after a statement, before another assigns it.
  struct Later {
    llvm::SmallVector<const clang::Expr *, 4> reads;
    /// The assignment of the place that all of them are the value of, if it
    /// is that, and nothing was called before it.
    const clang::BinaryOperator *assign = nullptr;
    /// A function of the program that is given what the place is reached
    /// from may read it, too.
    bool called = false;
    /// What one of another file does, if it is to initialize the struct that
    /// the place is a member of, and nothing reads the place before
    /// (RFC 0061 amendment 25).
    std::vector<std::string> rests;
  };

  /// RFC 0061 §4: what reads `name` after the statement `by` is part of: the
  /// statements that follow it, and those that follow the ones it is in, up to
  /// one that assigns it. (An element's name says another one the next time a
  /// loop goes round, and after it.)
  [[nodiscard]] Later readLater(const std::string &name,
                                const clang::VarDecl *root,
                                const clang::Stmt *by) const {
    Later later;
    const clang::Stmt *initial = nullptr;
    bool only = true;
    const bool element = llvm::StringRef(name).contains('[');
    for (const clang::Stmt *at = by; at != nullptr;) {
      const clang::Stmt *parent = parents.getParent(at);
      if (element && llvm::isa_and_nonnull<clang::ForStmt, clang::WhileStmt,
                                           clang::DoStmt>(parent))
        return later;
      const auto *compound =
          llvm::dyn_cast_or_null<clang::CompoundStmt>(parent);
      const clang::Stmt *inside = at;
      at = parent;
      if (compound == nullptr)
        continue;
      for (const clang::Stmt *next :
           llvm::make_range(std::next(llvm::find(compound->body(), inside)),
                            compound->body_end())) {
        const std::size_t before = later.reads.size();
        bool calls = false;
        forEachStatement(next, [&](const clang::Stmt *each) {
          if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each)) {
            calls = true;
            if (mayRead(*call, root)) {
              if (later.reads.empty() && !later.called && initial == nullptr)
                if (std::string fact = initializing(*call, name, next);
                    !fact.empty()) {
                  initial = next;
                  later.rests.push_back(std::move(fact));
                  return;
                }
              later.called = true;
            }
          }
          if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(each);
              cast != nullptr &&
              cast->getCastKind() == clang::CK_LValueToRValue &&
              text(cast->getSubExpr()) == name)
            later.reads.push_back(cast->getSubExpr());
          // (`for (p = dir; *p; p++)` after `x = *dir;`.)
          later.called = later.called || copies(each, root);
        });
        if (initial != nullptr) {
          if (later.reads.empty() && !later.called)
            return later;
          later.rests.clear();
          later.called = true;
        }
        const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(next);
        if (assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
            text(assign->getLHS()) == name) {
          if (only && before == 0 && !later.reads.empty())
            later.assign = assign;
          return later;
        }
        // (`free(e->data); return -1;`: nothing after it runs.)
        const auto *call = llvm::dyn_cast<clang::CallExpr>(next);
        if (llvm::isa<clang::ReturnStmt>(next) ||
            (call != nullptr && call->getDirectCallee() != nullptr &&
             call->getDirectCallee()->isNoReturn()))
          return later;
        only = only && !calls && later.reads.empty();
      }
      only = false;
    }
    return later;
  }

  /// The variable that `slot` is written with: `dir`, of `*dir` and `dir[i]`,
  /// where the place has no name because `dir` steps on, too.
  [[nodiscard]] static const clang::VarDecl *
  writtenFrom(const clang::Expr *slot) {
    while (true) {
      slot = slot->IgnoreParenCasts();
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(slot))
        slot = member->getBase();
      else if (const auto *element =
                   llvm::dyn_cast<clang::ArraySubscriptExpr>(slot))
        slot = element->getBase();
      else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(slot);
               unary != nullptr && unary->getOpcode() == clang::UO_Deref)
        slot = unary->getSubExpr();
      else
        break;
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(slot);
    return named == nullptr ? nullptr
                            : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
  }

  /// Whether `statement` gives another local the pointer in `root`, through
  /// which it may then read what `root` leads to.
  [[nodiscard]] static bool copies(const clang::Stmt *statement,
                                   const clang::VarDecl *root) {
    if (root == nullptr || !root->getType()->isPointerType())
      return false;
    if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(statement))
      return llvm::any_of(declaration->decls(), [&](const clang::Decl *each) {
        const auto *local = llvm::dyn_cast<clang::VarDecl>(each);
        return local != nullptr && local->getInit() != nullptr &&
               variableOf(local->getInit()->IgnoreParenCasts()) == root;
      });
    const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(statement);
    return assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
           variableOf(assign->getLHS()->IgnoreParens()) != nullptr &&
           variableOf(assign->getRHS()->IgnoreParenCasts()) == root;
  }

  /// The fact by which `call`, the whole statement `at`, initializes the
  /// struct that `name` is a member of: `buffer_init(&w->out);`; empty if it
  /// is no such call of a function that another file defines.
  [[nodiscard]] std::string initializing(const clang::CallExpr &call,
                                         llvm::StringRef name,
                                         const clang::Stmt *at) const {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    if (fixes == nullptr || &call != at || callee == nullptr ||
        definitionOf(call) != nullptr || call.getNumArgs() == 0 ||
        callee->getNumParams() == 0 || rowOf(call).entry != nullptr)
      return "";
    const auto *address = llvm::dyn_cast<clang::UnaryOperator>(
        call.getArg(0)->IgnoreParenCasts());
    if (address == nullptr || address->getOpcode() != clang::UO_AddrOf ||
        !name.starts_with(text(address->getSubExpr()) + "."))
      return "";
    return fixes->factOf("initializes", *callee->getParamDecl(0));
  }

  /// Whether `call` runs code of the program that borrows something reached
  /// from `root`, or can name it. (One that takes it away ends it.)
  [[nodiscard]] bool mayRead(const clang::CallExpr &call,
                             const clang::VarDecl *root) const {
    if (root == nullptr || rowOf(call).entry != nullptr)
      return false;
    bool named = !root->hasLocalStorage();
    for (unsigned i = 0; i < call.getNumArgs(); ++i)
      if (effectOf(call, i) == Effect::Borrow)
        forEachStatement(call.getArg(i), [&](const clang::Stmt *each) {
          const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(each);
          named =
              named || (reference != nullptr && reference->getDecl() == root);
        });
    return named;
  }

  /// The local that `by` moves the whole of an owner into.
  [[nodiscard]] static const clang::VarDecl *takenBy(const clang::Stmt *by) {
    if (const auto *declaration = llvm::dyn_cast_or_null<clang::DeclStmt>(by))
      return declaration->isSingleDecl()
                 ? llvm::dyn_cast<clang::VarDecl>(declaration->getSingleDecl())
                 : nullptr;
    const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(by);
    const auto *named = assign == nullptr
                            ? nullptr
                            : llvm::dyn_cast<clang::DeclRefExpr>(
                                  assign->getLHS()->IgnoreParenImpCasts());
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    return variable != nullptr && variable->hasLocalStorage() ? variable
                                                              : nullptr;
  }

  /// What still reads `name` reads it from the local the block went to: a
  /// fix where that is one assignment (`list = list->next` after `n = list`),
  /// and otherwise the choice of clearing it after they do.
  [[nodiscard]] Want readElsewhere(const Later &later, const std::string &name,
                                   const clang::Stmt *by, Want clears) const {
    const clang::VarDecl *holder = takenBy(by);
    if (later.assign != nullptr && holder != nullptr &&
        holder->getType()->isPointerType() && !given(*holder, by, later)) {
      const clang::Expr *value = later.assign->getRHS();
      const clang::CharSourceRange range =
          clang::CharSourceRange::getTokenRange(value->getSourceRange());
      std::string spelled =
          clang::Lexer::getSourceText(range, sources, ast.getLangOpts()).str();
      const unsigned start = sources.getFileOffset(value->getBeginLoc());
      bool replaced = !range.getBegin().isMacroID() &&
                      !range.getEnd().isMacroID() && !spelled.empty();
      for (const clang::Expr *read : llvm::reverse(later.reads)) {
        const std::string was =
            clang::Lexer::getSourceText(
                clang::CharSourceRange::getTokenRange(read->getSourceRange()),
                sources, ast.getLangOpts())
                .str();
        const unsigned at = sources.getFileOffset(read->getBeginLoc()) - start;
        replaced = replaced && !read->getBeginLoc().isMacroID() &&
                   at + was.size() <= spelled.size() &&
                   spelled.compare(at, was.size(), was) == 0;
        if (replaced)
          spelled.replace(at, was.size(), holder->getName().str());
      }
      if (replaced)
        return readFrom(range, spelled, *holder);
    }
    clears.level = "choice";
    clears.description += ", once nothing after it reads '" + name + "'";
    return clears;
  }

  /// Whether something gives `holder` another value between `by` and what
  /// `later` found.
  [[nodiscard]] bool given(const clang::VarDecl &holder, const clang::Stmt *by,
                           const Later &later) const {
    if (addressed.contains(&holder))
      return true;
    bool found = false;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
      const auto *named = assign == nullptr || !assign->isAssignmentOp()
                              ? nullptr
                              : llvm::dyn_cast<clang::DeclRefExpr>(
                                    assign->getLHS()->IgnoreParenImpCasts());
      found =
          found ||
          (named != nullptr && named->getDecl() == &holder && assign != by &&
           sources.isBeforeInTranslationUnit(by->getBeginLoc(),
                                             assign->getBeginLoc()) &&
           sources.isBeforeInTranslationUnit(assign->getBeginLoc(),
                                             later.assign->getBeginLoc()));
    });
    return found;
  }

  /// The certain fix of a read of a place whose block `holder` took:
  /// `replacement` for the text of `range`.
  [[nodiscard]] static Want readFrom(clang::CharSourceRange range,
                                     const std::string &replacement,
                                     const clang::VarDecl &holder) {
    Want wanted;
    wanted.kind = Want::Kind::Write;
    wanted.level = "certain";
    wanted.aspect = "slot";
    wanted.fact = replacement;
    wanted.removal = range;
    wanted.insertions.emplace_back(range.getBegin(), replacement);
    wanted.description = cat("write '", replacement, "' here: '",
                             holder.getName().str(), "' has the block");
    wanted.because = {&holder};
    return wanted;
  }

  /// The same of one a function leaves moved.
  [[nodiscard]] std::optional<Want> leftWant(const Place &place,
                                             const OwnerState &state) {
    std::optional<Want> wanted = clearWant(place, state.cause, state.how);
    if (!intoLocal(state.cause) &&
        !endsBlock(state.how, state.cause, [&](const clang::Expr *given) {
          const Value value = classify(given);
          return value.kind == Value::Kind::Load && value.place.named &&
                 value.place.place == place;
        }))
      leaveToReader(wanted);
    return wanted;
  }

  /// The declarations that say that `by` takes an owner: the variables it
  /// initializes, what it assigns, the parameters of what it calls.
  [[nodiscard]] std::vector<const clang::Decl *>
  takers(const clang::Stmt *by) const {
    std::vector<const clang::Decl *> all;
    if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(by))
      for (const clang::Decl *each : declaration->decls())
        if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
            variable != nullptr && isOwnerType(variable->getType()))
          all.push_back(variable);
    if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(by))
      all.push_back(declarationOf(assign->getLHS()));
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(by);
        call != nullptr && call->getDirectCallee() != nullptr &&
        rowOf(*call).entry == nullptr)
      for (const clang::ParmVarDecl *each :
           call->getDirectCallee()->parameters())
        if (isOwnerType(each->getType()) || isDrops(each->getType()))
          all.push_back(each);
    return all;
  }

  /// A name for a local of the statements `within` that holds what `place`
  /// (`a->next`) does: `next`, or `a_next` where that is another's.
  [[nodiscard]] std::string freshName(llvm::StringRef place,
                                      const clang::VarDecl &stepped,
                                      const clang::Stmt *within) const {
    std::string member = place.rsplit("->").second.str();
    if (!clang::isValidAsciiIdentifier(member))
      return {};
    std::set<llvm::StringRef> used;
    unsigned steps = 0;
    forEachStatement(within, [&](const clang::Stmt *each) {
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(each);
          named != nullptr && named->getDecl()->getDeclName().isIdentifier())
        used.insert(named->getDecl()->getName());
      if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(each))
        for (const clang::Decl *decl : declaration->decls())
          if (const auto *value = llvm::dyn_cast<clang::VarDecl>(decl))
            used.insert(value->getName());
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
      if (assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
          parents.getParent(assign) == within &&
          variableOf(assign->getLHS()) != nullptr &&
          llvm::StringRef(text(assign->getRHS())).ends_with("->" + member))
        ++steps;
    });
    const std::string other = stepped.getName().str() + "_" + member;
    if (steps < 2 && !used.contains(member))
      return member;
    return used.contains(other) ? std::string() : other;
  }

  /// RFC 0061 amendment 14: `x = c ? a[i] : b;`, `return c ? a[i] : b;`: the
  /// same with an `if`, in whose branch the place that gave its block up can
  /// be assigned.
  [[nodiscard]] std::optional<Want>
  branchWant(const clang::Expr *source) const {
    const auto *either = llvm::dyn_cast<clang::ConditionalOperator>(
        source->IgnoreParenImpCasts());
    if (either == nullptr)
      return std::nullopt;
    const clang::Stmt *statement = parents.getParentIgnoreParenCasts(either);
    if (statement == nullptr || statement->getBeginLoc().isMacroID() ||
        either->getBeginLoc().isMacroID())
      return std::nullopt;
    const auto spelled = [&](const clang::Stmt *each) {
      return clang::Lexer::getSourceText(
                 clang::CharSourceRange::getTokenRange(each->getSourceRange()),
                 sources, ast.getLangOpts())
          .str();
    };
    std::string before;
    std::string into;
    const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(statement);
    const auto *declared = llvm::dyn_cast<clang::DeclStmt>(statement);
    if (assign != nullptr && assign->getOpcode() == clang::BO_Assign) {
      into = cat(spelled(assign->getLHS()), " = ");
    } else if (declared != nullptr && declared->isSingleDecl()) {
      const auto *local = llvm::cast<clang::VarDecl>(declared->getSingleDecl());
      if (local->getType().isConstQualified() ||
          local->getLocation().isMacroID() || !local->hasLocalStorage())
        return std::nullopt;
      const std::string name = local->getName().str();
      before = cat(clang::Lexer::getSourceText(
                       clang::CharSourceRange::getTokenRange(
                           declared->getBeginLoc(), local->getLocation()),
                       sources, ast.getLangOpts()),
                   ";");
      into = cat(name, " = ");
    } else if (llvm::isa<clang::ReturnStmt>(statement)) {
      into = "return ";
    } else {
      return std::nullopt;
    }
    clang::SourceLocation end;
    if (declared != nullptr) {
      end = declared->getEndLoc();
    } else if (const std::optional<clang::Token> semicolon =
                   clang::Lexer::findNextToken(
                       // (`NULL` is a macro.)
                       sources.getExpansionRange(statement->getEndLoc())
                           .getEnd(),
                       sources, ast.getLangOpts());
               semicolon && semicolon->is(clang::tok::semi)) {
      end = semicolon->getLocation();
    }
    if (end.isInvalid() || !llvm::isa_and_nonnull<clang::CompoundStmt>(
                               parents.getParent(statement)))
      return std::nullopt;
    bool first = false;
    const std::string next =
        cat("\n", indentation(statement->getBeginLoc(), first));
    if (!first)
      return std::nullopt;
    const std::string test = spelled(either->getCond()->IgnoreParenImpCasts());
    const std::string whole = spelled(either->getTrueExpr());
    const std::string other = spelled(either->getFalseExpr());
    if (test.empty() || whole.empty() || other.empty() || into == " = ")
      return std::nullopt;
    Want wanted;
    wanted.kind = Want::Kind::Write;
    wanted.level = "certain";
    wanted.aspect = "order";
    wanted.fact = cat("branches ", into);
    wanted.removal = clang::CharSourceRange::getCharRange(
        statement->getBeginLoc(), end.getLocWithOffset(1));
    wanted.insertions.emplace_back(
        statement->getBeginLoc(),
        cat(before, before.empty() ? "" : next, "if (", test, ")", next, "  ",
            into, whole, ";",
            assign != nullptr || declared != nullptr ? cat(next, "else")
                                                     : std::string(),
            next, assign != nullptr || declared != nullptr ? "  " : "", into,
            other, ";"));
    wanted.description =
        cat("write it with an 'if': '", llvm::StringRef(into).trim(), " ",
            whole, ";' where '", test, "' holds");
    return wanted;
  }

  /// The `?:` in `statement` of which the place `name` is an arm.
  [[nodiscard]] const clang::Expr *
  choiceWith(const std::string &name, const clang::Stmt *statement) const {
    const clang::Expr *found = nullptr;
    forEachStatement(statement, [&](const clang::Stmt *each) {
      if (const auto *either = llvm::dyn_cast<clang::ConditionalOperator>(each);
          either != nullptr && found == nullptr &&
          (text(stripLoad(either->getTrueExpr())) == name ||
           text(stripLoad(either->getFalseExpr())) == name))
        found = either;
    });
    return found;
  }

  /// `name`, of the owner `owner`, assigned `value` in the statement after the
  /// one `by` is part of.
  [[nodiscard]] std::optional<Want>
  assignedWant(const std::string &name, const clang::Stmt *by,
               const std::string &value, const clang::Decl *owner) const {
    // The statement `by` is or is part of, alone under an `if` or a loop or
    // among others.
    const clang::Stmt *only = by;
    const clang::Stmt *parent = parents.getParent(only);
    while (llvm::isa_and_nonnull<clang::Expr, clang::DeclStmt>(parent)) {
      only = parent;
      parent = parents.getParent(only);
    }
    const bool among = llvm::isa_and_nonnull<clang::CompoundStmt>(parent);
    if (const clang::Expr *either = choiceWith(name, only))
      return branchWant(either);
    const auto bodyOf = [&]() -> bool {
      if (const auto *branch = llvm::dyn_cast_or_null<clang::IfStmt>(parent))
        return branch->getThen() == only || branch->getElse() == only;
      if (const auto *loop = llvm::dyn_cast_or_null<clang::ForStmt>(parent))
        return loop->getBody() == only;
      if (const auto *loop = llvm::dyn_cast_or_null<clang::WhileStmt>(parent))
        return loop->getBody() == only;
      return false;
    };
    // (RFC 0064: a macro that gives a share up is one statement.)
    const bool dropped = droppedBy(only) != nullptr;
    clang::SourceLocation begin = only->getBeginLoc();
    clang::SourceLocation end = only->getEndLoc();
    if (dropped && begin.isMacroID() && end.isMacroID() &&
        clang::Lexer::isAtStartOfMacroExpansion(begin, sources,
                                                ast.getLangOpts(), &begin) &&
        clang::Lexer::isAtEndOfMacroExpansion(end, sources, ast.getLangOpts()))
      end = sources.getExpansionRange(end).getEnd();
    if ((!among && !bodyOf()) ||
        (!dropped &&
         !llvm::isa<clang::Expr, clang::DeclStmt, clang::ForStmt>(only)) ||
        begin.isMacroID() || end.isMacroID())
      return std::nullopt;
    const auto *loop = llvm::dyn_cast<clang::ForStmt>(only);
    if (loop != nullptr &&
        !llvm::isa<clang::CompoundStmt, clang::Expr>(loop->getBody()))
      return std::nullopt;
    bool closed = false;
    if (dropped) {
      bool invalid = false;
      const char *last = sources.getCharacterData(end, &invalid);
      closed = !invalid && *last == '}';
    }
    if (!llvm::isa<clang::DeclStmt>(only) && !closed &&
        (loop == nullptr || llvm::isa<clang::Expr>(loop->getBody()))) {
      const std::optional<clang::Token> semicolon =
          clang::Lexer::findNextToken(end, sources, ast.getLangOpts());
      if (!semicolon || semicolon->isNot(clang::tok::semi))
        return std::nullopt;
      end = semicolon->getLocation();
    }
    const std::string assigned = cat(name, " = ", value, ";");
    Want wanted;
    wanted.kind = Want::Kind::Write;
    wanted.level = "certain";
    wanted.aspect = "slot";
    wanted.fact = assigned;
    // RFC 0061 amendment 32: `a = a->next;`: once it ran, `a->next` is another
    // node's. What `a` steps to is read first.
    const auto *step = llvm::dyn_cast<clang::BinaryOperator>(only);
    const clang::VarDecl *stepped =
        step != nullptr && step->getOpcode() == clang::BO_Assign
            ? variableOf(step->getLHS())
            : nullptr;
    if (stepped != nullptr &&
        llvm::StringRef(name).starts_with(stepped->getName().str() + "->")) {
      const std::string rest = freshName(name, *stepped, parent);
      if (rest.empty() || value != "NULL")
        return std::nullopt;
      const std::string own = stepped->getName().str();
      bool first = false;
      const std::string indent = indentation(only->getBeginLoc(), first);
      const std::string next = among && first ? cat("\n", indent) : " ";
      wanted.removal = clang::CharSourceRange::getCharRange(
          only->getBeginLoc(), end.getLocWithOffset(1));
      wanted.insertions.emplace_back(
          only->getBeginLoc(),
          cat(among ? "" : "{ ",
              shownType(stepped->getType()->getPointeeType(), ast), " *", rest,
              " = ", name, ";", next, assigned, next, own, " = ", rest, ";",
              among ? "" : " }"));
      wanted.description = cat("read '", name, "' into a local and write '",
                               assigned, "' before '", own, "' steps to it");
      wanted.because = takers(by);
      wanted.because.push_back(owner);
      return wanted;
    }
    if (among) {
      // (Beside others on its line, it goes there too.)
      bool first = false;
      const std::string indent = indentation(begin, first);
      wanted.insertions.emplace_back(end.getLocWithOffset(1),
                                     first ? cat("\n", indent, assigned)
                                           : cat(" ", assigned));
    } else {
      wanted.insertions.emplace_back(begin, "{ ");
      wanted.insertions.emplace_back(end.getLocWithOffset(1),
                                     cat(" ", assigned, " }"));
    }
    wanted.description = cat("write '", assigned, "' ",
                             loop != nullptr ? "after the loop" : "next");
    wanted.because = takers(by);
    wanted.because.push_back(owner);
    return wanted;
  }

  /// Whether the block that `by` takes is released there: by the library, or
  /// by a safe function of this unit from the argument `given` says.
  [[nodiscard]] bool
  endsBlock(How how, const clang::Stmt *by,
            llvm::function_ref<bool(const clang::Expr *)> given) {
    if (how == How::Released)
      return true;
    const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(by);
    if (call == nullptr)
      return false;
    const OwnerSummary &callee = summaryOf(*call);
    for (unsigned i = 0; callee.settled && i < call->getNumArgs(); ++i)
      if (const auto found = callee.releases.find(i);
          found != callee.releases.end() && found->second &&
          given(call->getArg(i)))
        return true;
    return false;
  }

  /// Whether `by` moves an owner into a local: where it goes from there is
  /// this function's to say.
  [[nodiscard]] static bool intoLocal(const clang::Stmt *by) {
    return llvm::isa_and_nonnull<clang::DeclStmt>(by) || takenBy(by) != nullptr;
  }

  /// RFC 0061 §4: null is what a slot holds after its block was released; one
  /// whose block went to another owner may be read as a reference to it.
  static void leaveToReader(std::optional<Want> &wanted) {
    if (!wanted)
      return;
    wanted->level = "choice";
    wanted->description += ", if nothing reads it as a reference after this";
  }

  //===--------------------------------------------------------------------===//
  // Loops that shift the elements of an array by one (amendment 40)
  //===--------------------------------------------------------------------===//

  /// An index: constants and variables (or members) added up.
  struct Linear {
    llvm::SmallVector<std::pair<const clang::Expr *, std::int64_t>, 4> terms;
    std::int64_t constant = 0;
  };

  void addTerm(Linear &sum, const clang::Expr *term, std::int64_t times) const {
    for (auto &[known, count] : sum.terms)
      if (sameSlot(known, term)) {
        count += times;
        llvm::erase_if(sum.terms, [](const auto &e) { return e.second == 0; });
        return;
      }
    sum.terms.emplace_back(term, times);
  }

  /// Adds `times` times `e` to `sum`; whether it is such an index.
  [[nodiscard]] bool addLinear(Linear &sum, const clang::Expr *e,
                               std::int64_t times) const {
    e = e->IgnoreParenCasts();
    clang::Expr::EvalResult value;
    if (e->EvaluateAsInt(value, ast)) {
      if (value.Val.getInt().getSignificantBits() > 32)
        return false;
      sum.constant += times * wordOf(value.Val.getInt());
      return true;
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e))
      return (binary->getOpcode() == clang::BO_Add ||
              binary->getOpcode() == clang::BO_Sub) &&
             addLinear(sum, binary->getLHS(), times) &&
             addLinear(sum, binary->getRHS(),
                       binary->getOpcode() == clang::BO_Add ? times : -times);
    // (`a[--n]` is the element at what `n` was, less one.)
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e)) {
      if (!unary->isIncrementDecrementOp() ||
          unary->getSubExpr()->HasSideEffects(ast))
        return false;
      if (unary->isPrefix())
        sum.constant += unary->isIncrementOp() ? times : -times;
      e = unary->getSubExpr()->IgnoreParenCasts();
    }
    if (!llvm::isa<clang::DeclRefExpr, clang::MemberExpr>(e) ||
        e->HasSideEffects(ast))
      return false;
    addTerm(sum, e, times);
    return true;
  }

  [[nodiscard]] static std::int64_t timesOf(const Linear &sum,
                                            const clang::VarDecl *variable) {
    for (const auto &[term, count] : sum.terms)
      if (variableOf(term) == variable)
        return count;
    return 0;
  }

  /// `a - b`.
  [[nodiscard]] Linear less(Linear a, const Linear &b) const {
    a.constant -= b.constant;
    for (const auto &[term, count] : b.terms)
      addTerm(a, term, -count);
    return a;
  }
  [[nodiscard]] bool equal(const Linear &a, const Linear &b) const {
    const Linear apart = less(a, b);
    return apart.terms.empty() && apart.constant == 0;
  }

  /// The member or the variable that says which array `base` is.
  [[nodiscard]] static const clang::ValueDecl *
  lastName(const clang::Expr *base) {
    base = base->IgnoreParenImpCasts();
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(base))
      return member->getMemberDecl();
    const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(base);
    return reference == nullptr ? nullptr : reference->getDecl();
  }

  /// `for (j = n; j > i; j--) a[j] = a[j - 1];`: the element an iteration
  /// moves from is the one that the next assigns.
  struct Shift {
    const clang::Stmt *loop = nullptr;
    const clang::ArraySubscriptExpr *to = nullptr;
    /// The element moved from last, by what the index holds after the loop,
    /// if the loop lets nothing else see or give up an element.
    std::optional<Linear> left;
    /// The same without the index, where the condition says what it holds.
    std::optional<Linear> leftAtEnd;
    /// The element assigned first, by what the index holds before the loop.
    std::optional<Linear> begins;
  };

  [[nodiscard]] std::optional<Shift> shiftOf(const clang::Expr *slot,
                                             const clang::Stmt *by) const {
    const auto *from =
        llvm::dyn_cast<clang::ArraySubscriptExpr>(slot->IgnoreParenImpCasts());
    const auto *move = llvm::dyn_cast_or_null<clang::BinaryOperator>(by);
    if (from == nullptr || move == nullptr ||
        move->getOpcode() != clang::BO_Assign ||
        move->getRHS()->IgnoreParenImpCasts() != from)
      return std::nullopt;
    const auto *to = llvm::dyn_cast<clang::ArraySubscriptExpr>(
        move->getLHS()->IgnoreParenImpCasts());
    Linear source;
    Linear target;
    if (to == nullptr || !sameSlot(to->getBase(), from->getBase()) ||
        from->HasSideEffects(ast) || to->HasSideEffects(ast) ||
        !addLinear(source, from->getIdx(), 1) ||
        !addLinear(target, to->getIdx(), 1))
      return std::nullopt;
    const Linear apart = less(target, source);
    if (!apart.terms.empty() || std::abs(apart.constant) != 1)
      return std::nullopt;

    const clang::Stmt *loop = parents.getParent(move);
    const auto *body = llvm::dyn_cast_or_null<clang::CompoundStmt>(loop);
    if (body != nullptr)
      loop = parents.getParent(body);
    const auto *counted = llvm::dyn_cast_or_null<clang::ForStmt>(loop);
    const auto *whileLoop = llvm::dyn_cast_or_null<clang::WhileStmt>(loop);
    if (counted == nullptr && whileLoop == nullptr)
      return std::nullopt;
    const clang::Stmt *whole =
        body != nullptr ? static_cast<const clang::Stmt *>(body) : move;
    const clang::Expr *condition =
        counted != nullptr ? counted->getCond() : whileLoop->getCond();
    const clang::Expr *increment =
        counted != nullptr ? counted->getInc() : nullptr;
    if (whole !=
        (counted != nullptr ? counted->getBody() : whileLoop->getBody()))
      return std::nullopt;
    const auto inLoop = [&](llvm::function_ref<void(const clang::Stmt *)> f) {
      forEachStatement(whole, f);
      if (condition != nullptr)
        forEachStatement(condition, f);
      if (increment != nullptr)
        forEachStatement(increment, f);
    };

    // The one variable of the index that the loop changes, once a turn, by
    // what brings the next target to this source; and nothing else that it
    // changes, but the elements of another array beside this one.
    const clang::VarDecl *index = nullptr;
    const clang::Stmt *step = nullptr;
    bool once = true;
    bool closed = true;
    const clang::ValueDecl *array = lastName(from->getBase());
    const auto another = [&](const clang::Expr *element) {
      const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(
          element->IgnoreParenImpCasts());
      const clang::ValueDecl *of =
          subscript == nullptr ? nullptr : lastName(subscript->getBase());
      return of != nullptr && array != nullptr && of != array;
    };
    inLoop([&](const clang::Stmt *each) {
      const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(each);
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
      const bool changes =
          (unary != nullptr && unary->isIncrementDecrementOp()) ||
          (assign != nullptr && assign->isAssignmentOp());
      if (each == move || !changes)
        return;
      const clang::VarDecl *variable =
          variableOf(unary != nullptr ? unary->getSubExpr() : assign->getLHS());
      if (variable == nullptr || timesOf(target, variable) == 0) {
        closed = closed && assign != nullptr &&
                 assign->getOpcode() == clang::BO_Assign &&
                 another(assign->getLHS()) && another(assign->getRHS());
        return;
      }
      std::int64_t added = 0;
      clang::Expr::EvalResult value;
      if (unary != nullptr)
        added = unary->isIncrementOp() ? 1 : -1;
      else if ((assign->getOpcode() == clang::BO_AddAssign ||
                assign->getOpcode() == clang::BO_SubAssign) &&
               assign->getRHS()->EvaluateAsInt(value, ast) &&
               value.Val.getInt() == 1)
        added = assign->getOpcode() == clang::BO_AddAssign ? 1 : -1;
      once = once && step == nullptr && timesOf(target, variable) == 1 &&
             added == -apart.constant && variable->hasLocalStorage() &&
             !addressed.contains(variable);
      index = variable;
      step = each;
    });
    // The loop reads no element but the ones it moves: what it moved from
    // may be null.
    inLoop([&](const clang::Stmt *each) {
      const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(each);
      Linear at;
      if (element != nullptr && element != to && element != from &&
          sameSlot(element->getBase(), from->getBase()))
        once = once && addLinear(at, element->getIdx(), 1) && equal(at, source);
    });
    if (index == nullptr || !once)
      return std::nullopt;
    Shift shift;
    shift.loop = loop;
    shift.to = to;

    // Where the step stands, and what else the loop does.
    enum class Where : std::uint8_t { Condition, Before, After };
    std::optional<Where> stepped;
    if (increment != nullptr && increment->IgnoreParens() == step)
      stepped = Where::After;
    if (condition != nullptr)
      forEachStatement(condition, [&](const clang::Stmt *each) {
        if (each == step)
          stepped = Where::Condition;
      });
    bool breaks = false;
    bool moved = false;
    if (body != nullptr)
      for (const clang::Stmt *each : body->body()) {
        if (each == move) {
          moved = true;
          continue;
        }
        if (each == step) {
          stepped = moved ? Where::After : Where::Before;
          continue;
        }
        const auto *branch = llvm::dyn_cast<clang::IfStmt>(each);
        if (branch == nullptr) {
          // (An element of another array, which was seen above.)
          closed = closed && llvm::isa<clang::BinaryOperator>(each);
          continue;
        }
        const clang::Stmt *then = branch->getThen();
        if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(then);
            block != nullptr && block->size() == 1)
          then = block->body_front();
        // (Before the body steps: the index then says which element is left.)
        closed = closed && !moved && stepped != Where::Before &&
                 branch->getElse() == nullptr && branch->getInit() == nullptr &&
                 branch->getConditionVariable() == nullptr &&
                 llvm::isa<clang::BreakStmt>(then);
        breaks = true;
      }
    // (A call may see the element that is there twice; the library's reads.)
    inLoop([&](const clang::Stmt *each) {
      if (llvm::isa<clang::StmtExpr>(each))
        closed = false;
      const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
      if (call == nullptr)
        return;
      closed = closed && rowOf(*call).entry != nullptr;
      for (unsigned i = 0; closed && i < call->getNumArgs(); ++i) {
        const clang::QualType type = parameterType(*call, i);
        closed =
            !type.isNull() && (!type->isPointerType() ||
                               (type->getPointeeType().isConstQualified() &&
                                effectOf(*call, i) == Effect::Borrow));
      }
    });
    if (!stepped || !closed || (breaks && *stepped == Where::Before))
      return shift;
    shift.left = *stepped == Where::Before ? source : target;
    shift.begins = *stepped == Where::After ? target : source;

    // `j > i`: the loop ends where the two are equal, if it began at all.
    const auto *compared =
        condition == nullptr || breaks || *stepped == Where::Condition
            ? nullptr
            : llvm::dyn_cast<clang::BinaryOperator>(condition->IgnoreParens());
    Linear gap;
    if (compared == nullptr || !compared->isComparisonOp() ||
        !compared->getLHS()->getType()->isIntegerType() ||
        !compared->getRHS()->getType()->isIntegerType() ||
        !addLinear(gap, compared->getLHS(), 1) ||
        !addLinear(gap, compared->getRHS(), -1))
      return shift;
    const std::int64_t times = timesOf(gap, index);
    const std::int64_t grows = times * -apart.constant;
    std::int64_t last = 0;
    if (std::abs(times) != 1)
      return shift;
    switch (compared->getOpcode()) {
    case clang::BO_NE:
      break;
    case clang::BO_LT:
    case clang::BO_LE:
      if (grows != 1)
        return shift;
      last = compared->getOpcode() == clang::BO_LE ? 1 : 0;
      break;
    case clang::BO_GT:
    case clang::BO_GE:
      if (grows != -1)
        return shift;
      last = compared->getOpcode() == clang::BO_GE ? -1 : 0;
      break;
    default:
      return shift;
    }
    // times * index + rest = last: the index is taken out of `left`.
    Linear end = *shift.left;
    end.constant -= times * (gap.constant - last);
    for (const auto &[term, count] : gap.terms)
      addTerm(end, term, -times * count);
    shift.leftAtEnd = std::move(end);
    return shift;
  }

  /// Whether what follows `shift`'s loop assigns the element that is left
  /// there twice before anything can see it.
  [[nodiscard]] bool filledAfter(const Shift &shift) const {
    const auto *block = llvm::dyn_cast_or_null<clang::CompoundStmt>(
        parents.getParent(shift.loop));
    if (block == nullptr || !shift.left)
      return false;
    llvm::SmallVector<Place, 8> left;
    if (shift.to->getType()->isRecordType())
      ownerFields(shift.to->getType(), Place{}, left, Members::Any);
    // What the statements passed so far added to a variable.
    Linear since;
    const auto isLeft = [&](const clang::Expr *lvalue) {
      const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(
          lvalue->IgnoreParenImpCasts());
      Linear at;
      if (element == nullptr ||
          !sameSlot(element->getBase(), shift.to->getBase()) ||
          !addLinear(at, element->getIdx(), 1))
        return false;
      for (const auto &[changed, added] : since.terms)
        for (const auto &[term, count] : at.terms)
          if (sameSlot(term, changed))
            at.constant += count * added;
      return equal(at, *shift.left) ||
             (shift.leftAtEnd && equal(at, *shift.leftAtEnd));
    };
    const auto names = [&](const clang::Expr *changed) {
      const auto in = [&](const std::optional<Linear> &index) {
        return index && llvm::any_of(index->terms, [&](const auto &term) {
                 return sameSlot(term.first, changed);
               });
      };
      return in(shift.left) || in(shift.leftAtEnd);
    };
    for (const clang::Stmt *next :
         llvm::make_range(std::next(llvm::find(block->body(), shift.loop)),
                          block->body_end())) {
      if (const auto *expression = llvm::dyn_cast<clang::Expr>(next))
        next = expression->IgnoreParenImpCasts();
      if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(next);
          unary != nullptr && unary->isIncrementDecrementOp() &&
          !unary->getSubExpr()->HasSideEffects(ast)) {
        addTerm(since, unary->getSubExpr()->IgnoreParens(),
                unary->isIncrementOp() ? 1 : -1);
        continue;
      }
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(next);
          call != nullptr && isFill(*call) && call->getNumArgs() > 0) {
        const auto *address = llvm::dyn_cast<clang::UnaryOperator>(
            call->getArg(0)->IgnoreParenCasts());
        return address != nullptr && address->getOpcode() == clang::UO_AddrOf &&
               isLeft(address->getSubExpr());
      }
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(next);
          assign != nullptr && assign->getOpcode() == clang::BO_Assign) {
        const clang::Expr *at = assign->getLHS()->IgnoreParenImpCasts();
        Place part;
        while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(at)) {
          const auto *field =
              llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
          if (member->isArrow() || field == nullptr)
            break;
          part.path.insert(part.path.begin(), stepOf(field));
          at = member->getBase()->IgnoreParenImpCasts();
        }
        if (isLeft(at)) {
          if (readsSlot(assign->getRHS(), at))
            return false;
          llvm::erase_if(
              left, [&](const Place &owner) { return part.covers(owner); });
          if (part.path.empty() || left.empty())
            return true;
          continue;
        }
      }
      if (!keepsAway(next, shift.to))
        return false;
      bool renames = false;
      forEachStatement(next, [&](const clang::Stmt *each) {
        if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(each);
            binary != nullptr && binary->isAssignmentOp())
          renames = renames || names(binary->getLHS());
        if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(each);
            unary != nullptr && unary->isIncrementDecrementOp())
          renames = renames || names(unary->getSubExpr());
      });
      if (renames)
        return false;
    }
    return false;
  }

  /// The variable that names `base`, if no function called meanwhile can reach
  /// what it leads to but through what it is given: not a global.
  [[nodiscard]] bool ownArray(const clang::Expr *base) const {
    llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
    while (true) {
      base = base->IgnoreParenCasts();
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(base)) {
        base = member->getBase();
        continue;
      }
      if (const auto *element =
              llvm::dyn_cast<clang::ArraySubscriptExpr>(base)) {
        base = element->getBase();
        continue;
      }
      if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(base);
          unary != nullptr && (unary->getOpcode() == clang::UO_Deref ||
                               unary->getOpcode() == clang::UO_AddrOf)) {
        base = unary->getSubExpr();
        continue;
      }
      const clang::VarDecl *variable = variableOf(base);
      if (variable == nullptr || !variable->hasLocalStorage() ||
          !seen.insert(variable).second)
        return false;
      if (llvm::isa<clang::ParmVarDecl>(variable))
        return !reassigned.contains(variable);
      if (!variable->getType()->isPointerType() || isOwnerVariable(*variable))
        return true;
      // (`T **a = h->items;`, which is given nothing else.)
      if (variable->getInit() == nullptr || addressed.contains(variable))
        return false;
      bool again = false;
      forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
        const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
        again = again || (assign != nullptr && assign->isAssignmentOp() &&
                          variableOf(assign->getLHS()) == variable);
      });
      if (again)
        return false;
      base = variable->getInit();
    }
  }

  /// Whether `call` can neither change an owner that its arguments lead to nor
  /// take one over.
  [[nodiscard]] bool changesNone(const clang::CallExpr &call) {
    if (const clang::FunctionDecl *callee = call.getDirectCallee();
        callee != nullptr && callee->isNoReturn())
      return true;
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      clang::QualType type = parameterType(call, i);
      if (type.isNull())
        type = call.getArg(i)->IgnoreParenImpCasts()->getType();
      if (type->isRecordType()
              ? holdsOwners(type)
              : effectOf(call, i) != Effect::Borrow || changesThrough(call, i))
        return false;
    }
    return true;
  }

  /// Whether a cast in `e` makes a number smaller: `(unsigned char)j`.
  [[nodiscard]] bool narrows(const clang::Expr *e) const {
    bool found = false;
    forEachStatement(e, [&](const clang::Stmt *each) {
      const auto *cast = llvm::dyn_cast<clang::ExplicitCastExpr>(each);
      found = found || (cast != nullptr && ast.getTypeSize(cast->getType()) <
                                               ast.getTypeSize(ast.IntTy));
    });
    return found;
  }

  /// Whether two indexes are one number, as written.
  [[nodiscard]] bool sameIndex(const clang::Expr *a,
                               const clang::Expr *b) const {
    if (a->HasSideEffects(ast) || b->HasSideEffects(ast) || narrows(a) ||
        narrows(b))
      return false;
    Linear first;
    Linear second;
    return sameSlot(a, b) || (addLinear(first, a, 1) &&
                              addLinear(second, b, 1) && equal(first, second));
  }

  /// Whether `statement` leaves in `index` what `from`, an index, was before
  /// it: `i = (i - 1) / 2`, `i /= 2`, `--i`.
  [[nodiscard]] bool stepsTo(const clang::Stmt *statement,
                             const clang::VarDecl *index,
                             const clang::Expr *from) const {
    const auto *e = llvm::dyn_cast_or_null<clang::Expr>(statement);
    if (e == nullptr)
      return false;
    e = e->IgnoreParenImpCasts();
    from = from->IgnoreParenImpCasts();
    Linear source;
    if (narrows(e) || narrows(from))
      return false;
    const bool linear = addLinear(source, from, 1);
    Linear next;
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e)) {
      if (!unary->isIncrementDecrementOp() ||
          variableOf(unary->getSubExpr()) != index)
        return false;
      next.constant = unary->isIncrementOp() ? 1 : -1;
      addTerm(next, unary->getSubExpr()->IgnoreParenImpCasts(), 1);
      return linear && equal(next, source);
    }
    const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(e);
    if (assign == nullptr || !assign->isAssignmentOp() ||
        variableOf(assign->getLHS()) != index ||
        assign->getRHS()->HasSideEffects(ast))
      return false;
    const clang::Expr *value = assign->getRHS()->IgnoreParenImpCasts();
    if (assign->getOpcode() == clang::BO_Assign)
      return sameIndex(value, from);
    const clang::BinaryOperatorKind kind =
        clang::BinaryOperator::getOpForCompoundAssignment(assign->getOpcode());
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(from);
        binary != nullptr && binary->getOpcode() == kind &&
        variableOf(binary->getLHS()->IgnoreParenImpCasts()) == index &&
        sameSlot(binary->getRHS(), value))
      return true;
    addTerm(next, assign->getLHS()->IgnoreParenImpCasts(), 1);
    return linear && (kind == clang::BO_Add || kind == clang::BO_Sub) &&
           addLinear(next, value, kind == clang::BO_Add ? 1 : -1) &&
           equal(next, source);
  }

  /// Amendment 52: `a[i] = a[e]; i = e;` in a loop, the sift of a binary heap
  /// and an insertion sort: `a[i]` is the one element that is there twice at
  /// the head of the loop and after it. Nothing in the loop reads or changes
  /// it, takes an element over, or leaves the function.
  [[nodiscard]] std::optional<Shift> holeOf(const clang::Expr *slot,
                                            const clang::Stmt *by) {
    const auto *first =
        llvm::dyn_cast<clang::ArraySubscriptExpr>(slot->IgnoreParenImpCasts());
    const auto *taken = llvm::dyn_cast_or_null<clang::BinaryOperator>(by);
    if (first == nullptr || taken == nullptr)
      return std::nullopt;
    const clang::Expr *base = first->getBase();
    const clang::VarDecl *index = nullptr;
    // The element that a move fills, and the one it takes.
    using Pair = std::pair<const clang::ArraySubscriptExpr *,
                           const clang::ArraySubscriptExpr *>;
    const auto movedBy = [&](const clang::Stmt *statement) -> Pair {
      const auto *move = llvm::dyn_cast<clang::BinaryOperator>(statement);
      if (move == nullptr || move->getOpcode() != clang::BO_Assign)
        return {};
      const auto *to = llvm::dyn_cast<clang::ArraySubscriptExpr>(
          move->getLHS()->IgnoreParenImpCasts());
      const auto *from = llvm::dyn_cast<clang::ArraySubscriptExpr>(
          move->getRHS()->IgnoreParenImpCasts());
      if (to == nullptr || from == nullptr || to->HasSideEffects(ast) ||
          from->HasSideEffects(ast) || !sameSlot(to->getBase(), base) ||
          !sameSlot(from->getBase(), base) ||
          (index != nullptr &&
           variableOf(to->getIdx()->IgnoreParenImpCasts()) != index))
        return {};
      return {to, from};
    };
    const Pair move = movedBy(taken);
    if (move.second != first)
      return std::nullopt;
    index = variableOf(move.first->getIdx()->IgnoreParenImpCasts());
    if (index == nullptr || !index->hasLocalStorage() ||
        addressed.contains(index) || !index->getType()->isIntegerType() ||
        ast.getTypeSize(index->getType()) < ast.getTypeSize(ast.IntTy))
      return std::nullopt;

    const clang::Stmt *loop = parents.getParent(taken);
    while (llvm::isa_and_nonnull<clang::CompoundStmt, clang::IfStmt>(loop))
      loop = parents.getParent(loop);
    const clang::Stmt *body = nullptr;
    const clang::Expr *increment = nullptr;
    if (const auto *counted = llvm::dyn_cast_or_null<clang::ForStmt>(loop)) {
      body = counted->getBody();
      increment = counted->getInc();
    } else if (const auto *whileLoop =
                   llvm::dyn_cast_or_null<clang::WhileStmt>(loop)) {
      body = whileLoop->getBody();
    } else if (const auto *doLoop =
                   llvm::dyn_cast_or_null<clang::DoStmt>(loop)) {
      body = doLoop->getBody();
    } else {
      return std::nullopt;
    }

    llvm::DenseSet<const clang::ValueDecl *> names;
    forEachStatement(base, [&](const clang::Stmt *each) {
      if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(each))
        names.insert(reference->getDecl());
      else if (const auto *field = llvm::dyn_cast<clang::MemberExpr>(each))
        names.insert(field->getMemberDecl());
    });
    const auto element =
        [&](const clang::Stmt *each) -> const clang::ArraySubscriptExpr * {
      const auto *found = llvm::dyn_cast<clang::ArraySubscriptExpr>(each);
      return found != nullptr && sameSlot(found->getBase(), base) ? found
                                                                  : nullptr;
    };
    const auto atHole = [&](const clang::ArraySubscriptExpr &found) {
      return variableOf(found.getIdx()->IgnoreParenCasts()) == index;
    };
    // An assignment that moves no element of the array: of a number, or
    // between two elements of another array beside it.
    const auto beside = [&](const clang::BinaryOperator &assign) {
      const clang::Expr *to = assign.getLHS()->IgnoreParenImpCasts();
      const clang::ValueDecl *name = nullptr;
      if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(to))
        name = lastName(subscript->getBase());
      else
        name = lastName(to);
      if (name == nullptr || names.contains(name))
        return false;
      if (to->getType()->isArithmeticType() || to->getType()->isEnumeralType())
        return true;
      const auto *from = llvm::dyn_cast<clang::ArraySubscriptExpr>(
          assign.getRHS()->IgnoreParenImpCasts());
      const clang::ValueDecl *other =
          from == nullptr ? nullptr : lastName(from->getBase());
      return assign.getOpcode() == clang::BO_Assign &&
             llvm::isa<clang::ArraySubscriptExpr>(to) && other != nullptr &&
             !names.contains(other);
    };

    // Each move is followed by its step. (`a[i] = a[p]; a[i]->at = i; i = p;`:
    // the element is whole between them, and `a[p]` is the one that is not.)
    bool increments = false;
    llvm::DenseSet<const clang::Stmt *> filled;
    llvm::DenseSet<const clang::Stmt *> steps;
    const auto stepAfter = [&](const clang::Stmt *at, const Pair &moved) {
      const auto *from = moved.second->getIdx();
      const clang::Stmt *parent = parents.getParent(at);
      const auto *block = llvm::dyn_cast_or_null<clang::CompoundStmt>(parent);
      if (block != nullptr)
        for (const clang::Stmt *next : llvm::make_range(
                 std::next(llvm::find(block->body(), at)), block->body_end())) {
          if (stepsTo(next, index, from)) {
            steps.insert(llvm::cast<clang::Expr>(next)->IgnoreParenImpCasts());
            return true;
          }
          const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(next);
          if (assign == nullptr || !assign->isAssignmentOp() ||
              variableOf(assign->getLHS()) != nullptr || !beside(*assign))
            return false;
          bool apart = true;
          llvm::SmallVector<const clang::Stmt *, 4> whole;
          forEachStatement(assign, [&](const clang::Stmt *each) {
            if (const auto *found = element(each)) {
              apart = apart && atHole(*found);
              whole.push_back(found);
            }
            const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(each);
            const auto *inner = llvm::dyn_cast<clang::BinaryOperator>(each);
            apart = apart && !llvm::isa<clang::CallExpr>(each) &&
                    (unary == nullptr || !unary->isIncrementDecrementOp()) &&
                    (inner == nullptr || inner == assign ||
                     !inner->isAssignmentOp());
          });
          // (What names the element that the move took is as it was.)
          forEachStatement(from, [&](const clang::Stmt *each) {
            const auto *member = llvm::dyn_cast<clang::MemberExpr>(each);
            apart = apart &&
                    (member == nullptr ||
                     member->getMemberDecl() != lastName(assign->getLHS()));
          });
          if (!apart)
            return false;
          filled.insert(whole.begin(), whole.end());
        }
      if ((parent == body && block != nullptr) || at == body) {
        increments = increment != nullptr && stepsTo(increment, index, from);
        if (increments)
          steps.insert(increment->IgnoreParenImpCasts());
        return increments;
      }
      return false;
    };
    llvm::DenseSet<const clang::Stmt *> moves;
    bool closed = true;
    forEachStatement(body, [&](const clang::Stmt *each) {
      const Pair moved = movedBy(each);
      if (moved.first == nullptr)
        return;
      closed = closed && stepAfter(each, moved);
      moves.insert(each);
      filled.insert(moved.first);
    });

    const bool own = ownArray(base);
    forEachStatement(loop, [&](const clang::Stmt *each) {
      if (!closed || moves.contains(each) || steps.contains(each))
        return;
      if (llvm::isa<clang::ReturnStmt, clang::GotoStmt, clang::IndirectGotoStmt,
                    clang::LabelStmt, clang::AsmStmt, clang::StmtExpr>(each) ||
          (increments && llvm::isa<clang::ContinueStmt>(each))) {
        closed = false;
        return;
      }
      const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(each);
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
      const bool stepped = unary != nullptr && unary->isIncrementDecrementOp();
      if (stepped || (assign != nullptr && assign->isAssignmentOp())) {
        const clang::VarDecl *variable =
            variableOf(stepped ? unary->getSubExpr() : assign->getLHS());
        // (The start of a `for` sets the index.)
        const auto *counted = llvm::dyn_cast<clang::ForStmt>(loop);
        const bool starts = counted != nullptr && variable == index &&
                            within(counted->getInit(), each);
        if (variable != nullptr && variable->hasLocalStorage())
          closed = starts || (variable != index && !names.contains(variable));
        else if (stepped)
          closed = !names.contains(lastName(unary->getSubExpr()));
        else
          closed = beside(*assign);
      }
      if (const auto *found = element(each)) {
        const auto *above = llvm::dyn_cast_or_null<clang::UnaryOperator>(
            parents.getParentIgnoreParens(found));
        if ((atHole(*found) && !filled.contains(found)) ||
            (above != nullptr && above->getOpcode() == clang::UO_AddrOf))
          closed = false;
      } else if (const auto *e = llvm::dyn_cast<clang::Expr>(each);
                 e != nullptr && e == e->IgnoreParenImpCasts() &&
                 sameSlot(base, e)) {
        // The array itself goes nowhere.
        const auto *above = llvm::dyn_cast_or_null<clang::ArraySubscriptExpr>(
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
            parents.getParentIgnoreParenImpCasts(const_cast<clang::Expr *>(e)));
        if (above == nullptr || above->getBase()->IgnoreParenImpCasts() != e)
          closed = false;
      }
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each))
        closed = closed && changesNone(*call) &&
                 (own || rowOf(*call).entry != nullptr ||
                  (call->getDirectCallee() != nullptr &&
                   call->getDirectCallee()->isNoReturn()));
    });
    if (!closed)
      return std::nullopt;
    Shift hole;
    hole.loop = loop;
    hole.to = move.first;
    hole.left.emplace();
    addTerm(*hole.left, move.first->getIdx()->IgnoreParenCasts(), 1);
    return hole;
  }

  /// Amendment 52: `x = a[i]; j = i; while (…) { a[j] = a[j - 1]; --j; }
  /// a[j] = x;`: `by` takes the element that such a loop fills first, or the
  /// statement after it where the loop does not run.
  [[nodiscard]] bool startsHole(const clang::Expr *slot,
                                const clang::Stmt *by) {
    const auto *taken =
        llvm::dyn_cast<clang::ArraySubscriptExpr>(slot->IgnoreParenImpCasts());
    if (taken == nullptr || taken->HasSideEffects(ast))
      return false;
    const auto [block, statement] = statementOf(by);
    if (block == nullptr || !llvm::isa<clang::Expr, clang::DeclStmt>(statement))
      return false;
    // The variables that are the element's index.
    llvm::SmallPtrSet<const clang::VarDecl *, 2> indexes;
    if (const clang::VarDecl *own =
            variableOf(taken->getIdx()->IgnoreParenImpCasts()))
      indexes.insert(own);
    const auto sets = [&](const clang::VarDecl *variable,
                          const clang::Expr *value) {
      if (sameIndex(value, taken->getIdx()))
        indexes.insert(variable);
      else
        indexes.erase(variable);
    };
    // One declaration or assignment, which reads no element.
    const auto passes = [&](const clang::Stmt *each) {
      if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(each))
        return llvm::all_of(declared->decls(), [&](const clang::Decl *decl) {
          const auto *variable = llvm::dyn_cast<clang::VarDecl>(decl);
          if (variable == nullptr)
            return false;
          if (variable->getInit() == nullptr)
            return true;
          if (!keepsAway(variable->getInit(), slot))
            return false;
          sets(variable, variable->getInit());
          return true;
        });
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
      const clang::VarDecl *variable =
          assign == nullptr || assign->getOpcode() != clang::BO_Assign
              ? nullptr
              : variableOf(assign->getLHS());
      if (variable == nullptr || !keepsAway(assign, slot))
        return false;
      sets(variable, assign->getRHS());
      return true;
    };
    for (const clang::Stmt *next :
         llvm::make_range(std::next(llvm::find(block->body(), statement)),
                          block->body_end())) {
      if (llvm::isa<clang::Expr, clang::DeclStmt>(next)) {
        if (!passes(next))
          return false;
        continue;
      }
      if (const auto *counted = llvm::dyn_cast<clang::ForStmt>(next);
          counted != nullptr && counted->getInit() != nullptr &&
          !passes(counted->getInit()))
        return false;
      bool filled = false;
      forEachStatement(next, [&](const clang::Stmt *each) {
        const auto *move = llvm::dyn_cast<clang::BinaryOperator>(each);
        if (filled || move == nullptr ||
            move->getOpcode() != clang::BO_Assign ||
            !llvm::isa<clang::ArraySubscriptExpr>(
                move->getRHS()->IgnoreParenImpCasts()))
          return;
        const std::optional<Shift> hole = holeOf(move->getRHS(), move);
        filled = hole && hole->loop == next &&
                 sameSlot(hole->to->getBase(), taken->getBase()) &&
                 indexes.contains(
                     variableOf(hole->to->getIdx()->IgnoreParenImpCasts())) &&
                 filledAfter(*hole);
      });
      return filled;
    }
    return false;
  }

  /// Amendment 136: `free(a[i]); for (j = i; j < n - 1; j++) a[j] = a[j + 1];
  /// a[--n] = NULL;`, or `x = a[i]; j = i - 1; while (…) { a[j + 1] = a[j];
  /// j--; } a[j + 1] = x;`: a loop that shifts elements assigns the one that
  /// `by` takes out first, and what follows it the one that is left.
  [[nodiscard]] bool startsShift(const clang::Expr *slot,
                                 const clang::Stmt *by) const {
    const clang::ArraySubscriptExpr *taken = elementOf(slot);
    const auto [block, statement] = statementOf(by);
    Linear first;
    if (taken == nullptr || block == nullptr || taken->HasSideEffects(ast) ||
        !llvm::isa<clang::Expr, clang::DeclStmt>(statement) ||
        !addLinear(first, taken->getIdx(), 1))
      return false;
    // What the locals set since hold.
    llvm::SmallVector<std::pair<const clang::VarDecl *, Linear>, 4> values;
    const auto known = [&](Linear index) {
      for (const auto &[variable, value] : values)
        if (const std::int64_t times = timesOf(index, variable); times != 0) {
          llvm::erase_if(index.terms, [&](const auto &term) {
            return variableOf(term.first) == variable;
          });
          index.constant += times * value.constant;
          for (const auto &[term, count] : value.terms)
            addTerm(index, term, times * count);
        }
      return index;
    };
    // Whether `variable`, which is assigned `value`, is one of the locals.
    const auto sets = [&](const clang::VarDecl *variable,
                          const clang::Expr *value) {
      Linear made;
      const auto uses = [&](const Linear &index) {
        return timesOf(index, variable) != 0;
      };
      if (variable == nullptr || !variable->hasLocalStorage() ||
          addressed.contains(variable) || !keepsAway(value, slot) ||
          uses(first) || llvm::any_of(values, [&](const auto &each) {
            return each.first == variable || uses(each.second);
          }))
        return false;
      if (variable->getType()->isIntegerType() && !narrows(value) &&
          addLinear(made, value, 1))
        values.emplace_back(variable, known(std::move(made)));
      return true;
    };
    const auto passes = [&](const clang::Stmt *each) {
      if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(each))
        return llvm::all_of(declared->decls(), [&](const clang::Decl *decl) {
          const auto *variable = llvm::dyn_cast<clang::VarDecl>(decl);
          return variable != nullptr && (variable->getInit() == nullptr ||
                                         sets(variable, variable->getInit()));
        });
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
      return assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
             !assign->getRHS()->HasSideEffects(ast) &&
             sets(variableOf(assign->getLHS()), assign->getRHS());
    };
    for (const clang::Stmt *next :
         llvm::make_range(std::next(llvm::find(block->body(), statement)),
                          block->body_end())) {
      if (llvm::isa<clang::Expr, clang::DeclStmt>(next)) {
        if (!passes(next))
          return false;
        continue;
      }
      if (const auto *counted = llvm::dyn_cast<clang::ForStmt>(next);
          counted != nullptr && counted->getInit() != nullptr &&
          !passes(counted->getInit()))
        return false;
      bool filled = false;
      forEachStatement(next, [&](const clang::Stmt *each) {
        const auto *move = llvm::dyn_cast<clang::BinaryOperator>(each);
        if (filled || move == nullptr || move->getOpcode() != clang::BO_Assign)
          return;
        const std::optional<Shift> shift = shiftOf(move->getRHS(), move);
        filled = shift && shift->loop == next && shift->begins &&
                 sameSlot(shift->to->getBase(), taken->getBase()) &&
                 equal(known(*shift->begins), first) && filledAfter(*shift);
      });
      return filled;
    }
    return false;
  }

  /// Amendment 131: `a[i] = a[n - 1]; a[--n] = NULL;`: the element that moves
  /// is assigned by another name for its index.
  [[nodiscard]] std::optional<Shift> lastOf(const clang::Expr *slot,
                                            const clang::Stmt *by) const {
    const auto *from =
        llvm::dyn_cast<clang::ArraySubscriptExpr>(slot->IgnoreParenImpCasts());
    Linear index;
    if (from == nullptr || from->HasSideEffects(ast) ||
        !llvm::isa_and_nonnull<clang::CompoundStmt>(parents.getParent(by)) ||
        !addLinear(index, from->getIdx(), 1))
      return std::nullopt;
    Shift last;
    last.loop = by;
    last.to = from;
    last.left = std::move(index);
    return last;
  }

  /// Whether `slot`, from which `by` moves a block, is assigned before anything
  /// can read it, by its name or by another.
  [[nodiscard]] bool emptiedAfter(const clang::Expr *slot,
                                  const clang::Stmt *by) const {
    if (assignedNext(slot, by))
      return true;
    const std::optional<Shift> last = lastOf(slot, by);
    return last && filledAfter(*last);
  }

  /// RFC 0062 §5: the slot that `by` gives up, which the flow does not name.
  /// (An index that steps back is one past what is counted.)
  void leavesSlot(const clang::Expr *slot, const clang::Stmt *by) {
    if (!emit || summary != nullptr || !slot->getType()->isPointerType() ||
        slot->HasSideEffects(ast))
      return;
    // What may run before the slot is assigned: what follows here, and
    // before it where a loop starts again.
    const clang::Stmt *within = by;
    bool loops = false;
    for (const clang::Stmt *each = by; each != nullptr;
         each = parents.getParent(each)) {
      within = each;
      loops = loops ||
              llvm::isa<clang::ForStmt, clang::WhileStmt, clang::DoStmt>(each);
    }
    forEachStatement(within, [&](const clang::Stmt *each) {
      const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
      if (call == nullptr || rowOf(*call).entry != nullptr ||
          (!loops && call != by &&
           sources.isBeforeInTranslationUnit(call->getEndLoc(),
                                             by->getBeginLoc())) ||
          (call == by && !loops))
        return;
      leftBy(by, call, slot->getType(), true);
    });
  }

  /// Amendment 120: `*at = r;`, a later statement of the block that `passes`,
  /// `r->next = old->next;`, is in, before which nothing reads `old->next`:
  /// it takes `old` out.
  struct TakenLater {
    const clang::BinaryOperator *take = nullptr;
    /// `old->next = NULL;` runs before it.
    bool cleared = false;
  };
  [[nodiscard]] TakenLater takenLater(const clang::Stmt *passes) const {
    const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(passes);
    if (assign == nullptr || !replacing.passesOn(*assign))
      return {};
    const auto *link =
        llvm::cast<clang::MemberExpr>(assign->getRHS()->IgnoreParenCasts());
    const clang::VarDecl *into = variableOf(
        llvm::cast<clang::MemberExpr>(assign->getLHS()->IgnoreParens())
            ->getBase()
            ->IgnoreParenImpCasts());
    const auto [compound, statement] = statementOf(passes);
    if (compound == nullptr || statement != passes || into == nullptr ||
        storedLocals.contains(into))
      return {};
    TakenLater found;
    const auto *next = std::next(llvm::find(compound->body(), statement));
    for (; next != compound->body_end(); ++next) {
      const auto *store = llvm::dyn_cast<clang::BinaryOperator>(*next);
      if (store != nullptr && replacing.puts(*store) &&
          reads(store->getRHS(), *into)) {
        found.take = store;
        return found;
      }
      if (store != nullptr && store->getOpcode() == clang::BO_Assign &&
          sameSlot(link, store->getLHS()) &&
          classify(store->getRHS()).kind == Value::Kind::Null)
        found.cleared = true;
      else if (!leavesAlone(*next, link))
        return {};
    }
    return {};
  }

  /// Whether the place that lent `old` is assigned next, as `takenLater` says.
  [[nodiscard]] bool takenNext(const clang::Stmt *passes) const {
    const TakenLater later = takenLater(passes);
    if (later.take == nullptr || here == nullptr)
      return false;
    const auto *assign = llvm::cast<clang::BinaryOperator>(passes);
    const auto *link =
        llvm::cast<clang::MemberExpr>(assign->getRHS()->IgnoreParenCasts());
    const clang::VarDecl *old =
        variableOf(link->getBase()->IgnoreParenImpCasts());
    const auto state = here->owners.find(Place{.root = old});
    const clang::Expr *slot =
        state != here->owners.end() && state->second.how == How::Lent
            ? lentFrom(state->second.cause)
            : nullptr;
    return slot != nullptr && sameSlot(later.take->getLHS(), stripCasts(slot));
  }

  /// `old` was taken out by `take`: what its link holds, which went to the
  /// node in its place.
  void noteGoneOn(Flow &flow, const clang::VarDecl &old,
                  const clang::Stmt *take) const {
    const auto [compound, statement] = statementOf(take);
    if (compound == nullptr)
      return;
    for (const clang::Stmt *each : compound->body()) {
      if (each == statement)
        return;
      const TakenLater later = takenLater(each);
      if (later.take != take)
        continue;
      const auto *link =
          llvm::cast<clang::MemberExpr>(llvm::cast<clang::BinaryOperator>(each)
                                            ->getRHS()
                                            ->IgnoreParenCasts());
      if (variableOf(link->getBase()->IgnoreParenImpCasts()) != &old)
        continue;
      const Place place = Place{.root = &old}.with(StepDeref).with(
          stepOf(llvm::cast<clang::FieldDecl>(link->getMemberDecl())));
      flow.owners[place] = later.cleared ? OwnerState{.bits = StateNull}
                                         : OwnerState{.bits = StateMoved,
                                                      .how = How::Stored,
                                                      .cause = each};
    }
  }

  /// Amendment 136: whether the function reads `slot` again, by its name,
  /// after `by` took what it holds. What changes the element that it names, or
  /// assigns it, ends the search.
  [[nodiscard]] bool readAgain(const clang::Expr *slot,
                               const clang::Stmt *by) const {
    llvm::SmallPtrSet<const clang::ValueDecl *, 4> names;
    forEachStatement(slot, [&](const clang::Stmt *each) {
      if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(each))
        names.insert(reference->getDecl());
      else if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(each))
        names.insert(member->getMemberDecl());
    });
    const auto renames = [&](const clang::Stmt *each) {
      const clang::Expr *changed = nullptr;
      if (const auto *step = llvm::dyn_cast<clang::UnaryOperator>(each);
          step != nullptr && step->isIncrementDecrementOp())
        changed = step->getSubExpr();
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
          assign != nullptr && assign->isAssignmentOp())
        changed = assign->getLHS();
      return changed != nullptr &&
             (sameSlot(changed, slot) || names.contains(lastName(changed)));
    };
    const auto readsIt = [&](const clang::Stmt *root) {
      bool found = false;
      forEachStatement(root, [&](const clang::Stmt *each) {
        const auto *e = llvm::dyn_cast<clang::Expr>(each);
        if (found || e == nullptr || e == slot->IgnoreParenImpCasts() ||
            e != e->IgnoreParenImpCasts() || !sameSlot(e, slot))
          return;
        const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(
            parents.getParentIgnoreParens(e));
        found = assign == nullptr || assign->getOpcode() != clang::BO_Assign ||
                assign->getLHS()->IgnoreParens() != e;
      });
      return found;
    };
    const clang::Stmt *child = by;
    for (const clang::Stmt *parent = parents.getParent(child);
         parent != nullptr; child = parent, parent = parents.getParent(child)) {
      if (llvm::isa<clang::ReturnStmt>(parent))
        return readsIt(parent);
      if (llvm::isa<clang::ForStmt, clang::WhileStmt, clang::DoStmt>(parent)) {
        bool moves = false;
        forEachStatement(parent, [&](const clang::Stmt *each) {
          moves = moves || renames(each);
        });
        // (The next turn takes the same one.)
        return !moves;
      }
      const auto *compound = llvm::dyn_cast<clang::CompoundStmt>(parent);
      if (compound == nullptr)
        continue;
      for (const clang::Stmt *next :
           llvm::make_range(std::next(llvm::find(compound->body(), child)),
                            compound->body_end())) {
        if (readsIt(next))
          return true;
        bool ended =
            llvm::isa<clang::ReturnStmt, clang::BreakStmt, clang::ContinueStmt>(
                next);
        if (llvm::isa<clang::Expr>(next))
          forEachStatement(next, [&](const clang::Stmt *each) {
            ended = ended || renames(each);
          });
        if (ended)
          return false;
      }
    }
    return false;
  }

  /// Whether the index of `slot` lowers a count: `a[--n]`. (One that goes up
  /// elsewhere in the function only walks.)
  [[nodiscard]] bool lowersCount(const clang::Expr *slot) const {
    llvm::SmallPtrSet<const clang::ValueDecl *, 2> lowered;
    forEachStatement(elementOf(slot)->getIdx(), [&](const clang::Stmt *each) {
      if (const auto *step = llvm::dyn_cast<clang::UnaryOperator>(each);
          step != nullptr && step->isDecrementOp())
        lowered.insert(lastName(step->getSubExpr()));
    });
    lowered.erase(nullptr);
    if (lowered.empty())
      return false;
    bool raised = false;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      const auto *step = llvm::dyn_cast<clang::UnaryOperator>(each);
      raised = raised || (step != nullptr && step->isIncrementOp() &&
                          lowered.contains(lastName(step->getSubExpr())));
    });
    return !raised;
  }

  /// Amendment 136: whether the function shows that the array of `slot` holds
  /// fewer elements after `by`: a count beside it is lowered, or, of an array
  /// that a variable names, one that a parameter points to, or a variable
  /// declared where the array is.
  [[nodiscard]] bool holdsFewer(const clang::Expr *slot,
                                const clang::Stmt *by) const {
    const clang::ArraySubscriptExpr *element = elementOf(slot);
    bool lowers = lowersCount(slot);
    if (lowers || leavesArray(slot, by))
      return true;
    const clang::VarDecl *array = variableOf(element->getBase());
    if (array == nullptr)
      return false;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      const clang::Expr *lowered = nullptr;
      if (const auto *step = llvm::dyn_cast<clang::UnaryOperator>(each);
          step != nullptr && step->isDecrementOp())
        lowered = step->getSubExpr();
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
          assign != nullptr && (assign->getOpcode() == clang::BO_Assign ||
                                assign->getOpcode() == clang::BO_SubAssign))
        lowered = assign->getLHS();
      if (lowered == nullptr || !lowered->getType()->isIntegerType())
        return;
      lowered = lowered->IgnoreParens();
      if (const auto *through = llvm::dyn_cast<clang::UnaryOperator>(lowered);
          through != nullptr && through->getOpcode() == clang::UO_Deref)
        lowers = lowers || llvm::isa_and_nonnull<clang::ParmVarDecl>(
                               variableOf(through->getSubExpr()));
      const clang::VarDecl *count = variableOf(lowered);
      lowers = lowers || (count != nullptr && !array->hasLocalStorage() &&
                          !count->hasLocalStorage());
    });
    return lowers;
  }

  /// What `condition` says of two indexes where it is `holds`.
  struct Order {
    /// They are not the same.
    bool apart = false;
    /// The first is not below the second.
    bool past = false;
  };
  /// The order of the indexes whose difference is `apart` (the first less the
  /// second), of the values that they have after `condition`.
  [[nodiscard]] Order orderIn(const clang::Expr *condition, bool holds,
                              const Linear &apart) const {
    condition = condition->IgnoreParenImpCasts();
    if (const auto *negated = llvm::dyn_cast<clang::UnaryOperator>(condition);
        negated != nullptr && negated->getOpcode() == clang::UO_LNot)
      return orderIn(negated->getSubExpr(), !holds, apart);
    const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(condition);
    if (binary != nullptr &&
        binary->getOpcode() == (holds ? clang::BO_LAnd : clang::BO_LOr)) {
      const Order first = orderIn(binary->getLHS(), holds, apart);
      const Order second = orderIn(binary->getRHS(), holds, apart);
      return {.apart = first.apart || second.apart,
              .past = first.past || second.past};
    }
    // `condition` is `sum op 0`.
    Linear sum;
    clang::BinaryOperatorKind op = clang::BO_NE;
    if (binary != nullptr && binary->isComparisonOp()) {
      if (!binary->getLHS()->getType()->isIntegerType() ||
          !addLinear(sum, binary->getLHS(), 1) ||
          !addLinear(sum, binary->getRHS(), -1))
        return {};
      op = binary->getOpcode();
    } else if (!condition->getType()->isIntegerType() ||
               !addLinear(sum, condition, 1)) {
      return {};
    }
    if (!holds)
      op = clang::BinaryOperator::negateComparisonOp(op);
    // (`--n > 0` is of what `n` is afterwards.)
    changedIn(condition, sum);
    const auto says = [&](const Linear &difference,
                          clang::BinaryOperatorKind as) -> Order {
      const Linear left = less(difference, apart);
      if (!left.terms.empty())
        return {};
      // `apart + by as 0`
      const std::int64_t by = left.constant;
      switch (as) {
      case clang::BO_LT:
        return {.apart = by >= 0};
      case clang::BO_LE:
        return {.apart = by >= 1};
      case clang::BO_GT:
        return {.apart = by <= 0, .past = by <= 1};
      case clang::BO_GE:
        return {.apart = by <= -1, .past = by <= 0};
      case clang::BO_EQ:
        return {.apart = by != 0, .past = by <= 0};
      case clang::BO_NE:
        return {.apart = by == 0};
      default:
        return {};
      }
    };
    const Order one = says(sum, op);
    const Order other = says(less(Linear{}, sum),
                             clang::BinaryOperator::reverseComparisonOp(op));
    return {.apart = one.apart || other.apart, .past = one.past || other.past};
  }

  /// `index`, of the values that its variables had before `statement`, made
  /// one of those that they have after it, if it only steps them.
  bool changedIn(const clang::Stmt *statement, Linear &index) const {
    bool plain = true;
    forEachStatement(statement, [&](const clang::Stmt *each) {
      const clang::Expr *changed = nullptr;
      std::int64_t by = 0;
      if (const auto *step = llvm::dyn_cast<clang::UnaryOperator>(each);
          step != nullptr && step->isIncrementDecrementOp()) {
        changed = step->getSubExpr();
        by = step->isIncrementOp() ? 1 : -1;
      } else if (const auto *assign =
                     llvm::dyn_cast<clang::BinaryOperator>(each);
                 assign != nullptr && assign->isAssignmentOp()) {
        changed = assign->getLHS();
        clang::Expr::EvalResult value;
        if ((assign->getOpcode() == clang::BO_SubAssign ||
             assign->getOpcode() == clang::BO_AddAssign) &&
            assign->getRHS()->EvaluateAsInt(value, ast) &&
            value.Val.getInt().getSignificantBits() <= 32)
          by = assign->getOpcode() == clang::BO_SubAssign
                   ? -wordOf(value.Val.getInt())
                   : wordOf(value.Val.getInt());
      }
      if (changed == nullptr || !changed->getType()->isIntegerType())
        return;
      const clang::ValueDecl *name = lastName(changed);
      for (const auto &[term, times] : index.terms) {
        if (by != 0 && sameSlot(term, changed))
          index.constant -= times * by;
        else if (name == nullptr || lastName(term) == name)
          plain = false;
      }
    });
    return plain;
  }

  /// Amendment 138: whether the tests around `at`, or that left before it, say
  /// that the element `other` is not `slot`, the last of its array, which `by`
  /// took: `x = a[--n]; if (i < n) { free(a[i]); a[i] = x; }`.
  [[nodiscard]] bool testedApart(const clang::Expr *other,
                                 const clang::Expr *slot, const clang::Stmt *by,
                                 const clang::Stmt *at) const {
    const clang::Expr *index = elementOf(other)->getIdx();
    const auto [compound, statement] = statementOf(by);
    Linear first;
    Linear last;
    if (compound == nullptr || index->HasSideEffects(ast) ||
        !addLinear(first, index, 1) ||
        !addLinear(last, elementOf(slot)->getIdx(), 1) ||
        !changedIn(statement, last))
      return false;
    const auto passes = [&](const clang::Stmt *each) {
      Linear before = first;
      return changedIn(each, last) && changedIn(each, before) &&
             before.constant == first.constant;
    };
    const auto *next = std::next(llvm::find(compound->body(), statement));
    const clang::Stmt *const *end = compound->body_end();
    while (next != end) {
      const clang::Stmt *each = *next++;
      const auto *branch = llvm::dyn_cast<clang::IfStmt>(each);
      if (!within(each, at)) {
        // (`if (i == n) { free(x); return; }`)
        const bool leaves = branch != nullptr && branch->getElse() == nullptr &&
                            ends(branch->getThen(), /*leaves=*/true);
        if (!passes(leaves ? branch->getCond() : each))
          return false;
        if (leaves &&
            orderIn(branch->getCond(), /*holds=*/false, less(first, last))
                .apart)
          return true;
        continue;
      }
      if (branch == nullptr || !passes(branch->getCond()))
        return false;
      const bool holds = within(branch->getThen(), at);
      if (!holds && !within(branch->getElse(), at))
        return false;
      if (orderIn(branch->getCond(), holds, less(first, last)).apart) {
        const clang::Stmt *taken =
            holds ? branch->getThen() : branch->getElse();
        Linear before = first;
        return changedIn(taken, before) && before.constant == first.constant;
      }
      const auto *body = llvm::dyn_cast<clang::CompoundStmt>(
          holds ? branch->getThen() : branch->getElse());
      if (body == nullptr)
        return false;
      next = body->body_begin();
      end = body->body_end();
    }
    return false;
  }

  /// Amendment 138: `x = a[i]; n--; if (i < n) a[i] = a[n];`, after which
  /// `a[i]` was assigned or is no element: the test that says so.
  struct Removed {
    const clang::Expr *test = nullptr;
    /// Where `test` is this, the element was the last one.
    bool last = false;
    /// The local that holds the last element's block. It holds none there: `x`
    /// has it.
    const clang::VarDecl *local = nullptr;
  };
  [[nodiscard]] std::optional<Removed> removedAt(const clang::Expr *slot,
                                                 const clang::Stmt *by) const {
    const clang::ArraySubscriptExpr *taken = elementOf(slot);
    const auto [compound, statement] = statementOf(by);
    Linear index;
    if (ast.getLangOpts().CPlusPlus || taken == nullptr ||
        compound == nullptr || taken->HasSideEffects(ast) ||
        !llvm::isa<clang::Expr, clang::DeclStmt>(statement) ||
        !addLinear(index, taken->getIdx(), 1))
      return std::nullopt;
    // What the locals set since hold, of the values that variables have now.
    llvm::SmallVector<std::pair<const clang::VarDecl *, Linear>, 4> values;
    const auto known = [&](Linear sum) {
      for (const auto &[variable, value] : values)
        if (const std::int64_t times = timesOf(sum, variable); times != 0) {
          llvm::erase_if(sum.terms, [&, local = variable](const auto &term) {
            return variableOf(term.first) == local;
          });
          sum.constant += times * value.constant;
          for (const auto &[term, count] : value.terms)
            addTerm(sum, term, times * count);
        }
      return sum;
    };
    Removed found;
    // The index of the element that `found.local` was read from.
    Linear moved;
    // An index of the array of `slot` that `e` reads.
    const auto elementIndex =
        [&](const clang::Expr *e) -> std::optional<Linear> {
      const auto *element =
          llvm::dyn_cast<clang::ArraySubscriptExpr>(e->IgnoreParenCasts());
      Linear at;
      if (element == nullptr ||
          !sameSlot(element->getBase(), taken->getBase()) ||
          !addLinear(at, element->getIdx(), 1))
        return std::nullopt;
      return at;
    };
    const auto passes = [&](const clang::Stmt *each) {
      Linear before = index;
      if (!changedIn(each, before) || before.constant != index.constant ||
          !changedIn(each, moved))
        return false;
      return llvm::all_of(
          values, [&](auto &value) { return changedIn(each, value.second); });
    };
    // Whether `each` only sets `variable`, to a number or the last element.
    const auto sets = [&](const clang::VarDecl *variable,
                          const clang::Expr *value) {
      if (variable == nullptr || !variable->hasLocalStorage() ||
          addressed.contains(variable) || timesOf(index, variable) != 0)
        return false;
      if (const std::optional<Linear> at = elementIndex(value)) {
        if (found.local != nullptr)
          return false;
        found.local = variable;
        moved = known(*at);
        return true;
      }
      if (!keepsAway(value, slot))
        return false;
      Linear made;
      if (variable->getType()->isIntegerType() && !narrows(value) &&
          addLinear(made, value, 1))
        values.emplace_back(variable, known(std::move(made)));
      return true;
    };
    // Whether `assign` puts the last element at `slot`, and what `test` says
    // of the two where it is `holds`.
    const auto fills = [&](const clang::Stmt *assign) -> std::optional<Linear> {
      const auto *store = llvm::dyn_cast<clang::BinaryOperator>(assign);
      if (store == nullptr || store->getOpcode() != clang::BO_Assign ||
          !sameSlot(store->getLHS(), slotOrWhole(slot, store->getLHS())))
        return std::nullopt;
      if (const clang::VarDecl *local =
              variableOf(store->getRHS()->IgnoreParenCasts());
          local != nullptr && local == found.local)
        return moved;
      if (found.local != nullptr)
        return std::nullopt;
      const std::optional<Linear> at = elementIndex(store->getRHS());
      return at ? std::optional(known(*at)) : std::nullopt;
    };
    // Whether `each` says nothing of the array, or of what was read from it.
    const auto silent = [&](const clang::Stmt *each) {
      bool names = false;
      forEachStatement(each, [&](const clang::Stmt *part) {
        const auto *e = llvm::dyn_cast<clang::Expr>(part);
        names = names ||
                (e != nullptr &&
                 (sameSlot(e, taken->getBase()) ||
                  (found.local != nullptr && variableOf(e) == found.local)));
      });
      return !names;
    };
    const auto decides = [&](const clang::Expr *test, bool last,
                             const Linear &from) {
      const Linear apart = less(known(index), from);
      return orderIn(test, last, apart).past &&
             orderIn(test, !last, apart).apart;
    };
    const clang::IfStmt *left = nullptr;
    for (const clang::Stmt *next :
         llvm::make_range(std::next(llvm::find(compound->body(), statement)),
                          compound->body_end())) {
      if (left != nullptr) {
        // `if (n == 0) return x; a[0] = last;`
        const std::optional<Linear> from = fills(next);
        if (!from || !decides(left->getCond(), /*last=*/true, *from))
          return std::nullopt;
        found.test = left->getCond();
        found.last = true;
        return found;
      }
      if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(next)) {
        for (const clang::Decl *decl : declared->decls())
          if (const auto *local = llvm::dyn_cast<clang::VarDecl>(decl);
              local != nullptr && local->getInit() != nullptr &&
              !sets(local, local->getInit()))
            return std::nullopt;
        if (!passes(next))
          return std::nullopt;
        continue;
      }
      const auto *branch = llvm::dyn_cast<clang::IfStmt>(next);
      if (branch == nullptr) {
        const auto *store = llvm::dyn_cast<clang::BinaryOperator>(next);
        const bool set = store != nullptr &&
                         store->getOpcode() == clang::BO_Assign &&
                         variableOf(store->getLHS()) != nullptr;
        if ((set ? !sets(variableOf(store->getLHS()), store->getRHS())
                 : !keepsAway(next, slot)) ||
            !passes(next))
          return std::nullopt;
        continue;
      }
      if (branch->getInit() != nullptr || !silent(branch->getCond()) ||
          !passes(branch->getCond()))
        return std::nullopt;
      const auto first = [](const clang::Stmt *body) -> const clang::Stmt * {
        const auto *block = llvm::dyn_cast_or_null<clang::CompoundStmt>(body);
        if (block == nullptr)
          return body;
        return block->body_empty() ? nullptr : block->body_front();
      };
      for (const bool last : {false, true}) {
        const clang::Stmt *filled =
            last ? branch->getElse() : branch->getThen();
        const clang::Stmt *other = last ? branch->getThen() : branch->getElse();
        const clang::Stmt *store = first(filled);
        const std::optional<Linear> from =
            store == nullptr ? std::nullopt : fills(store);
        if (!from)
          continue;
        if ((other != nullptr && !silent(other)) ||
            !decides(branch->getCond(), last, *from))
          return std::nullopt;
        found.test = branch->getCond();
        found.last = last;
        return found;
      }
      if (branch->getElse() != nullptr || !silent(branch->getThen()) ||
          !ends(branch->getThen(), /*leaves=*/true))
        return std::nullopt;
      left = branch;
    }
    return std::nullopt;
  }

  /// Amendment 136: whether the program says itself what the elements of the
  /// array of `slot` hold after `by`: it assigns one what is no element of the
  /// array, gives up another in the same loop, or gives the array to a call,
  /// which may release it.
  [[nodiscard]] bool fillsItself(const clang::Expr *slot,
                                 const clang::Stmt *by) {
    const clang::Expr *base = elementOf(slot)->getBase();
    const auto isElement = [&](const clang::Expr *e) {
      const clang::ArraySubscriptExpr *other = elementOf(e->IgnoreParenCasts());
      return other != nullptr && sameSlot(other->getBase(), base);
    };
    const auto namesArray = [&](const clang::Expr *e) {
      bool named = false;
      forEachStatement(e, [&](const clang::Stmt *each) {
        const auto *part = llvm::dyn_cast<clang::Expr>(each);
        named = named || (part != nullptr && sameSlot(part, base));
      });
      return named;
    };
    // (`x = a[r]; … a[w++] = x;`)
    // The element that `by` assigns, of which others may be given up first:
    // `free(a[i].key); a[i] = a[--n];`.
    const auto *store = llvm::dyn_cast<clang::BinaryOperator>(by);
    const clang::ArraySubscriptExpr *filled =
        store != nullptr && store->getOpcode() == clang::BO_Assign
            ? elementOf(store->getLHS())
            : nullptr;
    llvm::SmallPtrSet<const clang::VarDecl *, 2> read;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
          assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
          isElement(assign->getRHS()))
        read.insert(variableOf(assign->getLHS()));
      if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(each))
        for (const clang::Decl *decl : declared->decls())
          if (const auto *local = llvm::dyn_cast<clang::VarDecl>(decl);
              local != nullptr && local->getInit() != nullptr &&
              isElement(local->getInit()))
            read.insert(local);
    });
    read.erase(nullptr);
    // The outermost loop that a statement is in.
    const auto loopOf = [&](const clang::Stmt *at) {
      const clang::Stmt *loop = nullptr;
      for (; at != nullptr; at = parents.getParent(at))
        if (llvm::isa<clang::ForStmt, clang::WhileStmt, clang::DoStmt>(at))
          loop = at;
      return loop;
    };
    const clang::Stmt *loop = loopOf(by);
    bool found = false;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      if (found || each == by ||
          (sources.isBeforeInTranslationUnit(each->getBeginLoc(),
                                             by->getEndLoc()) &&
           !within(loop, each)))
        return;
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
          assign != nullptr && assign->isAssignmentOp() &&
          isElement(assign->getLHS()) &&
          // (`for (r = w; r < n; r++) a[r] = NULL;`)
          (classify(assign->getRHS()).kind != Value::Kind::Null ||
           loopOf(assign) == nullptr || loopOf(assign) == loop))
        found =
            !isElement(assign->getRHS()) &&
            !read.contains(variableOf(assign->getRHS()->IgnoreParenCasts()));
      const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
      if (call == nullptr)
        return;
      for (unsigned i = 0; !found && i < call->getNumArgs(); ++i) {
        const clang::Expr *argument = call->getArg(i)->IgnoreParenCasts();
        if (isElement(argument)) {
          found = argument->getType()->isPointerType() &&
                  effectOf(*call, i) != Effect::Borrow &&
                  !sameSlot(elementOf(argument), elementOf(slot)) &&
                  !testedApart(argument, slot, by, call) &&
                  (filled == nullptr || !sameSlot(elementOf(argument), filled));
          continue;
        }
        // (`while (n) free(a[--n]); free(a);`)
        found = argument->getType()->isPointerType() &&
                (effectOf(*call, i) != Effect::Release || !lowersCount(slot)) &&
                namesArray(argument);
      }
    });
    return found;
  }

  /// Amendment 136: whether `by` takes out every element of the array of
  /// `slot`, in a loop that assigns none, and the function reads one later:
  /// `for (…) free(a[i]); puts(a[0]);`.
  [[nodiscard]] bool drained(const clang::Expr *slot,
                             const clang::Stmt *by) const {
    const clang::ArraySubscriptExpr *element = elementOf(slot);
    const clang::Stmt *loop = by;
    while (loop != nullptr &&
           !llvm::isa<clang::ForStmt, clang::WhileStmt, clang::DoStmt>(loop))
      loop = parents.getParent(loop);
    if (loop == nullptr || element->HasSideEffects(ast))
      return false;
    bool reads = false;
    bool assigns = false;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      const auto *other = llvm::dyn_cast<clang::ArraySubscriptExpr>(each);
      if (other == nullptr || other == element ||
          !sameSlot(other->getBase(), element->getBase()))
        return;
      const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(
          parents.getParentIgnoreParens(other));
      if (assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
          assign->getLHS()->IgnoreParens() == other)
        assigns = assigns || within(loop, other);
      else
        reads = reads || sources.isBeforeInTranslationUnit(
                             loop->getEndLoc(), other->getBeginLoc());
    });
    return reads && !assigns;
  }

  /// Amendment 136: whether the index of `slot` is made from a count that the
  /// function lowers: `a[n - 1]`, or `a[last]` after `last = n - 1`.
  [[nodiscard]] bool namesEnd(const clang::Expr *slot) const {
    llvm::SmallPtrSet<const clang::ValueDecl *, 4> ends;
    llvm::SmallVector<std::pair<const clang::ValueDecl *, const clang::Expr *>,
                      8>
        numbers;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      if (const auto *step = llvm::dyn_cast<clang::UnaryOperator>(each);
          step != nullptr && step->isDecrementOp())
        ends.insert(lastName(step->getSubExpr()));
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
          assign != nullptr && assign->isAssignmentOp() &&
          assign->getType()->isIntegerType()) {
        const clang::ValueDecl *name = lastName(assign->getLHS());
        if (assign->getOpcode() == clang::BO_SubAssign)
          ends.insert(name);
        else if (assign->getOpcode() == clang::BO_Assign && name != nullptr)
          numbers.emplace_back(name, assign->getRHS());
      }
      if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(each))
        for (const clang::Decl *decl : declared->decls())
          if (const auto *local = llvm::dyn_cast<clang::VarDecl>(decl);
              local != nullptr && local->getInit() != nullptr &&
              local->getType()->isIntegerType())
            numbers.emplace_back(local, local->getInit());
    });
    ends.erase(nullptr);
    const auto namesOne = [&](const clang::Expr *e) {
      bool named = false;
      forEachStatement(e, [&](const clang::Stmt *each) {
        const auto *part = llvm::dyn_cast<clang::Expr>(each);
        named = named || (part != nullptr && ends.contains(lastName(part)));
      });
      return named;
    };
    // (`last = n - 1; … n = last;` lowers `n` too, as `n = n - 1` does.)
    for (const auto &[to, from] : numbers)
      for (const auto &[other, back] : numbers)
        if (!ends.contains(to)) {
          bool goes = false;
          bool returns = false;
          forEachStatement(from, [&, other = other](const clang::Stmt *each) {
            const auto *part = llvm::dyn_cast<clang::Expr>(each);
            goes = goes || (part != nullptr && lastName(part) == other);
          });
          forEachStatement(back, [&, to = to](const clang::Stmt *each) {
            const auto *part = llvm::dyn_cast<clang::Expr>(each);
            returns = returns || (part != nullptr && lastName(part) == to);
          });
          if (goes && returns)
            ends.insert(to);
        }
    for (const auto &[to, from] : numbers)
      if (namesOne(from))
        ends.insert(to);
    return namesOne(elementOf(slot)->getIdx());
  }

  /// Amendment 136: whether `by` moves `slot` to another element of its array,
  /// once, or to the same one in each turn of a loop, and nothing says that
  /// `slot` is the last one: `a[n] = a[1]; n--;`.
  [[nodiscard]] bool movesFromMiddle(const clang::Expr *slot,
                                     const clang::Stmt *by) const {
    const auto *store = llvm::dyn_cast<clang::BinaryOperator>(by);
    const clang::ArraySubscriptExpr *to =
        store != nullptr && store->getOpcode() == clang::BO_Assign
            ? elementOf(store->getLHS())
            : nullptr;
    if (to == nullptr || !sameSlot(to->getBase(), elementOf(slot)->getBase()))
      return false;
    for (const clang::Stmt *at = by; at != nullptr; at = parents.getParent(at))
      if (llvm::isa<clang::ForStmt, clang::WhileStmt, clang::DoStmt>(at)) {
        llvm::SmallPtrSet<const clang::ValueDecl *, 4> changed;
        forEachStatement(at, [&](const clang::Stmt *each) {
          if (const auto *step = llvm::dyn_cast<clang::UnaryOperator>(each);
              step != nullptr && step->isIncrementDecrementOp())
            changed.insert(lastName(step->getSubExpr()));
          if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
              assign != nullptr && assign->isAssignmentOp())
            changed.insert(lastName(assign->getLHS()));
        });
        changed.erase(nullptr);
        bool walks = false;
        forEachStatement(to->getIdx(), [&](const clang::Stmt *each) {
          const auto *part = llvm::dyn_cast<clang::Expr>(each);
          walks =
              walks || (part != nullptr && changed.contains(lastName(part)));
        });
        return !walks && !namesEnd(slot);
      }
    return !namesEnd(slot);
  }

  /// Amendment 136: whether `slot`, an element that `by` takes out, is
  /// cleared by the compiler: the array holds fewer elements then, and the
  /// function neither reads that one again nor clears one itself.
  [[nodiscard]] bool clearedTaken(const clang::Expr *slot,
                                  const clang::Stmt *by) {
    const clang::ArraySubscriptExpr *element = elementOf(slot);
    if (ast.getLangOpts().CPlusPlus || element == nullptr || by == nullptr ||
        !within(by, slot->IgnoreParenImpCasts()) || !holdsFewer(slot, by) ||
        readAgain(slot, by) || fillsItself(slot, by) || drained(slot, by) ||
        movesFromMiddle(slot, by))
      return false;
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(by)) {
      const clang::VarDecl *root = placeOf(slot).place.root;
      for (unsigned i = 0; i < call->getNumArgs(); ++i) {
        const clang::Expr *argument = call->getArg(i);
        if (within(argument, slot->IgnoreParenImpCasts())) {
          if (effectOf(*call, i) == Effect::Realloc)
            return false;
          continue;
        }
        // (`remove(l, l->a[i]);` looks for it there.)
        if (argument->getType()->isPointerType() &&
            (root == nullptr || reads(argument, *root)))
          return false;
      }
    }
    return true;
  }

  /// Whether what follows `by` assigns the element `slot`, which it takes out,
  /// before anything can read it.
  [[nodiscard]] bool slotFilled(const clang::Expr *slot,
                                const clang::Stmt *by) {
    if (assignedNext(slot, by) || releasedWithArray(slot, by) ||
        regrown(slot, by) || movedThrough(slot, by) || takenNext(by))
      return true;
    if (const std::optional<Shift> shift = shiftOf(slot, by);
        shift && filledAfter(*shift))
      return true;
    if (const std::optional<Shift> hole = holeOf(slot, by);
        (hole && filledAfter(*hole)) || startsHole(slot, by) ||
        startsShift(slot, by))
      return true;
    const std::optional<Shift> last = lastOf(slot, by);
    return last && filledAfter(*last);
  }

  /// Amendment 136: `free(a[i]); a[i] = a[--n];`: the two may be one element,
  /// so the one that moves is cleared after the store.
  void clearRefill(const clang::Expr *slot, const clang::Stmt *by) {
    const auto [compound, statement] = statementOf(by);
    if (summary != nullptr || compound == nullptr || elementOf(slot) == nullptr)
      return;
    // (A loop that shifts no element assigns none.)
    if (within(by, slot->IgnoreParenImpCasts()) && startsShift(slot, by)) {
      unit.takes.push_back({.element = slot->IgnoreParenImpCasts(),
                            .how = SafeUnit::Taken::Read,
                            .after = nullptr});
      return;
    }
    for (const clang::Stmt *next :
         llvm::make_range(std::next(llvm::find(compound->body(), statement)),
                          compound->body_end())) {
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(next);
      if (assign == nullptr || assign->getOpcode() != clang::BO_Assign ||
          !sameSlot(assign->getLHS(), slotOrWhole(slot, assign->getLHS())))
        continue;
      const clang::Expr *moved = assign->getRHS()->IgnoreParenCasts();
      if (elementOf(moved) != nullptr && !slotFilled(moved, assign) &&
          clearedTaken(moved, assign))
        unit.takes.push_back({.element = moved,
                              .how = SafeUnit::Taken::Stored,
                              .after = nullptr});
      return;
    }
  }

  /// `a[i]`, of `a[i].name`, where `target` is all of it; `slot` if not.
  [[nodiscard]] static const clang::Expr *
  slotOrWhole(const clang::Expr *slot, const clang::Expr *target) {
    return llvm::isa<clang::ArraySubscriptExpr>(target->IgnoreParens())
               ? elementOf(slot)
               : slot;
  }

  void checkSlot(const clang::Expr *slot, const clang::Stmt *by, How how) {
    if (const std::optional<Removed> removed = removedAt(slot, by)) {
      if (removed->local != nullptr)
        removedTests[removed->test] = {removed->last, removed->local};
      if (emit && summary == nullptr)
        unit.takes.push_back({.element = slot->IgnoreParenImpCasts(),
                              .how = SafeUnit::Taken::Read,
                              .after = nullptr});
      return;
    }
    if (const clang::Stmt *whole = dropAround(slot, by)) {
      // (Its count went down: where the block goes too says nothing new.)
      if (!givesShare(by))
        return;
      by = whole;
    } else if (givesShare(by)) {
      by = givenAway.at(llvm::cast<clang::CallExpr>(by))->step.at;
    } else if (emit && !slotFilled(slot, by) && clearedTaken(slot, by)) {
      if (summary == nullptr)
        unit.takes.push_back({.element = slot->IgnoreParenImpCasts(),
                              .how = SafeUnit::Taken::Read,
                              .after = nullptr});
      return;
    }
    leavesSlot(slot, by);
    if (!emit)
      return;
    if (slotFilled(slot, by)) {
      clearRefill(slot, by);
      return;
    }
    const std::string name = text(slot);
    if (slot->getType()->isRecordType()) {
      const std::string type =
          slot->getType().getUnqualifiedType().getAsString();
      wantAssigned(slot, by, how, "(" + type + "){0}");
      error(slot->getExprLoc(), rule::OwnerSlot,
            "the owners in '" + name +
                "' are moved out and it still holds them",
            {},
            "assign it in the next statement: '" + name + " = (" + type +
                "){0};', or another of its elements to swap them");
      return;
    }
    // (`realloc` may fail, and the slot still owns its block.)
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(by);
        call == nullptr ||
        llvm::none_of(llvm::seq(call->getNumArgs()), [&](unsigned i) {
          return effectOf(*call, i) == Effect::Realloc;
        }))
      wantAssigned(slot, by, how, "NULL");
    error(slot->getExprLoc(), rule::OwnerSlot,
          "'" + name + "' is moved out and still holds the pointer", {},
          "assign it in the next statement: '" + name + " = NULL;'");
  }

  /// Amendment 25: whether the store or the clear of `place`, an owner in
  /// the struct of a parameter the function initializes, is its first use of
  /// it: what the struct held is the caller's to know.
  [[nodiscard]] bool initializes(const Flow &flow, const Place &place) const {
    if (!initialized.contains(place.root) || flow.owners.contains(place) ||
        place.path.empty() || place.path.front() != StepDeref ||
        llvm::any_of(llvm::drop_begin(place.path), [](std::uintptr_t step) {
          return step == StepDeref || step == StepIndex;
        }))
      return false;
    if (summary != nullptr)
      summary->initializes.insert(
          llvm::cast<clang::ParmVarDecl>(place.root)->getFunctionScopeIndex());
    return true;
  }

  /// Amendment 49: a link, a member that owns a struct of the kind it is in
  /// (`n->next`, `t->left`), of which the function does not know whether it
  /// owns a block here: the node may be on its own, or the last of its list.
  /// (What else a node owns may well be there.)
  [[nodiscard]] bool unknownLink(const Flow &flow, const Place &place) const {
    if (place.path.size() < 2 || place.path.back() == StepDeref ||
        place.path.back() == StepIndex ||
        place.path[place.path.size() - 2] != StepDeref)
      return false;
    if (!ownerLink(*fieldOf(place.path.back()), ast))
      return false;
    // (What a function of the file returns, its body says: not that it is
    // null.)
    Place node = place;
    node.path.truncate(node.path.size() - 2);
    if (const auto owner = flow.owners.find(node); owner != flow.owners.end())
      if (const auto *call =
              llvm::dyn_cast_or_null<clang::CallExpr>(owner->second.since);
          call != nullptr && definitionOf(*call) != nullptr &&
          // (`take_min(right, &min);`: of what it puts in a variable, no
          // summary says anything.)
          llvm::none_of(call->arguments(), [&](const clang::Expr *argument) {
            const auto *address =
                llvm::dyn_cast<clang::UnaryOperator>(stripCasts(argument));
            return address != nullptr &&
                   address->getOpcode() == clang::UO_AddrOf &&
                   variableOf(address->getSubExpr()) == node.root;
          }))
        return false;
    const auto known = flow.owners.find(place);
    return known == flow.owners.end() ||
           (known->second.bits == (StateHolds | StateNull) &&
            known->second.since == nullptr && known->second.took == nullptr);
  }

  /// Amendment 117: `by` is `free(n)`, where `field` is a link of `n`, a
  /// parameter that is an owner or what a call to another file returned, and
  /// the function knows nothing of it: the compiler tests that it is null.
  bool dropsLink(const Flow &flow, const Located &released, const Place &field,
                 const clang::Stmt *by) const {
    const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(by);
    const clang::VarDecl *node = released.place.root;
    if (call == nullptr || !released.place.path.empty() ||
        reassigned.contains(node) || addressed.contains(node) ||
        field.path.size() != 2 || !unknownLink(flow, field))
      return false;
    const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(node);
    const auto known = flow.owners.find(field);
    if (parameter != nullptr) {
      if (!isOwnerType(parameter->getType()) || known != flow.owners.end())
        return false;
    } else {
      const auto *made = llvm::dyn_cast_or_null<clang::CallExpr>(
          stateOf(flow, released.place).since);
      if (made == nullptr || rowOf(*made).entry != nullptr)
        return false;
    }
    const clang::FieldDecl *link = fieldOf(field.path.back());
    if (!llvm::is_contained(linksReleased(*call, ast), link))
      return false;
    if (emit && summary == nullptr)
      unit.dropped.emplace_back(call, link);
    if (summary != nullptr && parameter != nullptr)
      summary->dropsLinks[parameter->getFunctionScopeIndex()].insert(
          {field.path.begin(), field.path.end()});
    return true;
  }

  /// Amendment 49: `by` is `n->next = l->head;` for such a link: the compiler
  /// tests that it is null.
  bool startsLink(const Flow &flow, const Place &place, const clang::Expr *at,
                  const clang::Stmt *by) const {
    const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(by);
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(at->IgnoreParens());
    if (assign == nullptr || assign->getOpcode() != clang::BO_Assign ||
        member == nullptr || !member->isArrow() || !unknownLink(flow, place))
      return false;
    // (`n->next = n->next->next;` loses the one between.)
    const Value value = classify(assign->getRHS());
    if (value.place.known && place.covers(value.place.place))
      return false;
    if (emit && summary == nullptr) {
      const clang::MemberExpr *spelled = spelledAs.lookup(member);
      unit.starts.push_back(spelled != nullptr ? spelled : member);
    }
    const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(place.root);
    if (summary != nullptr && parameter != nullptr &&
        isOwnerType(parameter->getType()) && !reassigned.contains(parameter) &&
        !flow.owners.contains(place))
      summary->starts[parameter->getFunctionScopeIndex()].insert(
          {place.path.begin(), place.path.end()});
    return true;
  }

  /// Amendment 49: the links that `call` starts in the block it takes as
  /// argument `i`, where one is known here to own a block still.
  void checkStarted(const Flow &flow, const clang::CallExpr &call, unsigned i,
                    const Value &value) {
    const OwnerSummary &callee = summaryOf(call);
    if (!callee.settled || value.kind != Value::Kind::Load ||
        !value.place.owner || !value.place.named)
      return;
    const auto check = [&](const auto &links, llvm::StringRef what) {
      const auto found = links.find(i);
      if (found == links.end())
        return;
      for (const std::vector<std::uintptr_t> &path : found->second) {
        Place place = value.place.place;
        place.path.append(path.begin(), path.end());
        if (!unknownLink(flow, place) && flow.owners.contains(place))
          dropCheck(flow, place, call.getArg(i),
                    cat(what, " by '", calleeName(call), "'"));
      }
    };
    check(callee.starts, "is assigned over");
    check(callee.dropsLinks, "is in the block that is released");
  }

  /// Visits the statements that `body` runs whatever path it takes. (`if
  /// (!q->tail) q->head = n;` is no start.)
  static void
  forEachAlways(const clang::Stmt *body,
                llvm::function_ref<void(const clang::Stmt *)> visit) {
    if (body == nullptr)
      return;
    visit(body);
    if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(body)) {
      forEachAlways(branch->getCond(), visit);
      return;
    }
    if (llvm::isa<clang::SwitchStmt, clang::WhileStmt,
                  clang::AbstractConditionalOperator>(body))
      return;
    for (const clang::Stmt *child : body->children())
      forEachAlways(child, visit);
  }

  using FieldSet = llvm::SmallPtrSet<const clang::FieldDecl *, 8>;
  /// Amendment 25: the members of the struct a parameter points to that `body`
  /// sets: cleared or assigned as one, each assigned, or started by a call
  /// that is given its address or the parameter (amendment 96).
  void findSet(const clang::Stmt *body,
               llvm::DenseMap<const clang::ParmVarDecl *, FieldSet> &set,
               unsigned depth = 0) const {
    const auto parameterOfPointer =
        [&](const clang::Expr *pointer) -> const clang::ParmVarDecl * {
      const auto *reference =
          llvm::dyn_cast<clang::DeclRefExpr>(pointer->IgnoreParenCasts());
      const auto *parameter =
          reference == nullptr
              ? nullptr
              : llvm::dyn_cast<clang::ParmVarDecl>(reference->getDecl());
      return parameter != nullptr && parameter->getType()->isPointerType() &&
                     parameter->getType()->getPointeeType()->isRecordType() &&
                     !isOwnerType(parameter->getType())
                 ? parameter
                 : nullptr;
    };
    const auto whole = [&](const clang::ParmVarDecl &parameter) {
      const clang::RecordDecl *record =
          parameter.getType()->getPointeeType()->getAsRecordDecl();
      for (const clang::FieldDecl *field : record->fields())
        set[&parameter].insert(field);
    };
    // The member of a parameter's struct that `target` is, or is a part of.
    // (`s->at.x = 0;` and `s->slots[i] = 0;` set a part of one.)
    const auto part = [&](const clang::Expr *target) {
      target = target->IgnoreParens();
      while (true) {
        if (const auto *subscript =
                llvm::dyn_cast<clang::ArraySubscriptExpr>(target)) {
          target = subscript->getBase()->IgnoreParenImpCasts();
          continue;
        }
        const auto *member = llvm::dyn_cast<clang::MemberExpr>(target);
        if (member == nullptr)
          return;
        if (member->isArrow()) {
          const auto *field =
              llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
          if (const clang::ParmVarDecl *parameter =
                  parameterOfPointer(member->getBase());
              parameter != nullptr && field != nullptr)
            set[parameter].insert(field);
          return;
        }
        target = member->getBase()->IgnoreParenImpCasts();
      }
    };
    const auto called = [&](const clang::CallExpr &call) {
      if (isFill(call) && call.getNumArgs() > 0) {
        const clang::Expr *given = call.getArg(0)->IgnoreParenCasts();
        if (const clang::ParmVarDecl *parameter = parameterOfPointer(given))
          whole(*parameter);
        // `memset(s->name, 0, sizeof s->name)`: an array member.
        else if (llvm::isa<clang::MemberExpr>(given))
          part(given);
        return;
      }
      const clang::FunctionDecl *callee = call.getDirectCallee();
      const clang::FunctionDecl *definition = definitionOf(callee);
      for (unsigned i = 0; callee != nullptr && i < call.getNumArgs() &&
                           i < callee->getNumParams();
           ++i) {
        const clang::Expr *given = call.getArg(i)->IgnoreParenCasts();
        const clang::QualType type = callee->getParamDecl(i)->getType();
        if (!type->isPointerType() || type->getPointeeType().isConstQualified())
          continue;
        // (`array_init(&t->names);`)
        if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(given);
            address != nullptr && address->getOpcode() == clang::UO_AddrOf)
          part(address->getSubExpr());
        // (`reset(vm);`)
        const clang::ParmVarDecl *parameter = parameterOfPointer(given);
        if (parameter == nullptr || definition == nullptr || depth > 2 ||
            i >= definition->getNumParams())
          continue;
        llvm::DenseMap<const clang::ParmVarDecl *, FieldSet> inside;
        findSet(definition->getBody(), inside, depth + 1);
        for (const clang::FieldDecl *field :
             inside.lookup(definition->getParamDecl(i)))
          set[parameter].insert(field);
      }
    };
    forEachAlways(body, [&](const clang::Stmt *statement) {
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(statement)) {
        called(*call);
        return;
      }
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(statement);
      if (assign == nullptr || assign->getOpcode() != clang::BO_Assign)
        return;
      const clang::Expr *target = assign->getLHS()->IgnoreParens();
      if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(target);
          unary != nullptr && unary->getOpcode() == clang::UO_Deref)
        if (const clang::ParmVarDecl *parameter =
                parameterOfPointer(unary->getSubExpr()))
          whole(*parameter);
      part(target);
    });
  }

  /// Amendment 25: finds the parameters whose whole struct the function
  /// sets. (An array that holds no owner may stay as it is.)
  void findInitialized(const clang::Stmt *body) {
    llvm::DenseMap<const clang::ParmVarDecl *, FieldSet> set;
    findSet(body, set);
    for (const auto &[parameter, fields] : set)
      if (!reassigned.contains(parameter) && !addressed.contains(parameter) &&
          llvm::all_of(parameter->getType()
                           ->getPointeeType()
                           ->getAsRecordDecl()
                           ->fields(),
                       [&, &fields = fields](const clang::FieldDecl *field) {
                         return field->isUnnamedBitField() ||
                                (field->getType()->isConstantArrayType() &&
                                 !holdsOwners(field->getType())) ||
                                fields.contains(field);
                       }))
        initialized.insert(parameter);
    findAssigned(body);
  }

  /// Calls `visit` with each value that the pointer `local` is given. False if
  /// it is given one in another way: it steps, or its address is taken.
  bool givenEach(const clang::VarDecl &local,
                 llvm::function_ref<bool(const clang::Expr &)> visit) const {
    bool any = false;
    bool all = true;
    const auto given = [&](const clang::Expr *value) {
      any = true;
      all = all && visit(*value);
    };
    if (local.getInit() != nullptr)
      given(local.getInit());
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
          assign != nullptr && assign->isAssignmentOp() &&
          variableOf(assign->getLHS()) == &local) {
        all = all && assign->getOpcode() == clang::BO_Assign;
        if (all)
          given(assign->getRHS());
      } else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(each);
                 unary != nullptr &&
                 variableOf(unary->getSubExpr()) == &local &&
                 (unary->isIncrementDecrementOp() ||
                  unary->getOpcode() == clang::UO_AddrOf)) {
        all = false;
      }
    });
    return any && all;
  }

  /// Whether `lvalue` is `*bucket`, where the local `bucket` is given nothing
  /// but the addresses of owners.
  [[nodiscard]] bool throughSlot(const clang::Expr &lvalue) const {
    const auto *star =
        llvm::dyn_cast<clang::UnaryOperator>(lvalue.IgnoreParens());
    const clang::VarDecl *local =
        star == nullptr || star->getOpcode() != clang::UO_Deref
            ? nullptr
            : variableOf(star->getSubExpr()->IgnoreParenImpCasts());
    return local != nullptr && local->hasLocalStorage() &&
           !llvm::isa<clang::ParmVarDecl>(local) &&
           givenEach(*local, [&](const clang::Expr &value) {
             const auto *address = llvm::dyn_cast<clang::UnaryOperator>(
                 value.IgnoreParenImpCasts());
             return address != nullptr &&
                    address->getOpcode() == clang::UO_AddrOf &&
                    isOwnerType(address->getSubExpr()->getType());
           });
  }

  /// Amendment 143: the parameter that `pointer` points into what it points
  /// to, or below that through owners, by what the locals on the way are given
  /// (`t = &d->tables[g]; bucket = &t->buckets[i];`); null if that is not so
  /// of each of them.
  [[nodiscard]] const clang::ParmVarDecl *
  insideParameter(const clang::Expr &pointer, unsigned depth = 0) const {
    const clang::Expr *e = pointer.IgnoreParenImpCasts();
    if (depth > 8)
      return nullptr;
    if (const clang::VarDecl *variable = variableOf(e);
        variable != nullptr && variable->getType()->isPointerType()) {
      if (const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(variable))
        return isOwnerType(parameter->getType()) ||
                       reassigned.contains(parameter) ||
                       addressed.contains(parameter)
                   ? nullptr
                   : parameter;
      if (!variable->hasLocalStorage())
        return nullptr;
      const clang::ParmVarDecl *into = nullptr;
      return givenEach(*variable,
                       [&](const clang::Expr &value) {
                         const clang::ParmVarDecl *found =
                             insideParameter(value, depth + 1);
                         const bool same = into == nullptr || into == found;
                         into = found;
                         return found != nullptr && same;
                       })
                 ? into
                 : nullptr;
    }
    // The lvalue that it is the address of, or an owner that it was read from.
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(e);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf)
      e = address->getSubExpr()->IgnoreParens();
    else if (!e->getType()->isArrayType() && !isOwnerType(e->getType()))
      return nullptr;
    while (true) {
      e = e->IgnoreParens();
      const clang::Expr *base = nullptr;
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
        base = member->getBase();
        if (!member->isArrow()) {
          e = base;
          continue;
        }
      } else if (const auto *subscript =
                     llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
        base = subscript->getBase();
      } else if (const auto *star = llvm::dyn_cast<clang::UnaryOperator>(e);
                 star != nullptr && star->getOpcode() == clang::UO_Deref) {
        base = star->getSubExpr();
      }
      return base == nullptr ? nullptr : insideParameter(*base, depth + 1);
    }
  }

  /// Amendment 37: the parameters `T *WEAVEC_OWNED *out` whose owner the
  /// function sets and never looks at first (a test of `out` itself is none).
  /// Those whose pointer it keeps no copy of are `followed`.
  void findAssigned(const clang::Stmt *body) {
    llvm::SmallPtrSet<const clang::ParmVarDecl *, 4> copied;
    llvm::SmallPtrSet<const clang::ParmVarDecl *, 4> seen;
    // (`void reset(T *WEAVEC_OWNED *p) { *p = NULL; }` only loses a block.)
    llvm::SmallPtrSet<const clang::ParmVarDecl *, 4> given;
    forEachStatement(body, [&](const clang::Stmt *statement) {
      const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(statement);
      const auto *parameter =
          reference == nullptr
              ? nullptr
              : llvm::dyn_cast<clang::ParmVarDecl>(reference->getDecl());
      if (parameter == nullptr || !parameter->getType()->isPointerType() ||
          (isOwnerType(parameter->getType()) &&
           !parameter->getType()->getPointeeType()->isRecordType()))
        return;
      const clang::Stmt *use = parents.getParentIgnoreParenCasts(reference);
      const auto *unary = llvm::dyn_cast_or_null<clang::UnaryOperator>(use);
      const auto *binary = llvm::dyn_cast_or_null<clang::BinaryOperator>(use);
      const auto *branch = llvm::dyn_cast_or_null<clang::IfStmt>(use);
      if ((unary != nullptr && unary->getOpcode() == clang::UO_LNot) ||
          (binary != nullptr &&
           (binary->isLogicalOp() || binary->isEqualityOp())) ||
          (branch != nullptr && branch->getInit() == nullptr))
        return;
      const bool read =
          unary != nullptr && unary->getOpcode() == clang::UO_Deref;
      const auto *into = binary != nullptr &&
                                 binary->getOpcode() == clang::BO_Assign &&
                                 binary->getLHS()->IgnoreParens() != reference
                             ? binary->getLHS()
                             : nullptr;
      const auto *member = llvm::dyn_cast_or_null<clang::MemberExpr>(use);
      const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(use);
      if (!read && (member == nullptr || !member->isArrow()) &&
          (call == nullptr ||
           call->getCallee()->IgnoreParenImpCasts() == reference) &&
          // (An owner that a member is given has moved.)
          (!isOwnerType(parameter->getType()) || into == nullptr ||
           variableOf(into) != nullptr ||
           (!isOwnerType(into->getType()) && !throughSlot(*into))))
        copied.insert(parameter);
      if (!isOwnerType(parameter->getType()->getPointeeType()))
        return;
      const bool first = seen.insert(parameter).second;
      // (One that it hands on to a function that sets it is set too.)
      if (call != nullptr && !copied.contains(parameter)) {
        for (unsigned i = 0; i < call->getNumArgs(); ++i)
          if (call->getArg(i)->IgnoreParenCasts() == reference &&
              summaryOf(*call).initializes.contains(i)) {
            given.insert(parameter);
            if (first)
              initialized.insert(parameter);
          }
        return;
      }
      if (!read)
        return;
      const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(
          parents.getParentIgnoreParens(unary));
      if (assign == nullptr || assign->getOpcode() != clang::BO_Assign ||
          assign->getLHS()->IgnoreParens() != unary)
        return;
      if (first)
        initialized.insert(parameter);
      if (classify(assign->getRHS()).kind != Value::Kind::Null)
        given.insert(parameter);
    });
    for (const clang::ParmVarDecl *parameter : function.parameters()) {
      const bool same =
          !reassigned.contains(parameter) && !addressed.contains(parameter);
      if (same && !copied.contains(parameter))
        followed.insert(parameter);
      if (parameter->getType()->isPointerType() &&
          isOwnerType(parameter->getType()->getPointeeType()) &&
          (!same || !given.contains(parameter)))
        initialized.erase(parameter);
    }
  }

  /// Whether the program ends in `statement`, or (with `leaves`) the
  /// function or the loop round it goes no further.
  [[nodiscard]] static bool ends(const clang::Stmt *statement, bool leaves,
                                 unsigned depth = 0) {
    if (statement == nullptr || depth > 8)
      return false;
    if (leaves && llvm::isa<clang::ReturnStmt, clang::GotoStmt,
                            clang::BreakStmt, clang::ContinueStmt>(statement))
      return true;
    if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(statement)) {
      for (const clang::Stmt *each : block->body()) {
        if (ends(each, leaves, depth + 1))
          return true;
        // (What may leave another way before it.)
        bool plain = true;
        forEachStatement(each, [&](const clang::Stmt *inner) {
          plain =
              plain && !llvm::isa<clang::ReturnStmt, clang::GotoStmt,
                                  clang::BreakStmt, clang::ContinueStmt,
                                  clang::LabelStmt, clang::SwitchCase>(inner);
        });
        if (!plain)
          return false;
      }
      return false;
    }
    if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(statement))
      return ends(branch->getThen(), leaves, depth + 1) &&
             ends(branch->getElse(), leaves, depth + 1);
    const auto *expression = llvm::dyn_cast<clang::Expr>(statement);
    const auto *call =
        expression == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::CallExpr>(expression->IgnoreParenCasts());
    const clang::FunctionDecl *callee =
        call == nullptr ? nullptr : call->getDirectCallee();
    if (callee == nullptr)
      return false;
    if (callee->isNoReturn())
      return true;
    const clang::FunctionDecl *definition = nullptr;
    return callee->isDefined(definition) && !callee->isWeak() &&
           ends(definition->getBody(), /*leaves=*/false, depth + 1);
  }

  /// The `if (!target) …` that is the statement after `by`, and what of its
  /// condition reads `target`.
  struct NullTest {
    const clang::IfStmt *branch = nullptr;
    const clang::Expr *read = nullptr;
  };
  [[nodiscard]] NullTest testedNext(const clang::Expr *target,
                                    const clang::Stmt *by) const {
    const auto *block =
        llvm::dyn_cast_or_null<clang::CompoundStmt>(parents.getParent(by));
    if (block == nullptr)
      return {};
    const auto *const next = std::next(llvm::find(block->body(), by));
    const auto *branch = next == block->body_end()
                             ? nullptr
                             : llvm::dyn_cast<clang::IfStmt>(*next);
    if (branch == nullptr || branch->getInit() != nullptr ||
        branch->getConditionVariable() != nullptr)
      return {};
    const clang::Expr *condition = branch->getCond()->IgnoreParenImpCasts();
    const clang::Expr *read = nullptr;
    if (const auto *negated = llvm::dyn_cast<clang::UnaryOperator>(condition);
        negated != nullptr && negated->getOpcode() == clang::UO_LNot) {
      read = negated->getSubExpr();
    } else if (const auto *compared =
                   llvm::dyn_cast<clang::BinaryOperator>(condition);
               compared != nullptr && compared->getOpcode() == clang::BO_EQ) {
      if (classify(compared->getRHS()).kind == Value::Kind::Null)
        read = compared->getLHS();
      else if (classify(compared->getLHS()).kind == Value::Kind::Null)
        read = compared->getRHS();
    }
    if (read == nullptr)
      return {};
    read = read->IgnoreParenImpCasts();
    return text(read) == text(target->IgnoreParenImpCasts())
               ? NullTest{.branch = branch, .read = read}
               : NullTest{};
  }

  /// `T *` as it is declared, with the owners below its first level; empty if
  /// it says anything else, or has no simple spelling.
  [[nodiscard]] std::string spelledPointer(clang::QualType type,
                                           bool first = true) const {
    if (!type->isPointerType())
      return type.getAsString(ast.getPrintingPolicy()) + " ";
    if (type->isFunctionPointerType() || type->getPointeeType()->isArrayType())
      return "";
    const std::string inner = spelledPointer(type->getPointeeType(), false);
    if (inner.empty())
      return "";
    bool owned = false;
    for (const auto &annotation : annotationsOf(type, ast)) {
      if (!first && annotation.name != OwnedAnnotation)
        return "";
      owned = owned || annotation.name == OwnedAnnotation;
    }
    return inner + "*" + (!first && owned ? "WEAVEC_OWNED " : "") +
           (type.isConstQualified() && !first ? "const " : "");
  }

  /// Amendment 36: `x = realloc(x, n); if (!x) return -1;`: the result in a
  /// local of its own, which is tested, and then stored.
  [[nodiscard]] std::optional<Want> grownWant(const clang::Expr *target,
                                              const clang::Stmt *by) const {
    const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(by);
    const NullTest test = testedNext(target, by);
    if (assign == nullptr || test.branch == nullptr ||
        test.branch->getElse() != nullptr ||
        !ends(test.branch->getThen(), /*leaves=*/true))
      return std::nullopt;
    const std::string name = text(target->IgnoreParenImpCasts());
    bool named = false;
    forEachStatement(test.branch->getThen(), [&](const clang::Stmt *each) {
      const auto *read = llvm::dyn_cast<clang::Expr>(each);
      named = named || (read != nullptr && text(read) == name);
    });
    const std::string type = spelledPointer(target->getType());
    const clang::Stmt *then = test.branch->getThen();
    if (named || type.empty() || assign->getBeginLoc().isMacroID() ||
        assign->getOperatorLoc().isMacroID() ||
        test.branch->getBeginLoc().isMacroID() ||
        test.read->getBeginLoc().isMacroID() ||
        test.read->getEndLoc().isMacroID() || then->getEndLoc().isMacroID())
      return std::nullopt;
    clang::SourceLocation end = then->getEndLoc();
    if (!llvm::isa<clang::CompoundStmt>(then)) {
      const std::optional<clang::Token> semicolon =
          clang::Lexer::findNextToken(end, sources, ast.getLangOpts());
      if (!semicolon || semicolon->isNot(clang::tok::semi))
        return std::nullopt;
      end = semicolon->getLocation();
    }
    const std::string grown = unusedName("grown");
    const auto source = [&](clang::SourceLocation from,
                            clang::SourceLocation to) {
      return clang::Lexer::getSourceText(
                 clang::CharSourceRange::getCharRange(from, to), sources,
                 ast.getLangOpts())
          .str();
    };
    const auto after = [&](clang::SourceLocation at) {
      return clang::Lexer::getLocForEndOfToken(at, 0, sources,
                                               ast.getLangOpts());
    };
    const clang::SourceLocation begin = assign->getBeginLoc();
    const clang::SourceLocation last = after(end);
    const std::string middle =
        source(assign->getOperatorLoc(), test.read->getBeginLoc());
    const std::string rest = source(after(test.read->getEndLoc()), last);
    if (last.isInvalid() || middle.empty() || rest.empty())
      return std::nullopt;
    const unsigned column = sources.getSpellingColumnNumber(begin);
    Want wanted;
    wanted.kind = Want::Kind::Write;
    wanted.level = "likely";
    wanted.aspect = "slot";
    wanted.fact = cat("grown ", name);
    wanted.removal = clang::CharSourceRange::getCharRange(begin, last);
    wanted.insertions.emplace_back(
        begin, cat(type, grown, " ", middle, grown, rest, "\n",
                   std::string(column > 0 ? column - 1 : 0, ' '), name, " = ",
                   grown, ";"));
    wanted.description =
        cat("put the result in a local, 'grown', test that, and then write '",
            name, " = ", grown, ";'");
    return wanted;
  }

  /// Whether the function changes `variable`, as it does a count of what an
  /// owner leads to. (A flag that it only reads says nothing of the owner.)
  [[nodiscard]] bool changesHere(const clang::VarDecl &variable) const {
    bool found = false;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
      const auto *step = llvm::dyn_cast<clang::UnaryOperator>(each);
      found = found ||
              (assign != nullptr && assign->isAssignmentOp() &&
               variableOf(assign->getLHS()->IgnoreParens()) == &variable) ||
              (step != nullptr && step->isIncrementDecrementOp() &&
               variableOf(step->getSubExpr()->IgnoreParens()) == &variable);
    });
    return found;
  }

  /// RFC 0061 amendment 2: `if (q->tail) q->tail->next = n; else q->head =
  /// n;`: another member of the struct, a reference or a count, says that
  /// the owner is null. The likely fix tests the owner.
  [[nodiscard]] std::optional<Want> emptyWant(const clang::Expr *slot,
                                              const clang::Stmt *by) const {
    const clang::Expr *place = slot->IgnoreParenImpCasts();
    const auto beside = [&](const clang::Expr *other) {
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(place)) {
        const auto *sibling = llvm::dyn_cast<clang::MemberExpr>(other);
        return sibling != nullptr && member->isArrow() == sibling->isArrow() &&
               sameSlot(member->getBase(), sibling->getBase()) &&
               sibling->getMemberDecl() != member->getMemberDecl();
      }
      const auto *variable = llvm::dyn_cast<clang::DeclRefExpr>(place);
      const auto *sibling = llvm::dyn_cast<clang::DeclRefExpr>(other);
      return variable != nullptr && sibling != nullptr &&
             variable->getDecl() != sibling->getDecl() &&
             llvm::isa<clang::VarDecl>(sibling->getDecl());
    };
    const clang::Stmt *child = by;
    for (const clang::Stmt *parent = parents.getParent(child);
         parent != nullptr &&
         !llvm::isa<clang::ForStmt, clang::WhileStmt, clang::DoStmt>(parent);
         child = parent, parent = parents.getParent(child)) {
      const auto *branch = llvm::dyn_cast<clang::IfStmt>(parent);
      if (branch == nullptr || child == branch->getCond())
        continue;
      // `empty`: the condition says so where it holds.
      bool empty = child == branch->getThen();
      const clang::Expr *tested = branch->getCond()->IgnoreParenImpCasts();
      const clang::Expr *replaced = tested;
      std::string test;
      if (const auto *negated = llvm::dyn_cast<clang::UnaryOperator>(tested);
          negated != nullptr && negated->getOpcode() == clang::UO_LNot) {
        tested = negated->getSubExpr()->IgnoreParenImpCasts();
      } else if (const auto *compared =
                     llvm::dyn_cast<clang::BinaryOperator>(tested);
                 compared != nullptr && compared->isComparisonOp()) {
        const clang::Expr *zero = compared->getRHS();
        clang::Expr::EvalResult value;
        if (zero->isNullPointerConstant(
                ast, clang::Expr::NPC_ValueDependentIsNotNull) ==
                clang::Expr::NPCK_NotNull &&
            !(zero->EvaluateAsInt(value, ast) && value.Val.getInt() == 0))
          return std::nullopt;
        if (compared->getOpcode() == clang::BO_NE ||
            compared->getOpcode() == clang::BO_GT)
          empty = !empty;
        else if (compared->getOpcode() != clang::BO_EQ)
          return std::nullopt;
        tested = compared->getLHS()->IgnoreParenImpCasts();
      } else {
        empty = !empty;
      }
      // (Here the owner is null where the test says that the other is.)
      if (!empty || !beside(tested) || isOwnerType(tested->getType()))
        return std::nullopt;
      const std::string name = text(slot);
      if (tested->getType()->isPointerType() &&
          clang::ASTContext::hasSameUnqualifiedType(
              tested->getType()->getPointeeType(),
              place->getType()->getPointeeType())) {
        replaced = tested;
        test = name;
      } else if (tested->getType()->isIntegerType() &&
                 (variableOf(tested) == nullptr ||
                  changesHere(*variableOf(tested)))) {
        test = cat(name, child == branch->getThen() ? " == NULL" : " != NULL");
      } else {
        return std::nullopt;
      }
      Want wanted;
      wanted.kind = Want::Kind::Write;
      wanted.level = "likely";
      wanted.aspect = "test";
      wanted.fact = test;
      wanted.removal =
          clang::CharSourceRange::getTokenRange(replaced->getSourceRange());
      wanted.insertions.emplace_back(replaced->getBeginLoc(), test);
      wanted.description =
          cat("test the owner: write '", test, "' for '", text(replaced), "'");
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(tested))
        wanted.because = {member->getMemberDecl()};
      else
        wanted.because = {llvm::cast<clang::DeclRefExpr>(tested)->getDecl()};
      return wanted;
    }
    return std::nullopt;
  }

  /// Amendment 108: what a condition says of the one place that a loop changes
  /// when it has run once: that it is zero (`!tail`, `i == 0`), or that it is
  /// not (`first`).
  struct FirstTest {
    const clang::Expr *place = nullptr;
    bool zero = false;
  };
  void firstTests(const clang::Expr *condition, bool truth,
                  llvm::SmallVectorImpl<FirstTest> &out) const {
    const clang::Expr *e = condition->IgnoreParenImpCasts();
    if (const auto *negated = llvm::dyn_cast<clang::UnaryOperator>(e);
        negated != nullptr && negated->getOpcode() == clang::UO_LNot) {
      firstTests(negated->getSubExpr(), !truth, out);
      return;
    }
    if (const auto *both = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      if (both->getOpcode() == (truth ? clang::BO_LAnd : clang::BO_LOr)) {
        firstTests(both->getLHS(), truth, out);
        firstTests(both->getRHS(), truth, out);
        return;
      }
      if (!both->isEqualityOp() || !isZero(both->getRHS()))
        return;
      e = both->getLHS()->IgnoreParenImpCasts();
      truth = truth == (both->getOpcode() == clang::BO_NE);
    }
    if (llvm::isa<clang::DeclRefExpr, clang::MemberExpr>(e))
      out.push_back({.place = e, .zero = !truth});
  }
  [[nodiscard]] bool isZero(const clang::Expr *e) const {
    clang::Expr::EvalResult value;
    return e->isNullPointerConstant(ast,
                                    clang::Expr::NPC_ValueDependentIsNotNull) !=
               clang::Expr::NPCK_NotNull ||
           (e->getType()->isIntegralOrEnumerationType() &&
            e->EvaluateAsInt(value, ast) && value.Val.getInt() == 0);
  }

  /// Amendment 108: whether `loop` leaves the place of `test` otherwise than
  /// it says, whenever it has run the assignment `by`: every change of it in
  /// the loop does, and one is made after `by` on every path to the next turn.
  [[nodiscard]] bool changedOnce(const clang::Stmt &loop,
                                 const clang::BinaryOperator &by,
                                 const FirstTest &test) const {
    const std::string name = text(test.place);
    const clang::Stmt *step = nullptr;
    const clang::Stmt *body = nullptr;
    if (const auto *counted = llvm::dyn_cast<clang::ForStmt>(&loop)) {
      step = counted->getInc();
      body = counted->getBody();
    } else {
      body = llvm::cast<clang::WhileStmt>(loop).getBody();
    }
    const clang::Expr *root = test.place;
    while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(root))
      root = member->getBase()->IgnoreParenImpCasts();
    const clang::VarDecl *variable = variableOf(root);
    if (variable == nullptr || !variable->hasLocalStorage() ||
        (root == test.place && addressed.contains(variable)))
      return false;
    const clang::VarDecl *given =
        variableOf(by.getRHS()->IgnoreParenImpCasts());
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(test.place);
    bool only = true;
    bool left = false;
    bool after = false;
    bool stepped = false;
    // (`i++` and `i = -1` together may be zero again, and a small counter
    // soon is.)
    bool steps = false;
    bool sets = false;
    const bool wide = ast.getTypeSize(test.place->getType()) >= 32;
    const auto leaves = [&](const clang::Stmt *each) -> std::optional<bool> {
      if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(each);
          unary != nullptr && unary->isIncrementDecrementOp() &&
          text(unary->getSubExpr()->IgnoreParens()) == name) {
        steps = true;
        return test.zero && wide && unary->isIncrementOp();
      }
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
      if (assign == nullptr || !assign->isAssignmentOp())
        return std::nullopt;
      if (text(assign->getLHS()->IgnoreParens()) != name) {
        // (The same member by another name.)
        const auto *other =
            llvm::dyn_cast<clang::MemberExpr>(assign->getLHS()->IgnoreParens());
        if (member != nullptr && other != nullptr &&
            other->getMemberDecl() == member->getMemberDecl())
          return false;
        return std::nullopt;
      }
      const clang::Expr *value = assign->getRHS();
      if (assign->getOpcode() != clang::BO_Assign) {
        steps = true;
        return test.zero && wide &&
               assign->getOpcode() == clang::BO_AddAssign &&
               llvm::isa<clang::IntegerLiteral>(value->IgnoreParenImpCasts()) &&
               !isZero(value);
      }
      sets = true;
      if (!test.zero || isZero(value))
        return test.zero != isZero(value);
      // (`tail = n;`, where `by` is `head = n;`; `tail = head;`.)
      if (value->getType()->isPointerType())
        return (given != nullptr &&
                variableOf(value->IgnoreParenImpCasts()) == given) ||
               text(value->IgnoreParenImpCasts()) ==
                   text(by.getLHS()->IgnoreParens());
      return value->isEvaluatable(ast);
    };
    const auto look = [&](const clang::Stmt *in, bool always) {
      forEachStatement(in, [&](const clang::Stmt *each) {
        if (const std::optional<bool> good = leaves(each)) {
          only = only && *good;
          after = after || (always && (each == in || &by == in));
        }
      });
    };
    look(step, true);
    stepped = after;
    look(body, false);
    look(&by, true);
    // What follows `by` in the statements it is in.
    const clang::Stmt *inside = &by;
    for (const clang::Stmt *above = parents.getParent(inside);
         above != nullptr && above != &loop;
         inside = above, above = parents.getParent(above))
      if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(above)) {
        bool past = false;
        for (const clang::Stmt *each : block->body()) {
          if (past)
            look(each, true);
          past = past || each == inside;
        }
      }
    forEachStatement(body, [&](const clang::Stmt *each) {
      left = left || llvm::isa<clang::ContinueStmt, clang::GotoStmt,
                               clang::IndirectGotoStmt>(each);
      // (A callee that is given the struct may change it.)
      const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
      if (call == nullptr || root == test.place)
        return;
      for (const clang::Expr *argument : call->arguments()) {
        const clang::Expr *bare = argument->IgnoreParenCasts();
        if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(bare);
            address != nullptr && address->getOpcode() == clang::UO_AddrOf)
          bare = address->getSubExpr();
        const clang::QualType given = argument->getType();
        only = only && variableOf(bare) != variable &&
               (member == nullptr || !given->isPointerType() ||
                given->getPointeeType()->getAsRecordDecl() == nullptr ||
                given->getPointeeType()->getAsRecordDecl() !=
                    llvm::cast<clang::FieldDecl>(member->getMemberDecl())
                        ->getParent());
      }
    });
    return only && after && (stepped || !left) && !(steps && sets);
  }

  /// Amendment 108: `for (…) { if (!tail) head = n; else tail->next = n; tail =
  /// n; }`: whether `by` assigns `place` only the first time round its loop,
  /// before which it owned nothing.
  [[nodiscard]] bool firstTime(const Place &place, const clang::Stmt *by) {
    const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(by);
    if (!emit || summary != nullptr || solved == nullptr || assign == nullptr ||
        assign->getOpcode() != clang::BO_Assign)
      return false;
    llvm::SmallVector<FirstTest, 4> tests;
    const clang::Stmt *loop = nullptr;
    const clang::Stmt *inside = by;
    for (const clang::Stmt *above = parents.getParent(inside);
         above != nullptr && loop == nullptr;
         inside = above, above = parents.getParent(above)) {
      if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(above)) {
        if (inside == branch->getCond())
          return false;
        firstTests(branch->getCond(), inside == branch->getThen(), tests);
      } else if (llvm::isa<clang::ForStmt, clang::WhileStmt>(above)) {
        loop = above;
      } else if (!llvm::isa<clang::CompoundStmt>(above)) {
        return false;
      }
    }
    if (loop == nullptr || llvm::none_of(tests, [&](const FirstTest &test) {
          return changedOnce(*loop, *assign, test);
        }))
      return false;
    // Nothing else in the loop gives it a block.
    const std::string name = text(assign->getLHS()->IgnoreParens());
    bool only = true;
    forEachStatement(loop, [&](const clang::Stmt *each) {
      const auto *other = llvm::dyn_cast<clang::BinaryOperator>(each);
      only = only && (other == nullptr || other == assign ||
                      other->getOpcode() != clang::BO_Assign ||
                      text(other->getLHS()->IgnoreParens()) != name);
    });
    if (!only)
      return false;
    for (const clang::CFGBlock *back : *graph) {
      if (back->getLoopTarget() != loop || back->succ_size() != 1)
        continue;
      const clang::CFGBlock *header = back->succ_begin()->getReachableBlock();
      if (header == nullptr)
        return false;
      const llvm::SaveAndRestore<bool> quiet(emit, false);
      const llvm::SaveAndRestore restoredHere(here, here);
      const llvm::SaveAndRestore restoredReturns(beforeReturn, beforeReturn);
      // (A link of which nothing is known there is compared with null as the
      // program runs: amendment 49.)
      bool unknown = false;
      if (!llvm::all_of(edgesInto(*header), [&](const Edge &edge) {
            if (edge.from == back || (stateOf(edge.flow, place).bits &
                                      (StateHolds | StatePending)) == 0)
              return true;
            unknown = unknownLink(edge.flow, place);
            return unknown;
          }))
        return false;
      if (unknown)
        unit.starts.push_back(
            llvm::cast<clang::MemberExpr>(assign->getLHS()->IgnoreParens()));
      return true;
    }
    return false;
  }

  void dropCheck(const Flow &flow, const Place &place, const clang::Expr *at,
                 const std::string &event, const clang::Stmt *by = nullptr) {
    if (explained.contains(place.root) || initializes(flow, place) ||
        startsLink(flow, place, at, by))
      return;
    const OwnerState state = stateOf(flow, place);
    if (!state.mayLeak() ||
        ((state.bits & StatePending) == 0 && firstTime(place, by)))
      return;
    // Amendment 36: `x = realloc(x, n); if (!x) abort();`: nothing goes on
    // without the block.
    std::optional<Want> wanted;
    if (const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(by);
        assign != nullptr && state.bits == StatePending &&
        state.cause == assign->getRHS()->IgnoreParenCasts()) {
      if (ends(testedNext(at, by).branch == nullptr
                   ? nullptr
                   : testedNext(at, by).branch->getThen(),
               /*leaves=*/false))
        return;
      wanted = grownWant(at, by);
    } else if (assign != nullptr && state.bits != StatePending) {
      wanted = emptyWant(at, by);
    }
    if (!wanted)
      wanted = emptyStop(state, place, at);
    // RFC 0061 amendment 19: `value_array_free(&c->constants);`, and then
    // `chunk_init(c);`: a function of another file was given the struct, to
    // release what it owns.
    if (!wanted && by == nullptr)
      if (Want released = leakWant(state, place);
          released.expression != nullptr)
        wanted = std::move(released);
    if (!wanted)
      wanted = releaseBefore(state, place, at);
    const std::string name = text(place);
    overwritten.insert(at);
    error(at->getExprLoc(), rule::OwnerLeak,
          "'" + name + "' " + event + " while it may still own its block",
          locationOf(state.since),
          (state.bits & StatePending) != 0
              ? "on failure 'realloc' returns null and '" + name +
                    "' still owns its block: assign the result to a new local, "
                    "test it, then assign '" +
                    name + "'"
              : "'" + name + "' owns a block since here; release it first ('" +
                    freeing(place, name, state) +
                    "'), move it into another owner, or, if it is always null "
                    "here, say so: 'if (" +
                    name + ") abort();'",
          std::move(wanted));
  }

  void ownerSource(const Value &value, const clang::Expr *source,
                   const std::string &destination,
                   std::vector<const clang::Decl *> into) {
    if (lost(source) ||
        (value.kind == Value::Kind::Address && immortalObject(source, ast)) ||
        (here != nullptr && movedBefore(*here, value, source, destination)))
      return;
    const std::string from = text(source);
    std::string why;
    std::string note;
    switch (value.kind) {
    case Value::Kind::Load:
      if (value.place.place.path.empty() &&
          llvm::isa<clang::ParmVarDecl>(value.place.place.root)) {
        why = "'" + from + "' is borrowed for this call";
        note = "store a copy the struct can own (an allocation), or take the "
               "parameter as 'T *WEAVEC_OWNED " +
               value.place.place.root->getName().str() + "'";
      } else if (value.place.place.path.empty() &&
                 borrowLocals.contains(value.place.place.root)) {
        why = "'" + from + "' is a borrow, not an owner";
        note = "store the owner itself, which moves it, or make '" + from +
               "' an owner ('T *WEAVEC_OWNED " + from + "')";
      } else {
        why = "'" + from + "' is a reference, not an owner";
        note = "store the owner itself, which moves it, or declare where it "
               "comes from 'WEAVEC_OWNED'";
      }
      break;
    case Value::Kind::Address:
      why =
          "'" + from + "' is the address of an object, not a block to release";
      note = refcountOf(source->getType()->getPointeeType()) != nullptr
                 ? "allocate the object ('malloc') to give it an owner, or, if "
                   "it is never released, let its count start at a number that "
                   "no count reaches ('-1') and test for it before each step"
                 : "allocate the object ('malloc') to give it an owner";
      break;
    case Value::Kind::Literal:
      why = "a string literal is not a heap block";
      note = "store a copy: 'strdup(" + from + ")'";
      break;
    case Value::Kind::Arithmetic:
      why = "'" + from + "' points inside a block, not at its start";
      note = "store the owner itself; step a borrow ('T *q = p;') instead";
      break;
    case Value::Kind::Conditional:
      why = "an owner is moved from one owner, not through '?:'";
      note = "assign in each branch of an 'if' instead";
      break;
    default:
      why = "'" + from + "' is not an owner";
      note = "declare the function's result 'T *WEAVEC_OWNED' if the caller "
             "should release it";
      break;
    }
    std::optional<Want> wanted =
        ownedWant(value.kind == Value::Kind::Address ||
                          value.kind == Value::Kind::Literal ||
                          value.kind == Value::Kind::Arithmetic
                      ? nullptr
                      : source,
                  std::move(into));
    // RFC 0064 §5: another share of the block, or the only one.
    if (value.kind == Value::Kind::Load)
      if (const std::string share = shareNote(source); !share.empty()) {
        note = cat(share, "; or, if '", from,
                   "' gives its own share up here, declare it "
                   "'WEAVEC_OWNED'");
        if (llvm::any_of(countSteps, [&](const auto &each) {
              return each.second.step.by > 0 &&
                     sameSlot(each.second.step.object, source);
            }))
          wanted.reset();
      }
    error(source->getExprLoc(), rule::OwnerSource,
          destination + " is an owner and " + why, {}, note, std::move(wanted));
  }

  /// What an owner holds once it took the value of `source`, which gives it
  /// up; `destination` says what takes it, for an error.
  OwnerState takeOwner(Flow &flow, const clang::Expr *source,
                       const std::string &destination, How how,
                       const clang::Stmt *by,
                       std::vector<const clang::Decl *> into = {}) {
    if (const clang::Expr *share = takeShare(flow, source, by))
      source = share;
    const Value value = classify(source);
    OwnerState next;
    next.bits = StateHolds | StateNull;
    next.since = by;
    switch (value.kind) {
    case Value::Kind::Null:
      next.bits = StateNull;
      break;
    case Value::Kind::OwnedCall: {
      next.fresh = freshResult(source);
      next.since = value.call;
      llvm::SmallVector<const clang::CallExpr *, 2> calls;
      ownedCalls(source, calls);
      next.mixed = llvm::any_of(calls, [&](const clang::CallExpr *each) {
        return familyOf(each) != familyOf(value.call);
      });
      next.shared = llvm::all_of(calls,
                                 [&](const clang::CallExpr *each) {
                                   return freshAllocation(*each);
                                 })
                        ? Shared::Unset
                        : Shared::Share;
      break;
    }
    case Value::Kind::Load:
      if (value.place.owner) {
        if (value.place.named) {
          next.shared = stateOf(flow, value.place.place).shared;
          if (next.shared == Shared::Unknown && !value.place.place.path.empty())
            next.shared = Shared::Share;
          next.since = stateOf(flow, value.place.place).since;
          next.mixed = stateOf(flow, value.place.place).mixed;
          next.took = by;
          next.from = value.place.place;
        }
        moveOut(flow, value.place, source, how, by);
        break;
      }
      [[fallthrough]];
    default:
      // (RFC 0064 amendment 9: an object that is never released.)
      if (value.kind == Value::Kind::Address && immortalObject(source, ast)) {
        next.bits = StateNull;
        break;
      }
      ownerSource(value, source, destination, std::move(into));
      next.doubted = true;
      break;
    }
    return next;
  }

  /// The calls that give an owned value: one, or those of `c ? f() : g()`.
  void ownedCalls(const clang::Expr *expression,
                  llvm::SmallVectorImpl<const clang::CallExpr *> &out) const {
    const clang::Expr *e = throughValue(expression);
    while (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e))
      e = throughValue(cast->getSubExpr());
    if (const auto *conditional =
            llvm::dyn_cast<clang::ConditionalOperator>(e)) {
      ownedCalls(conditional->getTrueExpr(), out);
      ownedCalls(conditional->getFalseExpr(), out);
    } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
      out.push_back(call);
    }
  }

  /// Whether all owners in the block an owned value gives are null.
  [[nodiscard]] bool freshResult(const clang::Expr *source) {
    llvm::SmallVector<const clang::CallExpr *, 2> calls;
    ownedCalls(source, calls);
    return !calls.empty() &&
           llvm::all_of(calls, [&](const clang::CallExpr *call) {
             return freshAllocation(*call) || summaryOf(*call).fresh;
           });
  }

  /// The owners in what a call of the unit's safe function returns (its
  /// block, or the struct itself) that are null whatever path it took, by
  /// their paths.
  void nullsOf(const clang::Expr *source, std::set<Place> &out) {
    llvm::SmallVector<const clang::CallExpr *, 2> calls;
    ownedCalls(source, calls);
    bool first = true;
    for (const clang::CallExpr *call : calls) {
      const OwnerSummary &left = summaryOf(*call);
      std::set<Place> nulls;
      for (const std::vector<const clang::FieldDecl *> &path : left.nulls) {
        Place place;
        for (const clang::FieldDecl *field : path)
          place.path.push_back(stepOf(field));
        nulls.insert(std::move(place));
      }
      if (first)
        out = std::move(nulls);
      else
        std::erase_if(
            out, [&](const Place &place) { return !nulls.contains(place); });
      first = false;
    }
  }

  /// The safe function of the unit that a call runs; null for any other, and
  /// for one that another definition may replace.
  [[nodiscard]] const clang::FunctionDecl *
  definitionOf(const clang::CallExpr &call) const {
    return definitionOf(call.getDirectCallee());
  }
  [[nodiscard]] const clang::FunctionDecl *
  definitionOf(const clang::FunctionDecl *callee) const {
    const clang::FunctionDecl *definition =
        callee != nullptr ? callee->getDefinition() : nullptr;
    if (definition == nullptr || definition->getIdentifier() == nullptr ||
        definition->isWeak() ||
        !unit.definedSafe.contains(definition->getName()))
      return nullptr;
    return definition;
  }

  /// Amendment 39: whether a call may change an owner below its argument
  /// `index`, a pointer to what is not `const`.
  [[nodiscard]] bool mayChange(const clang::CallExpr &call, unsigned index) {
    const clang::FunctionDecl *definition = definitionOf(call);
    if (definition == nullptr || index >= definition->getNumParams())
      return true;
    const OwnerChanges &changes = changesOf(*definition);
    return changes.all || changes.parameters.contains(index);
  }

  /// What an argument points to, whatever its parameter is: a null type for
  /// what is no pointer.
  [[nodiscard]] clang::QualType pointeeGiven(const clang::Expr *given) const {
    const clang::QualType actual = given->IgnoreParenCasts()->getType();
    if (const auto *array = ast.getAsArrayType(actual))
      return array->getElementType();
    return actual->isPointerType() ? actual->getPointeeType()
                                   : clang::QualType();
  }

  [[nodiscard]] bool owns(clang::QualType type) const {
    return !type.isNull() && (isOwnerType(type) || holdsOwners(type));
  }

  /// Whether a call may change an owner below argument `index`, which it only
  /// borrows. (Through a `void *` too, amendment 53, which the callee converts
  /// back; the library does not, but a callback it gives it to does.)
  [[nodiscard]] bool changesThrough(const clang::CallExpr &call,
                                    unsigned index) {
    clang::QualType type = parameterType(call, index);
    if (type.isNull())
      type = call.getArg(index)->IgnoreParenImpCasts()->getType();
    if (effectOf(call, index) != Effect::Borrow || !type->isPointerType() ||
        type->getPointeeType().isConstQualified())
      return false;
    if (!owns(type->isVoidPointerType() ? pointeeGiven(call.getArg(index))
                                        : type->getPointeeType()))
      return false;
    // (The C library changes no owner through what it reads or writes; nor
    // does `printf` through what `%p` prints.)
    if (const core::LibraryMatch row = rowOf(call); row.entry != nullptr) {
      const int at = row.rowArgument(index);
      const core::LibraryParam *param =
          at < 0 ? nullptr : row.entry->param(static_cast<unsigned>(at));
      if (param == nullptr || param->access != core::LibraryParam::Access::None)
        return false;
    }
    return mayChange(call, index);
  }

  /// Amendment 44: whether the callee may read through its parameter `index`
  /// what it does not know to be changed through another one: a safe function
  /// (its body is checked as if they were apart) that does more with it than
  /// compare it or store it in a place.
  [[nodiscard]] bool readsApart(const clang::CallExpr &call,
                                unsigned index) const {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    // (The checks when it runs are what a guarded function has.)
    if (callee != nullptr &&
        llvm::any_of(callee->redecls(), [](const clang::FunctionDecl *each) {
          return hasAnnotateAttr(*each, GuardedAnnotation);
        }))
      return false;
    const clang::FunctionDecl *definition = definitionOf(call);
    if (definition == nullptr || index >= definition->getNumParams())
      return true;
    const clang::ParmVarDecl *parameter = definition->getParamDecl(index);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    const clang::ParentMap above(
        const_cast<clang::Stmt *>(definition->getBody()));
    bool reads = false;
    forEachStatement(definition->getBody(), [&](const clang::Stmt *each) {
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(each);
      if (named != nullptr && named->getDecl() == parameter)
        reads = reads || !onlyNames(above, *named);
    });
    return reads;
  }
  /// Amendment 103: the members of what its parameter `index` points to that
  /// `of` names, itself or in the functions of the unit that it gives the
  /// parameter to; nothing where it does more with it.
  [[nodiscard]] const std::optional<OwnerMembers> &
  touchedBy(const clang::FunctionDecl &of, unsigned index) const {
    const auto [known, added] =
        summaries.touched.try_emplace({&of, index}, std::nullopt);
    if (!added)
      return known->second;
    std::vector<std::pair<const clang::FunctionDecl *, unsigned>> left = {
        {&of, index}};
    OwnerMembers members;
    bool all = false;
    for (std::size_t at = 0; at < left.size() && !all; ++at) {
      const auto [each, given] = left[at];
      const clang::ParmVarDecl *parameter = each->getParamDecl(given);
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
      const clang::ParentMap above(const_cast<clang::Stmt *>(each->getBody()));
      forEachStatement(each->getBody(), [&](const clang::Stmt *statement) {
        const auto *use = llvm::dyn_cast<clang::DeclRefExpr>(statement);
        if (use == nullptr || use->getDecl() != parameter)
          return;
        const clang::Stmt *parent = above.getParentIgnoreParenImpCasts(
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
            const_cast<clang::DeclRefExpr *>(use));
        if (const auto *member =
                llvm::dyn_cast_or_null<clang::MemberExpr>(parent)) {
          if (const auto *field =
                  llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
              field != nullptr && !field->getParent()->isUnion()) {
            members.insert(field->getCanonicalDecl());
            return;
          }
        }
        const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(parent);
        const clang::FunctionDecl *callee =
            call == nullptr ? nullptr : definitionOf(*call);
        for (unsigned i = 0; callee != nullptr && i < call->getNumArgs() &&
                             i < callee->getNumParams();
             ++i)
          if (call->getArg(i)->IgnoreParenImpCasts() == use) {
            const std::pair next{callee, i};
            if (!llvm::is_contained(left, next))
              left.push_back(next);
            return;
          }
        all = all || !onlyNames(above, *use);
      });
    }
    std::optional<OwnerMembers> &kept = summaries.touched[{&of, index}];
    if (!all)
      kept = std::move(members);
    return kept;
  }
  /// Whether `of` may reach the member at `path` (fields alone, pointers
  /// between them followed) below what its parameter `index` points to.
  /// `rests`: the facts of other files by which it does not.
  [[nodiscard]] bool mayTouch(
      const clang::FunctionDecl &of, unsigned index,
      llvm::ArrayRef<const clang::FieldDecl *> path,
      std::vector<std::string> *rests,
      std::set<std::tuple<const clang::FunctionDecl *, unsigned, std::size_t>>
          &seen) const {
    if (!seen.emplace(&of, index, path.size()).second)
      return false;
    const clang::ParmVarDecl *parameter = of.getParamDecl(index);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    const clang::ParentMap above(const_cast<clang::Stmt *>(of.getBody()));
    bool touches = false;
    forEachStatement(of.getBody(), [&](const clang::Stmt *statement) {
      const auto *use = llvm::dyn_cast<clang::DeclRefExpr>(statement);
      if (touches || use == nullptr || use->getDecl() != parameter)
        return;
      const clang::Expr *at = use;
      llvm::ArrayRef<const clang::FieldDecl *> left = path;
      const auto up = [&] {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        return above.getParentIgnoreParenImpCasts(
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
            const_cast<clang::Expr *>(at));
      };
      const clang::Stmt *parent = up();
      while (const auto *member =
                 llvm::dyn_cast_or_null<clang::MemberExpr>(parent)) {
        const auto *field =
            llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
        if (field == nullptr || field->getParent()->isUnion()) {
          touches = true;
          return;
        }
        if (field->getCanonicalDecl() != left.front()->getCanonicalDecl())
          return;
        left = left.drop_front();
        at = member;
        if (left.empty()) {
          touches = true;
          return;
        }
        parent = up();
      }
      const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(parent);
      const clang::FunctionDecl *callee =
          call == nullptr ? nullptr : call->getDirectCallee();
      for (unsigned i = 0; callee != nullptr && i < call->getNumArgs() &&
                           i < callee->getNumParams();
           ++i) {
        if (call->getArg(i)->IgnoreParenImpCasts() != at)
          continue;
        if (const clang::FunctionDecl *definition = definitionOf(*call)) {
          touches = mayTouch(*definition, i, left, rests, seen);
        } else if (rests != nullptr && left.size() == 1) {
          rests->push_back(
              cat(fixes->factOf("untouched", *callee->getParamDecl(i)), " ",
                  left.front()->getName()));
        } else {
          touches = true;
        }
        return;
      }
      touches = !onlyNames(above, *at) ||
                llvm::isa_and_nonnull<clang::BinaryOperator>(parent);
      if (const auto *compare =
              llvm::dyn_cast_or_null<clang::BinaryOperator>(parent))
        touches = !compare->isComparisonOp() && !compare->isLogicalOp();
    });
    return touches;
  }

  /// RFC 0061 amendment 29, for other files: the owners in what a parameter
  /// points to that the function does not name.
  void reportUntouched() const {
    if (fixes == nullptr || !function.isExternallyVisible())
      return;
    for (const clang::ParmVarDecl *parameter : function.parameters()) {
      const clang::QualType type = parameter->getType();
      const clang::RecordDecl *record =
          type->isPointerType() ? type->getPointeeType()->getAsRecordDecl()
                                : nullptr;
      if (record == nullptr || record->getDefinition() == nullptr)
        continue;
      for (const clang::FieldDecl *field : record->getDefinition()->fields()) {
        std::set<std::tuple<const clang::FunctionDecl *, unsigned, std::size_t>>
            seen;
        if (isOwnerType(field->getType()) &&
            !mayTouch(function, parameter->getFunctionScopeIndex(), {field},
                      nullptr, seen))
          fixes->report(cat(fixes->factOf("untouched", *parameter), " ",
                            field->getName()));
      }
    }
  }

  /// RFC 0061 amendment 29: `f(&ps, ps.doc->root)`, where `f` does not reach
  /// the owner through `&ps`: it is taken out for the call, and put back.
  [[nodiscard]] std::optional<Want> takeOutWant(const clang::CallExpr &call,
                                                unsigned index,
                                                unsigned other) const {
    const clang::FunctionDecl *definition = definitionOf(call);
    const clang::Expr *owner = call.getArg(other)->IgnoreParenImpCasts();
    const Value changed = classify(call.getArg(index));
    const Value value = classify(call.getArg(other));
    const clang::Stmt *statement = wholeStatement(&call);
    if (fixes == nullptr || !emit || definition == nullptr ||
        index >= definition->getNumParams() || statement != &call ||
        !llvm::isa_and_nonnull<clang::CompoundStmt>(
            parents.getParent(statement)) ||
        value.kind != Value::Kind::Load || !value.place.owner ||
        !value.place.known || value.place.barrier != Barrier::None ||
        changed.place.place.root != value.place.place.root ||
        !changed.place.known || call.getBeginLoc().isMacroID() ||
        call.getEndLoc().isMacroID() || owner->getBeginLoc().isMacroID() ||
        owner->getEndLoc().isMacroID() || owner->HasSideEffects(ast))
      return std::nullopt;
    Place base = changed.place.place;
    if (changed.kind == Value::Kind::Load)
      base = base.with(StepDeref);
    else if (changed.kind != Value::Kind::Address)
      return std::nullopt;
    const Place &place = value.place.place;
    if (!base.covers(place) || base.path.size() >= place.path.size())
      return std::nullopt;
    llvm::SmallVector<const clang::FieldDecl *, 4> path;
    for (std::size_t i = base.path.size(); i < place.path.size(); ++i) {
      if (place.path[i] == StepIndex)
        return std::nullopt;
      if (place.path[i] != StepDeref)
        path.push_back(fieldOf(place.path[i]));
    }
    std::vector<std::string> rests;
    std::set<std::tuple<const clang::FunctionDecl *, unsigned, std::size_t>>
        seen;
    if (path.empty() || mayTouch(*definition, index, path, &rests, seen))
      return std::nullopt;
    const std::optional<clang::Token> semicolon = clang::Lexer::findNextToken(
        call.getEndLoc(), sources, ast.getLangOpts());
    const clang::QualType pointee = owner->getType()->getPointeeType();
    if (!semicolon || semicolon->isNot(clang::tok::semi) ||
        (!pointee->isRecordType() && !pointee->isArithmeticType()))
      return std::nullopt;
    std::ranges::sort(rests);
    rests.erase(std::ranges::unique(rests).begin(), rests.end());
    const std::string name = unusedName(path.back()->getName().str());
    const std::string slot = text(owner);
    bool first = false;
    const std::string indent = indentation(call.getBeginLoc(), first);
    const std::string next = first ? cat("\n", indent) : " ";
    // (Nothing on the function of another file says what it leaves there.)
    const std::string stop =
        rests.empty() ? "" : cat(next, "if (", slot, ") abort();");
    Want wanted;
    wanted.kind = Want::Kind::Write;
    wanted.level = rests.empty() ? "likely" : "choice";
    wanted.rests = std::move(rests);
    wanted.aspect = "slot";
    wanted.fact = cat("taken out ", slot);
    wanted.because = {path.back()};
    wanted.insertions.emplace_back(
        call.getBeginLoc(),
        cat(pointee.getUnqualifiedType().getAsString(ast.getPrintingPolicy()),
            " *", name, " = ", slot, ";", next, slot, " = NULL;", next));
    wanted.removal =
        clang::CharSourceRange::getTokenRange(owner->getSourceRange());
    wanted.insertions.emplace_back(owner->getBeginLoc(), name);
    wanted.insertions.emplace_back(semicolon->getLocation().getLocWithOffset(1),
                                   cat(stop, next, slot, " = ", name, ";"));
    if (!stop.empty())
      wanted.header = "stdlib.h";
    wanted.description = cat(
        "take '", slot, "' out for the call ('", slot, " = NULL;'), which '",
        calleeName(call), "' does not reach through argument ",
        std::to_string(index + 1), ", and put it back after it");
    return wanted;
  }

  /// Whether the callee names only members of what argument `index` points to
  /// that are apart from `other`: `add(&m, &m.lists[0])`, where `add` reads
  /// `m->length`.
  [[nodiscard]] bool touchesApart(const Flow &flow, const clang::CallExpr &call,
                                  unsigned index,
                                  llvm::ArrayRef<Anchor> other) const {
    const clang::FunctionDecl *definition = definitionOf(call);
    if (definition == nullptr || index >= definition->getNumParams())
      return false;
    const std::optional<OwnerMembers> &members = touchedBy(*definition, index);
    if (!members)
      return false;
    const llvm::SmallVector<Anchor, 2> places =
        membersOf(call, index, *members, /*elements=*/true);
    if (places.size() != members->size() || overlaps(places, other))
      return false;
    // (What a view among them points to.)
    return llvm::none_of(flow.views, [&](const auto &view) {
      return llvm::any_of(places,
                          [&](const Anchor &place) {
                            return place.place.covers(view.first) ||
                                   view.first.covers(place.place);
                          }) &&
             ((view.second.loose && view.second.roots.empty()) ||
              overlaps(view.second.anchors, other) ||
              llvm::any_of(other, [&](const Anchor &each) {
                return llvm::is_contained(view.second.roots, each.place.root);
              }));
    });
  }

  /// What to do where `call` may change, through argument `i`, the owners that
  /// argument `j` is below.
  [[nodiscard]] std::string aliasNote(const clang::CallExpr &call, unsigned i,
                                      unsigned j) const {
    const clang::Expr *changed = call.getArg(i);
    const clang::Expr *other = call.getArg(j);
    const std::string callee = calleeName(call);
    const clang::QualType taken = parameterType(call, j);
    if (definitionOf(call) == nullptr && !taken.isNull() &&
        taken->isPointerType() && taken->getPointeeType().isConstQualified() &&
        taken->getPointeeType()->isRecordType())
      return cat("give '", callee,
                 "' what it looks for by value, a key or an "
                 "index copied out of '",
                 text(other),
                 "' first; or define it 'static' in this file, where it is "
                 "seen that it only compares the pointer");
    if (linksBack(other->getType()) || linksBack(changed->getType()))
      return cat(
          "let '", callee, "' only compare '",
          text(linksBack(other->getType()) ? other : changed),
          "' with the links from the head on, and take it out of the one "
          "that owns it ('weavec explain owner-path' shows how, under "
          "'Lists linked both ways')");
    return cat("pass only the pointer the callee changes, or, if '", callee,
               "' changes no owner through argument ", std::to_string(i + 1),
               ", make that parameter 'const'");
  }

  /// Amendment 142: whether the callee uses argument `index` as a reference:
  /// it names no owner in the struct it points to (`at->prev`), and releases
  /// nothing that this may be in. What the callee knows of owners then does
  /// not rest on it, and it is there for as long as the callee runs.
  [[nodiscard]] bool onlyRefers(const clang::CallExpr &call, unsigned index) {
    const clang::FunctionDecl *definition = definitionOf(call);
    if (definition == nullptr || index >= definition->getNumParams())
      return false;
    const clang::QualType type = definition->getParamDecl(index)->getType();
    if (!type->isPointerType() || isOwnerType(type))
      return false;
    const std::optional<OwnerMembers> &members = touchedBy(*definition, index);
    if (!members || llvm::any_of(*members, [&](const clang::FieldDecl *member) {
          return isOwnerType(member->getType()) ||
                 holdsOwners(member->getType()) ||
                 member->getType()->isArrayType();
        }))
      return false;
    const Releases &releases = releasesOf(*definition);
    std::set<const clang::Type *> types = releases.types;
    for (const auto &[from, released] : releases.from)
      types.insert(released.begin(), released.end());
    return !releases.any && !mayBeIn(type->getPointeeType(), types);
  }

  /// Whether the pointer that `use` names is only compared, or stored in a
  /// place that is no local.
  [[nodiscard]] static bool onlyNames(const clang::ParentMap &above,
                                      const clang::Expr &use) {
    const clang::Stmt *at = &use;
    const clang::Stmt *parent = above.getParent(at);
    while (llvm::isa_and_nonnull<clang::ImplicitCastExpr, clang::ParenExpr>(
        parent)) {
      at = parent;
      parent = above.getParent(at);
    }
    if (const auto *unary =
            llvm::dyn_cast_or_null<clang::UnaryOperator>(parent))
      return unary->getOpcode() == clang::UO_LNot;
    if (const auto *branch = llvm::dyn_cast_or_null<clang::IfStmt>(parent))
      return branch->getCond() == at;
    if (const auto *choice =
            llvm::dyn_cast_or_null<clang::ConditionalOperator>(parent))
      return choice->getCond() == at;
    if (const auto *loop = llvm::dyn_cast_or_null<clang::WhileStmt>(parent))
      return loop->getCond() == at;
    const auto *binary = llvm::dyn_cast_or_null<clang::BinaryOperator>(parent);
    if (binary == nullptr)
      return false;
    if (binary->isComparisonOp() || binary->isLogicalOp())
      return true;
    return binary->getOpcode() == clang::BO_Assign && binary->getRHS() == at &&
           llvm::isa<clang::MemberExpr, clang::ArraySubscriptExpr>(
               binary->getLHS()->IgnoreParens()) &&
           !llvm::isa<clang::BinaryOperator>(above.getParent(binary));
  }

  /// The changes of `of`, and of every function of the unit it calls: from
  /// what each body assigns and calls, wherever it stands.
  const OwnerChanges &changesOf(const clang::FunctionDecl &of) {
    std::map<const clang::FunctionDecl *, OwnerChanges> &known =
        summaries.changes;
    if (const auto found = known.find(&of); found != known.end())
      return found->second;
    const RuleReport silent = [](clang::SourceLocation, llvm::StringRef,
                                 llvm::StringRef, clang::SourceLocation,
                                 llvm::StringRef) {};
    llvm::SmallVector<const clang::FunctionDecl *, 8> added = {&of};
    known[&of] = {};
    for (std::size_t i = 0; i < added.size(); ++i) {
      Ownership inner(ast, *added[i], unit, silent, summaries, nullptr);
      OwnerChanges made = inner.ownChanges();
      for (const clang::FunctionDecl *callee : made.callees)
        if (known.try_emplace(callee).second)
          added.push_back(callee);
      known[added[i]] = std::move(made);
    }
    const auto sizeOf = [](const OwnerChanges &each) {
      std::size_t size = (each.all ? 1U : 0U) + (each.leaves ? 1U : 0U);
      for (const auto &[parameter, members] : each.parameters)
        size += members.size();
      return size;
    };
    for (bool more = true; more;) {
      more = false;
      for (const clang::FunctionDecl *each : added) {
        OwnerChanges &mine = known[each];
        const std::size_t before = sizeOf(mine);
        for (const clang::FunctionDecl *callee : mine.callees) {
          mine.all = mine.all || known[callee].all;
          mine.leaves = mine.leaves || known[callee].leaves;
        }
        for (const OwnerChanges::Given &given : mine.given)
          if (const auto changed =
                  known[given.callee].parameters.find(given.parameter);
              changed != known[given.callee].parameters.end()) {
            // (A copy: `mine` may be the callee's.)
            const OwnerMembers members = changed->second;
            for (const OwnerRoot &root : given.roots)
              if (root.exact)
                mine.parameters[root.parameter].insert(members.begin(),
                                                       members.end());
              else
                mine.parameters[root.parameter].insert(root.member);
            mine.all = mine.all || given.all;
          }
        more = more || sizeOf(mine) != before;
      }
    }
    return known[&of];
  }

  /// What each pointer of the function is given, and which of them it changes
  /// in another way.
  struct Values {
    llvm::DenseMap<const clang::VarDecl *,
                   llvm::SmallVector<const clang::Expr *, 2>>
        of;
    /// Those whose address it takes.
    llvm::DenseSet<const clang::VarDecl *> taken;
    /// Those it steps (`p++`).
    llvm::DenseSet<const clang::VarDecl *> stepped;
  };
  [[nodiscard]] static Values valuesIn(const clang::Stmt &body) {
    Values values;
    const auto named = [](const clang::Expr *e) {
      return variableOf(e->IgnoreParenImpCasts());
    };
    forEachStatement(&body, [&](const clang::Stmt *each) {
      if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(each)) {
        for (const clang::Decl *decl : declared->decls())
          if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(decl);
              variable != nullptr && variable->getInit() != nullptr)
            values.of[variable].push_back(variable->getInit());
      } else if (const auto *assign =
                     llvm::dyn_cast<clang::BinaryOperator>(each);
                 assign != nullptr && assign->isAssignmentOp()) {
        if (const clang::VarDecl *variable = named(assign->getLHS())) {
          if (assign->getOpcode() == clang::BO_Assign)
            values.of[variable].push_back(assign->getRHS());
          else
            values.stepped.insert(variable);
        }
      } else if (const auto *unary =
                     llvm::dyn_cast<clang::UnaryOperator>(each)) {
        const clang::VarDecl *variable = named(unary->getSubExpr());
        if (variable != nullptr && unary->getOpcode() == clang::UO_AddrOf)
          values.taken.insert(variable);
        else if (variable != nullptr && unary->isIncrementDecrementOp())
          values.stepped.insert(variable);
      }
    });
    return values;
  }

  /// Whether a pointer that a field of type `type` holds, or that it points
  /// to, is a reference.
  [[nodiscard]] bool holdsReferences(clang::QualType type) const {
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    for (; type->isPointerType(); type = type->getPointeeType())
      if (!isOwnerType(type))
        return true;
    return false;
  }

  /// The parameters that lead to what an expression names or points to, and
  /// the member of what each points to that it goes through first. `all`: it
  /// may be reached from elsewhere.
  [[nodiscard]] std::set<OwnerRoot>
  rootsOf(const Values &values, const clang::Expr *from, bool &all) const {
    struct Left {
      const clang::Expr *at = nullptr;
      bool through = false;
      OwnerRoot from;
      /// Through a reference, which may lead anywhere.
      bool loose = false;
    };
    std::set<OwnerRoot> roots;
    llvm::SmallVector<Left, 8> left = {
        {.at = from, .through = false, .from = {}, .loose = false}};
    std::set<std::tuple<const clang::VarDecl *, OwnerRoot, bool>> seen;
    const OwnerRoot unknown{.parameter = 0, .member = nullptr, .exact = false};
    while (!left.empty()) {
      auto [e, through, root, loose] = left.pop_back_val();
      e = e->IgnoreParenCasts();
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
        const auto *field =
            llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
        root = unknown;
        loose = loose || field == nullptr || field->getParent()->isUnion() ||
                holdsReferences(field->getType());
        if (!loose)
          root.member = field->getCanonicalDecl();
        left.push_back({.at = member->getBase(),
                        .through = through || member->isArrow(),
                        .from = root,
                        .loose = loose});
      } else if (const auto *element =
                     llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
        left.push_back({.at = element->getBase(),
                        .through = through || !element->getBase()
                                                   ->IgnoreParenImpCasts()
                                                   ->getType()
                                                   ->isArrayType(),
                        .from = unknown,
                        .loose = loose});
      } else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e)) {
        const bool address = unary->getOpcode() == clang::UO_AddrOf;
        if (!unary->getType()->isIntegerType())
          left.push_back(
              {.at = unary->getSubExpr(),
               .through = through || unary->getOpcode() == clang::UO_Deref,
               .from = address ? root : unknown,
               .loose = loose});
      } else if (const auto *binary =
                     llvm::dyn_cast<clang::BinaryOperator>(e)) {
        const bool same = binary->getOpcode() == clang::BO_Comma ||
                          binary->getOpcode() == clang::BO_Assign;
        if (!same)
          left.push_back({.at = binary->getLHS(),
                          .through = through,
                          .from = unknown,
                          .loose = loose});
        left.push_back({.at = binary->getRHS(),
                        .through = through,
                        .from = same ? root : unknown,
                        .loose = loose});
      } else if (const auto *choice =
                     llvm::dyn_cast<clang::ConditionalOperator>(e)) {
        left.push_back({.at = choice->getTrueExpr(),
                        .through = through,
                        .from = root,
                        .loose = loose});
        left.push_back({.at = choice->getFalseExpr(),
                        .through = through,
                        .from = root,
                        .loose = loose});
      } else if (const clang::VarDecl *variable = variableOf(e)) {
        const bool pointer = variable->getType()->isPointerType();
        // (A member of another type than the variable's: through a cast.)
        const clang::RecordDecl *record =
            pointer ? variable->getType()->getPointeeType()->getAsRecordDecl()
                    : variable->getType()->getAsRecordDecl();
        if (values.stepped.contains(variable) ||
            (root.member != nullptr &&
             (record == nullptr ||
              record->getCanonicalDecl() !=
                  root.member->getParent()->getCanonicalDecl())))
          root = unknown;
        if (const auto *parameter =
                llvm::dyn_cast<clang::ParmVarDecl>(variable)) {
          root.parameter = parameter->getFunctionScopeIndex();
          roots.insert(root);
          root.parameter = 0;
        } else if (!variable->hasLocalStorage()) {
          all = true;
        }
        // (What a struct of the function's own points to.)
        if (!pointer && through)
          all = true;
        if (pointer && values.taken.contains(variable))
          all = true;
        if (pointer && seen.insert({variable, root, loose}).second)
          if (const auto given = values.of.find(variable);
              given != values.of.end())
            for (const clang::Expr *value : given->second)
              left.push_back({.at = value,
                              .through = false,
                              .from = root,
                              .loose = loose});
      } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
        if (returnsOwner(*call))
          continue;
        // (A pointer it returns may lead where any it is given does, or
        // where its body says.)
        const std::map<unsigned, OwnerMembers> *below =
            returnedBelow(definitionOf(*call));
        bool any = false;
        for (unsigned i = 0; i < call->getNumArgs(); ++i) {
          const clang::Expr *argument = call->getArg(i);
          if (!argument->getType()->isPointerType())
            continue;
          any = true;
          if (below == nullptr) {
            left.push_back({.at = argument,
                            .through = false,
                            .from = unknown,
                            .loose = true});
            continue;
          }
          if (const auto found = below->find(i); found != below->end())
            for (const clang::FieldDecl *field : found->second) {
              root = unknown;
              root.member = field;
              left.push_back({.at = argument,
                              .through = false,
                              .from = root,
                              .loose = field == nullptr});
            }
        }
        all = all || !any;
      } else if (e->getType()->isPointerType() &&
                 !e->isNullPointerConstant(
                     ast, clang::Expr::NPC_ValueDependentIsNotNull) &&
                 !llvm::isa<clang::StringLiteral>(e)) {
        all = true;
      }
    }
    return roots;
  }

  /// Amendment 91: the parameters that what a function of the file returns is
  /// below, by the member it is reached through, from what its body returns;
  /// null where that does not say.
  [[nodiscard]] const std::map<unsigned, OwnerMembers> *
  returnedBelow(const clang::FunctionDecl *of) const {
    if (of == nullptr || of->getBody() == nullptr)
      return nullptr;
    if (const auto found = summaries.returned.find(of);
        found != summaries.returned.end())
      return found->second ? &*found->second : nullptr;
    // (One that calls itself: not known.)
    summaries.returned[of] = std::nullopt;
    const Values values = valuesIn(*of->getBody());
    std::map<unsigned, OwnerMembers> below;
    bool all = false;
    forEachStatement(of->getBody(), [&](const clang::Stmt *each) {
      const auto *made = llvm::dyn_cast<clang::ReturnStmt>(each);
      if (made != nullptr && made->getRetValue() != nullptr)
        for (const OwnerRoot &root : rootsOf(values, made->getRetValue(), all))
          below[root.parameter].insert(root.member);
    });
    if (all)
      return nullptr;
    std::optional<std::map<unsigned, OwnerMembers>> &kept =
        summaries.returned[of];
    kept = std::move(below);
    return &*kept;
  }

  /// Amendment 91: `members` of what argument `index` of a call points to, as
  /// places of this function; none if some are not known here. `elements`: or
  /// those of any element of an array (`&w->entries[i]`).
  [[nodiscard]] llvm::SmallVector<Anchor, 2>
  membersOf(const clang::CallExpr &call, unsigned index,
            const OwnerMembers &members, bool elements = false) const {
    const Value value = classify(call.getArg(index));
    const clang::QualType type = pointeeGiven(call.getArg(index));
    const clang::RecordDecl *record =
        type.isNull() ? nullptr : type->getAsRecordDecl();
    if (record == nullptr || !value.place.known ||
        (!value.place.named &&
         (!elements || value.kind != Value::Kind::Address ||
          !throughOwners(value.place.place, /*elements=*/true))) ||
        value.place.barrier != Barrier::None ||
        (value.kind != Value::Kind::Address &&
         (value.kind != Value::Kind::Load ||
          (value.place.place.path.empty() && borrows(value.place.place.root)))))
      return {};
    const Place at = value.kind == Value::Kind::Address
                         ? value.place.place
                         : value.place.place.with(StepDeref);
    llvm::SmallVector<Anchor, 2> places;
    for (const clang::FieldDecl *member : members) {
      if (member == nullptr ||
          member->getParent()->getCanonicalDecl() != record->getCanonicalDecl())
        return {};
      places.push_back({.place = at.with(stepOf(member)), .below = true});
    }
    return places;
  }

  /// Whether `statement` gives a global pointer another value, or takes its
  /// address.
  [[nodiscard]] static bool changesGlobalPointer(const clang::Stmt &statement) {
    const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(&statement);
    const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(&statement);
    const clang::Expr *changed = nullptr;
    if (assign != nullptr && assign->isAssignmentOp())
      changed = assign->getLHS();
    else if (unary != nullptr && (unary->isIncrementDecrementOp() ||
                                  unary->getOpcode() == clang::UO_AddrOf))
      changed = unary->getSubExpr();
    const clang::VarDecl *variable =
        changed == nullptr ? nullptr : variableOf(changed->IgnoreParens());
    return variable != nullptr && variable->hasGlobalStorage() &&
           variable->getType()->isPointerType();
  }

  /// Whether `call` is of a library function that runs nothing of the program.
  [[nodiscard]] static bool stays(const clang::CallExpr &call) {
    return rowOf(call).entry != nullptr &&
           llvm::none_of(call.arguments(), [](const clang::Expr *argument) {
             return argument->getType()->isFunctionPointerType();
           });
  }

  /// Amendment 111: whether `call` changes no owner but those below what it is
  /// given, as the body of the function shows, and of those that are global,
  /// none: each argument through which it changes one is a local that owns.
  [[nodiscard]] bool leavesGlobals(const clang::CallExpr &call) {
    const clang::FunctionDecl *definition = definitionOf(call);
    if (definition == nullptr)
      return rowOf(call).entry != nullptr;
    const OwnerChanges &changes = changesOf(*definition);
    return !changes.all && !changes.leaves &&
           llvm::all_of(changes.parameters, [&](const auto &each) {
             if (each.first >= call.getNumArgs())
               return false;
             const clang::VarDecl *local =
                 variableOf(call.getArg(each.first)->IgnoreParenCasts());
             return local != nullptr && local->hasLocalStorage() &&
                    ownerLocals.contains(local) && !foundLocals.contains(local);
           });
  }

  /// What this function changes itself, and what it gives to others.
  [[nodiscard]] OwnerChanges ownChanges() const {
    OwnerChanges out;
    const clang::Stmt *body = function.getBody();
    if (body == nullptr) {
      out.all = true;
      return out;
    }
    const Values values = valuesIn(*body);
    const auto change = [&](const clang::Expr *lvalue) {
      for (const OwnerRoot &root : rootsOf(values, lvalue, out.all))
        out.parameters[root.parameter].insert(root.member);
    };
    forEachStatement(body, [&](const clang::Stmt *each) {
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
          assign != nullptr && assign->isAssignmentOp()) {
        if (const clang::VarDecl *variable =
                variableOf(assign->getLHS()->IgnoreParenImpCasts());
            owns(assign->getLHS()->getType()) &&
            (variable == nullptr || !variable->hasLocalStorage()))
          change(assign->getLHS());
      } else if (const auto *load = llvm::dyn_cast<clang::CastExpr>(each);
                 load != nullptr &&
                 load->getCastKind() == clang::CK_LValueToRValue &&
                 load->getType()->isRecordType() &&
                 holdsOwners(load->getType())) {
        // (A copy of a struct takes its owners.)
        change(load->getSubExpr());
      } else if (llvm::isa<clang::AsmStmt>(each)) {
        out.all = true;
      }
      out.leaves = out.leaves || changesGlobalPointer(*each);
      const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
      if (call == nullptr)
        return;
      const clang::FunctionDecl *definition = definitionOf(*call);
      out.leaves = out.leaves || (definition == nullptr && !stays(*call));
      if (definition != nullptr)
        out.callees.insert(definition);
      for (unsigned i = 0; i < call->getNumArgs(); ++i) {
        const clang::Expr *argument = call->getArg(i);
        if (effectOf(*call, i) != Effect::Borrow) {
          change(argument);
          continue;
        }
        const clang::QualType actual = argument->IgnoreParenCasts()->getType();
        clang::QualType type = parameterType(*call, i);
        if (type.isNull())
          type = argument->IgnoreParenImpCasts()->getType();
        if (!type->isPointerType() || type->getPointeeType().isConstQualified())
          continue;
        clang::QualType reached;
        if (actual->isArrayType())
          reached = ast.getAsArrayType(actual)->getElementType();
        else if (actual->isPointerType())
          reached = actual->getPointeeType();
        if (!owns(type->getPointeeType()) && !owns(reached))
          continue;
        if (definition != nullptr && i < definition->getNumParams()) {
          OwnerChanges::Given given;
          given.callee = definition;
          given.parameter = i;
          given.roots = rootsOf(values, argument, given.all);
          out.given.push_back(std::move(given));
        } else {
          change(argument);
        }
      }
    });
    return out;
  }

  /// What a function of the unit leaves in the owners it returns and in
  /// those its parameters reach, from its own flow; nothing for one that is
  /// not safe, that another definition may replace, or that is being looked
  /// at.
  const OwnerSummary &summaryOf(const clang::CallExpr &call) const {
    return summaryOf(call.getDirectCallee());
  }
  const OwnerSummary &summaryOf(const clang::FunctionDecl *callee) const {
    static const OwnerSummary Nothing;
    const clang::FunctionDecl *definition = definitionOf(callee);
    if (definition == nullptr)
      return Nothing;
    if (const auto found = summaries.of.find(definition);
        found != summaries.of.end())
      return found->second;
    if (summaries.depth >= OwnerSummaries::MaxDepth)
      return Nothing;
    summaries.of[definition] = {};
    ++summaries.depth;
    OwnerSummary made;
    const RuleReport silent = [](clang::SourceLocation, llvm::StringRef,
                                 llvm::StringRef, clang::SourceLocation,
                                 llvm::StringRef) {};
    Ownership inner(ast, *definition, unit, silent, summaries, nullptr);
    inner.summary = &made;
    inner.run();
    --summaries.depth;
    OwnerSummary &kept = summaries.of[definition];
    if (made.settled)
      kept = std::move(made);
    return kept;
  }

  /// Whether what `call` returns is below its argument `index`: its parameter
  /// or its row says so, or, in a summary, its body shows it.
  [[nodiscard]] bool resultBelow(const clang::CallExpr &call,
                                 unsigned index) const {
    return resultPointsInto(call, index) ||
           summaryOf(call).lent().contains(index);
  }

  /// RFC 0061 amendment 6: the parameters that what the function returns is
  /// below.
  void summarizeLent(const Flow &flow, const clang::Expr *value) {
    const clang::QualType type = function.getReturnType();
    if (!type->isPointerType() || isOwnerType(type) ||
        classify(value).kind == Value::Kind::Null)
      return;
    bool other = false;
    std::set<unsigned> found;
    eachArm(*value, [&](const clang::Expr &arm) {
      if (classify(&arm).kind == Value::Kind::Null)
        return;
      const BorrowState borrow = borrowOf(flow, &arm);
      const clang::VarDecl *local = variableOf(arm.IgnoreParenCasts());
      other = other || borrow.ended || borrow.gone ||
              (local != nullptr && borrowLocals.contains(local) &&
               !pathLocals.contains(local));
      bool any = false;
      const auto add = [&](const clang::VarDecl *root) {
        const auto *parameter =
            llvm::dyn_cast_or_null<clang::ParmVarDecl>(root);
        if (parameter != nullptr && !reassigned.contains(parameter) &&
            parameter->getType()->isPointerType() &&
            !parameter->getType()->getPointeeType().isConstQualified()) {
          found.insert(parameter->getFunctionScopeIndex());
          any = true;
          return;
        }
        // (What it was read through is below that, too.)
        other = other || parameter != nullptr || root == nullptr ||
                !pathLocals.contains(root);
      };
      for (const Anchor &anchor : borrow.anchors)
        add(anchor.place.root);
      for (const clang::VarDecl *root : borrow.roots)
        add(root);
      other = other || !any;
    });
    summary->unlent = summary->unlent || other;
    summary->lends.insert(found.begin(), found.end());
  }

  /// The owners in what the function returns: those null on this path.
  void summarize(const std::function<bool(const Place &)> &null,
                 clang::QualType type) {
    std::set<std::vector<const clang::FieldDecl *>> nulls;
    llvm::SmallVector<Place, 8> fields;
    ownerFields(type, Place{}, fields);
    for (const Place &field : fields)
      if (null(field)) {
        std::vector<const clang::FieldDecl *> path;
        for (const std::uintptr_t step : field.path)
          path.push_back(fieldOf(step));
        nulls.insert(std::move(path));
      }
    fields.clear();
    ownerFields(type, Place{}, fields, Members::Any);
    const bool fresh = llvm::all_of(fields, null);
    if (!summary->returned) {
      summary->returned = true;
      summary->fresh = fresh;
      summary->nulls = std::move(nulls);
      return;
    }
    summary->fresh = summary->fresh && fresh;
    std::erase_if(summary->nulls,
                  [&](const auto &path) { return !nulls.contains(path); });
  }

  /// Whether an initializer list gives none of its owners a block.
  [[nodiscard]] bool givesNoOwner(const clang::InitListExpr &list) const {
    return llvm::all_of(list.inits(), [&](const clang::Expr *each) {
      if (const auto *nested = llvm::dyn_cast<clang::InitListExpr>(each))
        return givesNoOwner(*nested);
      return each->getType()->isArithmeticType() ||
             llvm::isa<clang::ImplicitValueInitExpr>(each) ||
             (each->getType()->isPointerType() &&
              classify(each).kind == Value::Kind::Null);
    });
  }

  /// Amendment 102: whether the pointer that is returned is known to be what
  /// one parameter points to, or a block that it leads to through owners.
  void summarizeWithin(const Flow &flow, const clang::Expr *value) {
    if (!value->getType()->isPointerType() ||
        isOwnerType(function.getReturnType()) ||
        classify(value).kind == Value::Kind::Null)
      return;
    const BorrowState borrow = borrowOf(flow, value);
    const clang::VarDecl *root =
        borrow.anchors.empty() ? nullptr : borrow.anchors.front().place.root;
    const auto *parameter = llvm::dyn_cast_or_null<clang::ParmVarDecl>(root);
    const bool known =
        parameter != nullptr && !borrow.assumed && !borrow.ended &&
        !borrow.partly && !borrow.gone && !borrow.isLoose() &&
        !isOwnerType(parameter->getType()) && !reassigned.contains(parameter) &&
        !addressed.contains(parameter) &&
        llvm::all_of(borrow.anchors,
                     [&](const Anchor &anchor) {
                       return anchor.place.root == parameter &&
                              !anchor.place.path.empty() &&
                              anchor.place.path.front() == StepDeref &&
                              throughOwners(anchor.place, /*elements=*/true);
                     }) &&
        llvm::all_of(borrow.roots, [&](const clang::VarDecl *each) {
          return each == parameter && !borrow.isVague(each);
        });
    const unsigned index =
        known ? parameter->getFunctionScopeIndex() : function.getNumParams();
    summary->astray = summary->astray || !known ||
                      (summary->within && *summary->within != index);
    summary->within = index;
  }

  /// A return of an owner, or of a struct that holds some.
  void summarizeReturn(const Flow &flow, const clang::Expr *value) {
    if (summary == nullptr || !emit)
      return;
    summarizeLent(flow, value);
    summarizeWithin(flow, value);
    const Value classified = classify(value);
    const auto none = [](const Place &) { return false; };
    if (isOwnerType(function.getReturnType())) {
      const clang::QualType pointee =
          function.getReturnType()->getPointeeType();
      if (classified.kind == Value::Kind::Null)
        return;
      if (classified.kind == Value::Kind::OwnedCall) {
        std::set<Place> nulls;
        const bool fresh = freshResult(value);
        nullsOf(value, nulls);
        summarize(
            [&](const Place &path) { return fresh || nulls.contains(path); },
            pointee);
        return;
      }
      if (classified.kind != Value::Kind::Load || !classified.place.owner ||
          !classified.place.named) {
        summarize(none, pointee);
        return;
      }
      // (A null owner has no block: this path returns null.)
      if ((stateOf(flow, classified.place.place).bits & StateHolds) == 0)
        return;
      const Place block = classified.place.place.with(StepDeref);
      summarize(
          [&](const Place &path) {
            Place place = block;
            place.path.append(path.path.begin(), path.path.end());
            return stateOf(flow, place).bits == StateNull;
          },
          pointee);
      return;
    }
    if (!value->getType()->isRecordType() || !holdsOwners(value->getType()))
      return;
    const clang::Expr *record = recordValue(value);
    const auto *load = llvm::dyn_cast<clang::CastExpr>(record);
    const Located from =
        load != nullptr ? placeOf(load->getSubExpr()) : Located{};
    if (from.known && from.named) {
      summarize(
          [&](const Place &path) {
            Place place = from.place;
            place.path.append(path.path.begin(), path.path.end());
            return stateOf(flow, place).bits == StateNull;
          },
          value->getType());
      return;
    }
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(record);
        list != nullptr && givesNoOwner(*list)) {
      summarize([](const Place &) { return true; }, value->getType());
      return;
    }
    summarize(none, value->getType());
  }

  /// The value of the place `target` names, as an expression of its own.
  [[nodiscard]] const clang::Expr *loadOf(const clang::Expr *target) {
    const clang::Expr *&load = loads[target];
    if (load == nullptr)
      load = clang::ImplicitCastExpr::Create(
          ast, target->getType().getNonReferenceType().getUnqualifiedType(),
          clang::CK_LValueToRValue,
          // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
          const_cast<clang::Expr *>(target), nullptr, clang::VK_PRValue,
          clang::FPOptionsOverride());
    return load;
  }

  /// Amendment 24: the owner `variable` gave its block to `target`, and
  /// points into what that owns now.
  void lend(Flow &flow, const clang::VarDecl *variable,
            const clang::Expr *target) {
    if (variable == nullptr || addressed.contains(variable))
      return;
    const Located destination = placeOf(target);
    // Amendment 120: `old->prev->next = r;`, or `r->prev->next = r;`: the owner
    // is reached through a reference, and `old` leaves the list.
    if (destination.known && destination.barrier == Barrier::Reference &&
        replacing.linkOf(variable) != nullptr) {
      BorrowState elsewhere;
      elsewhere.loose = true;
      flow.borrows[variable] = std::move(elsewhere);
      return;
    }
    if (!destination.known || destination.place.root == variable)
      return;
    BorrowState borrow = borrowOf(flow, loadOf(target), *variable);
    if (borrow.anchors.empty() && borrow.roots.empty())
      return;
    if (regained.contains(variable))
      borrow.slot = slotOf(classify(loadOf(target)), target, *variable);
    flow.borrows[variable] = std::move(borrow);
  }

  /// `if (a[i] == x) { free(x); …`: null in the place that owns the block, by
  /// what `compared` found, before `source` gives it up.
  [[nodiscard]] std::optional<Want> comparedWant(const clang::Expr *slot,
                                                 const clang::Stmt *compared,
                                                 const clang::Expr *source) {
    const auto *equality =
        llvm::dyn_cast_or_null<clang::BinaryOperator>(compared);
    const auto [compound, statement] = statementOf(source);
    if (fixes == nullptr || !emit || equality == nullptr ||
        !equality->isEqualityOp() || compound == nullptr ||
        whereEqual(*equality) != compound || slot->HasSideEffects(ast))
      return std::nullopt;
    for (const clang::Stmt *each : compound->body()) {
      if (each == statement)
        break;
      if (!keepsAway(each, slot))
        return std::nullopt;
    }
    const std::string clear = cat(text(slot), " = NULL;");
    Want wanted;
    wanted.kind = Want::Kind::Write;
    wanted.level = "certain";
    wanted.aspect = "slot";
    wanted.fact = cat("taken out ", text(slot));
    wanted.description =
        cat("write '", clear, "' before '", text(source), "' is given up");
    if (!insertBefore(wanted, *statement, "", clear))
      return std::nullopt;
    return wanted;
  }

  /// An owner that was moved into a place, and is a borrow of it, is given
  /// up again: `l->head = n; free(n);`; to `destination`, if a place takes it.
  bool movedBefore(const Flow &flow, const Value &value,
                   const clang::Expr *source,
                   const std::string &destination = {}) {
    if (value.kind != Value::Kind::Load || !value.place.place.path.empty() ||
        !lent(value.place.place.root))
      return false;
    const OwnerState state = stateOf(flow, value.place.place);
    if (const clang::Expr *slot =
            state.how == How::Lent ? lentFrom(state.cause) : nullptr) {
      const std::string name = text(slot);
      const Value given = classify(slot);
      if (given.kind != Value::Kind::Load || !given.place.owner) {
        error(source->getExprLoc(), rule::OwnerSource,
              "'" + text(source) + "' is given up and only borrows '" + name +
                  "'",
              locationOf(state.cause),
              "it is given a pointer that owns no block here");
        return true;
      }
      const auto borrow = flow.borrows.find(value.place.place.root);
      const clang::CallExpr *called =
          borrow == flow.borrows.end() ? nullptr : borrow->second.between;
      error(source->getExprLoc(), rule::OwnerMoved,
            "'" + text(source) + "' is given up while '" + name +
                "' still owns its block",
            locationOf(state.cause),
            called != nullptr
                ? "read here, and the call to '" + text(called->getCallee()) +
                      "' since then may change '" + name +
                      "': call it before '" + text(source) +
                      "' is read, so that nothing is called until '" + name +
                      "' is assigned"
                : "read here: '" + text(source) +
                      "' borrows the block until '" + name +
                      "' is assigned; assign it before this ('" + name +
                      " = NULL;', or what takes its place)",
            called != nullptr ? std::nullopt
                              : comparedWant(slot, state.cause, source));
      return true;
    }
    error(source->getExprLoc(), rule::OwnerMoved,
          "'" + text(source) + "' is given up again after it was " +
              described(state.how, state.cause),
          locationOf(state.cause),
          "moved here: that place owns the block now, and '" + text(source) +
              "' only points to it" +
              // (The end of a list, which the last link owns.)
              (state.how == How::Stored && destination.starts_with('\'')
                   ? "; if " + destination +
                         " is a second way to the block, declare it without "
                         "WEAVEC_OWNED"
                   : std::string()),
          returnedAgain(source));
    return true;
  }

  /// RFC 0061 amendment 21: `append(parent, b); return b;`, in a function
  /// whose result is an owner: it returns no block that its caller releases,
  /// so that an annotation the fixer wrote on the result is taken out.
  [[nodiscard]] std::optional<Want>
  returnedAgain(const clang::Expr *source) const {
    const clang::Stmt *parent = parents.getParentIgnoreParenCasts(source);
    if (fixes == nullptr || !emit ||
        !llvm::isa_and_nonnull<clang::ReturnStmt>(parent))
      return std::nullopt;
    return Want{
        .kind = Want::Kind::Subject, .declaration = &function, .subjects = {}};
  }

  /// What `by`, which gives one local a value, reads.
  [[nodiscard]] const clang::Expr *lentFrom(const clang::Stmt *by) const {
    if (const auto *declaration = llvm::dyn_cast_or_null<clang::DeclStmt>(by))
      return declaration->isSingleDecl()
                 ? llvm::cast<clang::VarDecl>(declaration->getSingleDecl())
                       ->getInit()
                 : nullptr;
    const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(by);
    // (Amendment 130: what a comparison found it to be.)
    if (const auto same = equalities.find(assign);
        assign != nullptr && same != equalities.end())
      return same->second.slot;
    return assign == nullptr ? nullptr : assign->getRHS();
  }

  /// Amendment 31: whether a statement after `by`, in the block it is in,
  /// assigns `slot`.
  [[nodiscard]] bool assignedLater(const clang::Expr *slot,
                                   const clang::Stmt *by) const {
    const auto [compound, statement] = statementOf(by);
    if (compound == nullptr)
      return false;
    bool found = false;
    for (const clang::Stmt *next : llvm::make_range(
             llvm::find(compound->body(), statement), compound->body_end()))
      forEachStatement(next, [&](const clang::Stmt *each) {
        const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
        found = found || (next != statement && assign != nullptr &&
                          assign->getOpcode() == clang::BO_Assign &&
                          sameSlot(slot, assign->getLHS()));
      });
    return found;
  }

  /// Amendment 136: `root = a[0]; last = a[n - 1]; a[0] = last; n--;`: the
  /// assignment after `by`, which read `slot` into a local, that puts its
  /// block in the place of one that the function took out: the compiler clears
  /// `slot` after it. The two may be one element.
  [[nodiscard]] const clang::BinaryOperator *
  clearedLater(const clang::Expr *slot, const clang::Stmt *by) {
    const auto [compound, statement] = statementOf(by);
    const auto *given =
        llvm::dyn_cast_or_null<clang::BinaryOperator>(movedOn(slot, by));
    if (given == nullptr || !slot->getType()->isPointerType() ||
        variableOf(given->getRHS()->IgnoreParenCasts()) == nullptr ||
        !clearedTaken(slot, by))
      return nullptr;
    // (Nothing may jump to what is in between.)
    bool passed = false;
    for (const clang::Stmt *each : compound->body()) {
      if (each == given)
        break;
      passed = passed || each == statement;
      bool jumps = false;
      if (passed)
        forEachStatement(each, [&](const clang::Stmt *part) {
          jumps = jumps || llvm::isa<clang::LabelStmt, clang::SwitchCase>(part);
        });
      if (jumps)
        return nullptr;
    }
    const clang::Expr *to = elementOf(given->getLHS());
    bool taken = false;
    forEachStatement(compound, [&](const clang::Stmt *each) {
      const auto *load = llvm::dyn_cast<clang::CastExpr>(each);
      taken = taken || (load != nullptr &&
                        load->getCastKind() == clang::CK_LValueToRValue &&
                        load->getSubExpr() != slot &&
                        sources.isBeforeInTranslationUnit(
                            each->getBeginLoc(), given->getBeginLoc()) &&
                        sameSlot(load->getSubExpr(), to));
    });
    return taken ? given : nullptr;
  }

  /// Amendment 31: `T *WEAVEC_OWNED e = *p;`, where a later statement assigns
  /// `*p`: until then the slot owns the block and `e` borrows it.
  bool takeLater(Flow &flow, const Located &destination, const Value &value,
                 const clang::Expr *target, const clang::Expr *source,
                 const clang::Stmt *by, bool drop) {
    if (!destination.named || !destination.place.path.empty() ||
        value.kind != Value::Kind::Load || !value.place.owner ||
        value.place.named || value.place.barrier != Barrier::None ||
        lentFrom(by) == nullptr)
      return false;
    const clang::VarDecl *variable = destination.place.root;
    const clang::Expr *slot = stripCasts(source);
    // (A local that gives the block up before then, amendment 38, has it at
    // once: the slot is what is wrong.)
    if (addressed.contains(variable) || assignedNext(slot, by) ||
        (!assignedLater(slot, by) && clearedLater(slot, by) == nullptr) ||
        (!isOwnerType(variable->getType()) && !foundLocals.contains(variable)))
      return false;
    BorrowState borrow = borrowOf(flow, source, *variable);
    borrow.slot = slotOf(value, source, *variable);
    if (!borrow.slot || borrow.ended)
      return false;
    if (drop)
      dropCheck(flow, destination.place, target, "is assigned over");
    eraseBelow(flow, destination.place);
    endBelow(flow, destination.place, How::Replaced, by);
    flow.owners[destination.place] = OwnerState{
        .bits = StateMoved, .how = How::Lent, .cause = by, .since = by};
    flow.borrows[variable] = std::move(borrow);
    return true;
  }

  /// Amendment 32: an owner local with no annotation is given a pointer that
  /// owns nothing: it borrows until it is given a block.
  bool lendLocal(Flow &flow, const Located &destination, const Value &value,
                 const clang::Expr *target, const clang::Expr *source,
                 const clang::Stmt *by, bool drop) {
    if (!destination.named || !destination.place.path.empty())
      return false;
    const clang::VarDecl *variable = destination.place.root;
    const bool started =
        foundLocals.contains(variable) || unlinked.contains(variable);
    // (`e = next;` once `e` had its block: the block of another local.)
    if (started && value.kind == Value::Kind::Load && value.place.owner &&
        value.place.named && value.place.place.path.empty() &&
        tookBefore(*variable, by))
      return false;
    const bool borrowed =
        started ? value.kind != Value::Kind::OwnedCall &&
                      value.kind != Value::Kind::Null
                : (value.kind == Value::Kind::Load && !value.place.owner) ||
                      (value.kind == Value::Kind::Other &&
                       llvm::isa<clang::CallExpr>(stripCasts(source)));
    if (!borrowed ||
        (!ownerLocals.contains(variable) && !unlinked.contains(variable)) ||
        (isOwnerType(variable->getType()) && !started) ||
        addressed.contains(variable))
      return false;
    BorrowState borrow = borrowOf(flow, source, *variable);
    borrow.slot = slotOf(value, source, *variable);
    borrow.behind = behindOf(flow, *variable, borrow, source);
    if (drop && (stateOf(flow, destination.place).bits &
                 (StateHolds | StatePending)) != 0) {
      dropCheck(flow, destination.place, target, "is assigned over");
      endBelow(flow, destination.place, How::Replaced, by);
    }
    eraseBelow(flow, destination.place);
    flow.owners[destination.place] = OwnerState{
        .bits = StateMoved, .how = How::Lent, .cause = by, .since = by};
    flow.borrows[variable] = std::move(borrow);
    // Amendment 120: `old = *at;`: nothing below `old` holds what `at` points
    // to. (`forgetHolder` ran before the store.)
    if (const auto *slot = llvm::dyn_cast<clang::UnaryOperator>(
            stripLoad(source)->IgnoreParens());
        slot != nullptr && slot->getOpcode() == clang::UO_Deref &&
        value.kind == Value::Kind::Load && value.place.owner)
      if (const clang::VarDecl *at =
              variableOf(slot->getSubExpr()->IgnoreParenImpCasts());
          at != nullptr && at != variable && at->hasLocalStorage() &&
          !addressed.contains(at))
        flow.holders[variable] = at;
    return true;
  }

  /// The place of `lvalue` as it is written: `*p`, wherever `p` points.
  [[nodiscard]] Place writtenPlace(const clang::Expr *lvalue) const {
    const Flow *flow = std::exchange(here, nullptr);
    const Located located = placeOf(lvalue);
    here = flow;
    return located.known ? located.place : Place{};
  }

  /// Amendment 34: the place that owns the block `value` reads, if a later
  /// assignment written the same way assigns the same place.
  [[nodiscard]] std::optional<Slot> slotOf(const Value &value,
                                           const clang::Expr *source,
                                           const clang::VarDecl &into) const {
    // (`n = next;`, where `next` borrows the block of a place.)
    if (value.kind == Value::Kind::Load && !value.place.owner &&
        value.place.place.path.empty() && here != nullptr) {
      const auto borrow = here->borrows.find(value.place.place.root);
      if (borrow == here->borrows.end() || borrow->second.ended ||
          !borrow->second.slot || borrow->second.slot->place.root == &into)
        return std::nullopt;
      return borrow->second.slot;
    }
    if (value.kind != Value::Kind::Load || !value.place.owner ||
        (value.place.barrier != Barrier::None &&
         value.place.barrier != Barrier::Reference))
      return std::nullopt;
    const clang::Expr *written = stripLoad(source);
    const Place place = writtenPlace(written);
    const bool own = value.place.barrier == Barrier::None;
    if (place.root == nullptr || place.root == &into)
      return std::nullopt;
    // A global, or a member or an element of one (what is below it is read
    // in place: `Barrier::Global`).
    // (Of a local whose address a call has, too: until the next call.)
    const bool global = place.root->hasGlobalStorage();
    const bool elements = llvm::is_contained(place.path, StepIndex);
    if (global && !own)
      return std::nullopt;
    if (global ? !elements : throughOwners(place, false, /*known=*/false))
      return Slot{.place = place, .apart = own};
    if (!elements || (!global && !throughOwners(place, true)) ||
        !steady(written, source, into))
      return std::nullopt;
    return Slot{.place = place, .written = written, .apart = own};
  }

  /// The statement that ends what the local `into`, read from `lvalue` in
  /// `from`, borrows: the next one of the block that assigns `lvalue`, or, if
  /// none does, the next that gives `into` up. Null where neither is a
  /// statement of its own.
  [[nodiscard]] const clang::Stmt *
  borrowedUntil(const clang::CompoundStmt &compound, const clang::Stmt *from,
                const clang::Expr *lvalue, const clang::VarDecl &into) const {
    const clang::Stmt *given = nullptr;
    const auto *it = llvm::find(compound.body(), from);
    if (it == compound.body_end())
      return nullptr;
    for (++it; it != compound.body_end(); ++it) {
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(*it);
      if (assign == nullptr || assign->getOpcode() != clang::BO_Assign)
        continue;
      if (sameSlot(lvalue, assign->getLHS()))
        return assign;
      if (given == nullptr && isOwnerType(assign->getLHS()->getType()) &&
          reads(assign->getRHS(), into))
        given = assign;
    }
    return given;
  }

  /// What runs only where `equality` found its operands equal: the branch of
  /// `if (i < n && a[i] == p)`. Null if that is not one statement.
  [[nodiscard]] const clang::Stmt *
  whereEqual(const clang::BinaryOperator &equality) const {
    const clang::Stmt *current = &equality;
    const clang::Stmt *parent = parents.getParent(current);
    while (llvm::isa_and_nonnull<clang::ParenExpr, clang::CastExpr>(parent) ||
           (llvm::isa_and_nonnull<clang::BinaryOperator>(parent) &&
            llvm::cast<clang::BinaryOperator>(parent)->getOpcode() ==
                clang::BO_LAnd)) {
      current = parent;
      parent = parents.getParent(current);
    }
    const auto *branch = llvm::dyn_cast_or_null<clang::IfStmt>(parent);
    return branch != nullptr && branch->getCond() == current &&
                   equality.getOpcode() == clang::BO_EQ
               ? branch->getThen()
               : nullptr;
  }

  /// Whether `lvalue` changes nothing but the index it lowers, `a[--n]`, and
  /// `statement` nothing else.
  [[nodiscard]] static bool onlyLowers(const clang::Expr *lvalue,
                                       const clang::Stmt *statement) {
    unsigned lowered = 0;
    unsigned changes = 0;
    const auto count = [&](const clang::Stmt *in, unsigned &into, bool all) {
      forEachStatement(in, [&](const clang::Stmt *each) {
        const auto *step = llvm::dyn_cast<clang::UnaryOperator>(each);
        const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(each);
        if (step != nullptr && (all ? step->isIncrementDecrementOp()
                                    : step->getOpcode() == clang::UO_PreDec))
          ++into;
        if (all && llvm::isa<clang::CallExpr>(each))
          ++into;
        if (all && binary != nullptr && binary->isAssignmentOp() &&
            binary != statement)
          ++into;
      });
    };
    count(lvalue, lowered, false);
    count(statement, changes, true);
    return lowered == 1 && changes == 1;
  }

  /// Whether `lvalue`, an element of an array, names the same one in the
  /// block that `by` is in for as long as the local `into`, which `by` reads
  /// it into, borrows it: nothing there changes a variable or a member that
  /// it reads.
  [[nodiscard]] bool steady(const clang::Expr *lvalue, const clang::Stmt *by,
                            const clang::VarDecl &into) const {
    const auto [compound, statement] = statementOf(by);
    // (`a[--n]` is `a[n]` from there on.)
    const bool steps =
        lvalue->HasSideEffects(ast) && onlyLowers(lvalue, statement);
    if (compound == nullptr || (lvalue->HasSideEffects(ast) && !steps))
      return false;
    llvm::DenseSet<const clang::ValueDecl *> names;
    bool plain = true;
    // (A number in memory, which another name may change.)
    bool number = false;
    forEachStatement(lvalue, [&](const clang::Stmt *each) {
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(each)) {
        const auto *variable = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
        if (llvm::isa<clang::EnumConstantDecl>(named->getDecl()))
          return;
        // (A global array; an index that is one may change with any call.)
        plain = plain && variable != nullptr &&
                (variable->hasLocalStorage()
                     ? !addressed.contains(variable)
                     : variable->getType()->isArrayType() ||
                           variable->getType()->isRecordType() ||
                           variable->getType().isConstQualified());
        names.insert(named->getDecl());
        return;
      }
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(each))
        names.insert(member->getMemberDecl());
      const auto *load = llvm::dyn_cast<clang::CastExpr>(each);
      number = number || (load != nullptr &&
                          load->getCastKind() == clang::CK_LValueToRValue &&
                          load->getType()->isArithmeticType() &&
                          variableOf(load->getSubExpr()) == nullptr);
    });
    if (!plain)
      return false;
    const auto changes = [&](const clang::Expr *target) {
      target = target->IgnoreParenImpCasts();
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(target))
        return names.contains(named->getDecl());
      // (The element itself is not one that its own place reads.)
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(target))
        return names.contains(member->getMemberDecl());
      return number && !target->getType()->isPointerType();
    };
    const auto keeps = [&](const clang::Stmt *part) {
      forEachStatement(part, [&](const clang::Stmt *each) {
        if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
            assign != nullptr && assign->isAssignmentOp())
          plain = plain && !changes(assign->getLHS()) &&
                  !assign->getLHS()->getType()->isRecordType();
        if (const auto *step = llvm::dyn_cast<clang::UnaryOperator>(each);
            step != nullptr && step->isIncrementDecrementOp())
          plain = plain && !changes(step->getSubExpr());
        // (A call may change a number that an argument points to.)
        if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
            call != nullptr && number)
          for (unsigned i = 0; i < call->getNumArgs(); ++i) {
            clang::QualType type = parameterType(*call, i);
            if (type.isNull())
              type = call->getArg(i)->getType();
            if (type->isPointerType() &&
                !type->getPointeeType().isConstQualified() &&
                !type->getPointeeType()->isFunctionType() &&
                !type->getPointeeType()->isAnyCharacterType() &&
                (!type->getPointeeType()->isRecordType() ||
                 rowOf(*call).entry == nullptr) &&
                effectOf(*call, i) == Effect::Borrow)
              plain = false;
          }
      });
    };
    // (Amendment 130: found by a comparison, it borrows what the place owns
    // from there on: a step around the loop comes after.)
    if (const auto same = llvm::find_if(
            equalities,
            [&](const auto &each) { return each.second.slot == by; });
        !number && same != equalities.end())
      if (const clang::Stmt *branch = whereEqual(*same->first)) {
        keeps(branch);
        return plain;
      }
    const clang::Stmt *end = borrowedUntil(*compound, statement, lvalue, into);
    if (end == nullptr) {
      keeps(compound);
      return plain;
    }
    for (const auto *it = llvm::find(compound->body(), statement);
         it != compound->body_end(); ++it) {
      if (!steps || *it != statement)
        keeps(*it);
      if (*it == end)
        break;
    }
    return plain;
  }

  /// Whether other code can change the place: one of a global, or of a local
  /// whose address was taken (`queue_init(&q);`).
  [[nodiscard]] bool outside(const Place &place) const {
    return place.root != nullptr &&
           (place.root->hasGlobalStorage() || addressed.contains(place.root));
  }

  /// The local that `address` points into: `&s`, `&s.text`, `items` for an
  /// array that is not indexed there.
  [[nodiscard]] const clang::VarDecl *
  pointedInto(const clang::Expr &address) const {
    const clang::Expr *at = nullptr;
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(&address);
        unary != nullptr && unary->getOpcode() == clang::UO_AddrOf)
      at = unary->getSubExpr();
    else if (const auto *decayed =
                 llvm::dyn_cast<clang::ImplicitCastExpr>(&address);
             decayed != nullptr &&
             decayed->getCastKind() == clang::CK_ArrayToPointerDecay &&
             !llvm::isa_and_nonnull<clang::ArraySubscriptExpr>(
                 parents.getParentIgnoreParens(&address)))
      at = decayed->getSubExpr();
    while (at != nullptr) {
      at = at->IgnoreParenImpCasts();
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(at))
        at = member->isArrow() ? nullptr : member->getBase();
      else if (const auto *element =
                   llvm::dyn_cast<clang::ArraySubscriptExpr>(at))
        at = element->getBase()->IgnoreParenImpCasts()->getType()->isArrayType()
                 ? element->getBase()
                 : nullptr;
      else
        break;
    }
    const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(at);
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    return variable != nullptr && variable->hasLocalStorage() ? variable
                                                              : nullptr;
  }

  /// Whether an address (`&s`) is only an argument of a call that neither
  /// keeps it nor returns a pointer, which may lead into it.
  [[nodiscard]] bool lentForCall(const clang::Expr &address) const {
    const clang::Stmt *given = &address;
    const clang::Stmt *parent = parents.getParent(given);
    while (llvm::isa_and_nonnull<clang::CastExpr, clang::ParenExpr>(parent)) {
      given = parent;
      parent = parents.getParent(given);
    }
    const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(parent);
    if (call == nullptr || call->getType()->isPointerType() ||
        call->getType()->isRecordType())
      return false;
    for (unsigned i = 0; i < call->getNumArgs(); ++i) {
      if (call->getArg(i) != given)
        continue;
      const clang::QualType type = parameterType(*call, i);
      if (type.isNull() || !type->isPointerType() || isOwnerType(type) ||
          hasAnnotation(annotationsOf(type, ast), EscapesAnnotation))
        return false;
      const core::LibraryMatch row = rowOf(*call);
      if (row.entry == nullptr)
        return true;
      const int at = row.rowArgument(i);
      const core::LibraryParam *param =
          at < 0 ? nullptr : row.entry->param(static_cast<unsigned>(at));
      return param != nullptr && !param->kept;
    }
    return false;
  }

  /// Whether an assignment to `target` is one of what `slot` says.
  [[nodiscard]] bool sameAs(const Slot &slot, const clang::Expr *target) const {
    return slot.place == writtenPlace(target) &&
           (slot.written == nullptr || sameSlot(slot.written, target));
  }

  /// Amendment 34: what is known of `variable`, given `source`, and the local
  /// one node behind it.
  [[nodiscard]] Behind behindOf(const Flow &flow,
                                const clang::VarDecl &variable,
                                const BorrowState &borrow,
                                const clang::Expr *source) const {
    const auto trail = trails.find(&variable);
    if (trail == trails.end())
      return {};
    if (linkOf(source, variable) == trail->second.link) {
      const auto before = flow.borrows.find(&variable);
      if (before == flow.borrows.end() || !before->second.behind.same ||
          before->second.ended)
        return {};
      return {.first = Behind::Part::Never,
              .head = {},
              .later = Behind::Part::Holds};
    }
    if (!borrow.slot || !flow.nulls.contains(trail->second.prior))
      return {};
    return {.first = Behind::Part::Holds,
            .head = *borrow.slot,
            .later = Behind::Part::Never};
  }

  /// Amendment 133: finds `pairs`: `parent = at;`, where `at` goes on through
  /// a member of what it points to.
  void findPairs(const clang::Stmt *body) {
    std::set<std::pair<const clang::VarDecl *, const clang::VarDecl *>> given;
    llvm::DenseSet<const clang::VarDecl *> steps;
    forEachStatement(body, [&](const clang::Stmt *each) {
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
      if (assign == nullptr || assign->getOpcode() != clang::BO_Assign)
        return;
      const clang::VarDecl *to = localOf(assign->getLHS());
      if (to == nullptr || !to->getType()->isPointerType() ||
          addressed.contains(to))
        return;
      const clang::VarDecl *from =
          localOf(assign->getRHS()->IgnoreParenImpCasts());
      if (from != nullptr && from != to && !addressed.contains(from))
        given.emplace(to, from);
      else if (from == nullptr && mentions(assign->getRHS(), *to))
        steps.insert(to);
    });
    for (const auto &[behind, walker] : given)
      if (steps.contains(walker)) {
        pairs.emplace(behind, walker);
        priors.insert(behind);
        priors.insert(walker);
      }
  }

  /// Whether `value` reads through `one` or `other` wherever it is evaluated:
  /// that is not null then.
  [[nodiscard]] static bool readsThrough(const clang::Expr *value,
                                         const clang::VarDecl *one,
                                         const clang::VarDecl *other) {
    const clang::Expr *e = value->IgnoreParenCasts();
    const auto within = [&](const clang::Expr *part) {
      return readsThrough(part, one, other);
    };
    const auto points = [&](const clang::Expr *pointer) {
      const clang::VarDecl *variable = variableOf(pointer->IgnoreParenCasts());
      return (variable != nullptr && (variable == one || variable == other)) ||
             within(pointer);
    };
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
      return member->isArrow() ? points(member->getBase())
                               : within(member->getBase());
    if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
      return element->getBase()->IgnoreParenImpCasts()->getType()->isArrayType()
                 ? within(element->getBase())
                 : points(element->getBase());
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e))
      return unary->getOpcode() == clang::UO_Deref
                 ? points(unary->getSubExpr())
                 : unary->getOpcode() != clang::UO_AddrOf &&
                       within(unary->getSubExpr());
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e))
      return within(binary->getLHS()) ||
             (!binary->isLogicalOp() && within(binary->getRHS()));
    if (const auto *choice = llvm::dyn_cast<clang::ConditionalOperator>(e))
      return within(choice->getCond()) ||
             (within(choice->getTrueExpr()) && within(choice->getFalseExpr()));
    return false;
  }

  /// Amendment 133: the local `variable` was given `value` (null: another).
  void noteWalk(Flow &flow, const clang::VarDecl *variable,
                const clang::Expr *value) const {
    std::erase_if(flow.walks, [&](const auto &each) {
      return each.second.head.root == variable;
    });
    if (!priors.contains(variable))
      return;
    const auto begin = [&](const auto &pair) {
      const auto copy = flow.copies.find(pair.second);
      if (copy != flow.copies.end() && copy->second.root != variable &&
          flow.nulls.contains(pair.first))
        flow.walks[pair] = {.head = copy->second};
    };
    for (const auto &pair : pairs) {
      const auto known = flow.walks.find(pair);
      if (pair.first == variable) {
        if (known != flow.walks.end() && !known->second.ended &&
            value != nullptr &&
            variableOf(value->IgnoreParenCasts()) == pair.second) {
          known->second.same = true;
          continue;
        }
        flow.walks.erase(pair);
        begin(pair);
      } else if (pair.second == variable &&
                 (known == flow.walks.end() || !known->second.ended)) {
        // (`parent` is not null once `at` is read from what it points to.)
        if (known != flow.walks.end() && known->second.same &&
            value != nullptr && readsThrough(value, pair.first, pair.second)) {
          known->second.same = false;
          continue;
        }
        flow.walks.erase(pair);
        begin(pair);
      }
    }
  }

  /// `target`, in memory, was given another value: `head` may have been, if it
  /// is not another member.
  void forgetWalks(Flow &flow, const clang::Expr *target) const {
    const clang::Expr *at = target->IgnoreParenCasts();
    if (const clang::VarDecl *variable = variableOf(at);
        variable != nullptr && variable->hasLocalStorage() &&
        !addressed.contains(variable))
      return;
    const clang::QualType type = at->getType();
    if (type->isArithmeticType() || type->isEnumeralType())
      return;
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(at);
    const auto *field =
        member == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    const bool plain = field != nullptr && type->isPointerType() &&
                       !field->getParent()->isUnion();
    std::erase_if(flow.walks, [&](const auto &each) {
      const Place &head = each.second.head;
      const clang::FieldDecl *last = head.path.empty() ||
                                             head.path.back() == StepDeref ||
                                             head.path.back() == StepIndex
                                         ? nullptr
                                         : fieldOf(head.path.back());
      return !plain ||
             (last == nullptr ? !head.path.empty()
                              : last == field || last->getParent()->isUnion());
    });
  }

  /// Where the one behind is null, and the walker is, so is what it began at.
  void refineWalks(Flow &flow) {
    for (auto &[pair, walk] : flow.walks) {
      walk.ended =
          walk.ended || (!walk.same && flow.nulls.contains(pair.second));
      if (!walk.ended || !flow.nulls.contains(pair.first))
        continue;
      const OwnerState state = stateOf(flow, walk.head);
      if ((state.bits & (StateMoved | StatePending | StateInside)) != 0)
        continue;
      if (state.bits == StateHolds)
        infeasible = true;
      flow.owners[walk.head] = OwnerState{.bits = StateNull};
      eraseBelow(flow, walk.head);
    }
  }

  /// The same where `variable`, which may be the one behind, is given
  /// `source`.
  void notePrior(Flow &flow, const clang::VarDecl *variable,
                 const clang::Expr *source) {
    if (!priors.contains(variable) || addressed.contains(variable))
      return;
    const bool null =
        source != nullptr && classify(source).kind == Value::Kind::Null;
    if (null)
      flow.nulls.insert(variable);
    else
      flow.nulls.erase(variable);
    for (const auto &[current, trail] : trails) {
      const auto borrow = flow.borrows.find(current);
      if (trail.prior != variable || borrow == flow.borrows.end())
        continue;
      Behind &behind = borrow->second.behind;
      behind = {};
      if (null && borrow->second.slot)
        behind = {.first = Behind::Part::Holds,
                  .head = *borrow->second.slot,
                  .later = Behind::Part::Never};
      else if (source != nullptr && readsOrGives(source, *current))
        behind = {.first = borrow->second.slot ? Behind::Part::Holds
                                               : Behind::Part::Unknown,
                  .head = borrow->second.slot.value_or(Slot{}),
                  .later = borrow->second.slot ? Behind::Part::Never
                                               : Behind::Part::Unknown,
                  .same = true,
                  .start = borrow->second.slot.has_value()};
    }
  }

  /// `cur`, or `cur = l->head`.
  [[nodiscard]] static bool readsOrGives(const clang::Expr *value,
                                         const clang::VarDecl &variable) {
    const auto *assign =
        llvm::dyn_cast<clang::BinaryOperator>(value->IgnoreParenCasts());
    return reads(value, variable) ||
           (assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
            variableOf(assign->getLHS()) == &variable);
  }

  /// Amendment 110: `cur == l->head`: it is the first, or one is before it.
  void refineFirst(Flow &flow, const clang::Expr *node, const clang::Expr *slot,
                   bool equal) const {
    const clang::VarDecl *current = variableOf(stripLoad(node));
    const auto borrow =
        current == nullptr ? flow.borrows.end() : flow.borrows.find(current);
    if (borrow == flow.borrows.end() || !trails.contains(current) ||
        borrow->second.behind.first != Behind::Part::Holds ||
        !sameAs(borrow->second.behind.head, stripLoad(slot)))
      return;
    if (equal) {
      borrow->second.slot = borrow->second.behind.head;
      borrow->second.behind = {};
    } else {
      borrow->second.behind.first = Behind::Part::Never;
      borrow->second.behind.head = {};
      borrow->second.behind.start = false;
    }
  }

  /// The block of a place was given to something else: no local takes it when
  /// the place is assigned.
  void loosen(Flow &flow, const Place &place) const {
    // What a local owner holds is no part of what others own.
    const auto holder = flow.owners.find(Place{.root = place.root});
    const bool apart = holder != flow.owners.end() &&
                       (holder->second.bits & StateHolds) != 0 &&
                       (holder->second.bits & StateMoved) == 0;
    eachBorrow(flow, [&](const clang::VarDecl *variable, const Place *view,
                         BorrowState &borrow) {
      if (borrow.slot && place.covers(borrow.slot->place))
        borrow.slot.reset();
      if (borrow.behind == Behind{})
        return;
      const auto trail = view != nullptr ? trails.end() : trails.find(variable);
      const bool link =
          trail != trails.end() && !place.path.empty() &&
          fieldOf(place.path.back()) == trail->second.link &&
          !(apart && llvm::none_of(borrow.anchors, [&](const Anchor &anchor) {
              return anchor.place.root == place.root;
            }));
      if (link || place.covers(borrow.behind.head.place))
        borrow.behind = {};
    });
  }

  /// The local that borrows the block that the place `target` owns; no
  /// `target`: that `place`, which has no element in it, owns.
  [[nodiscard]] const clang::VarDecl *
  borrowerOf(const Flow &flow, const clang::Expr *target,
             const Place *place = nullptr) const {
    const clang::VarDecl *found = nullptr;
    for (const auto &[variable, borrow] : flow.borrows) {
      const auto state = flow.owners.find(Place{.root = variable});
      // (Amendment 101: or it owns what it holds, and the place is null.)
      const bool elseNull = borrow.partly && borrow.elseNull && !borrow.given;
      if (borrow.ended || borrow.gone || (borrow.partly && !elseNull) ||
          (!ownerLocals.contains(variable) && !unlinked.contains(variable)) ||
          state == flow.owners.end() || state->second.bits == 0 ||
          (state->second.bits & StatePending) != 0 ||
          (!elseNull && (state->second.bits & StateHolds) != 0))
        continue;
      bool owns =
          borrow.slot && (target == nullptr ? borrow.slot->place == *place
                                            : sameAs(*borrow.slot, target));
      if (const auto trail = trails.find(variable);
          trail != trails.end() && !elseNull && target != nullptr) {
        const Behind &behind = borrow.behind;
        owns = owns ||
               (behind.later == Behind::Part::Holds && !behind.start &&
                linkOf(target, *trail->second.prior) == trail->second.link) ||
               (behind.first == Behind::Part::Holds &&
                flow.nulls.contains(trail->second.prior) &&
                sameAs(behind.head, target));
      }
      if (owns)
        found = variable;
    }
    return found;
  }

  /// Amendment 70: the node that the assignment `by`, `l->head = n->next;`,
  /// takes out of `destination`, of which the function does not know what it
  /// owns: the compiler compares the two.
  [[nodiscard]] const clang::VarDecl *takenOut(const Flow &flow,
                                               const Located &destination,
                                               const clang::Stmt *by) const {
    const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(by);
    const clang::MemberExpr *link =
        assign == nullptr ? nullptr : unlinkedBy(*assign, replacing, ast);
    if (link == nullptr || !destination.owner)
      return nullptr;
    // (`next = n->next; … l->head = next;`: given no other value since.)
    if (const clang::VarDecl *next =
            variableOf(assign->getRHS()->IgnoreParenCasts());
        next != nullptr && storedLocals.contains(next))
      return nullptr;
    const auto *node = llvm::cast<clang::VarDecl>(
        llvm::cast<clang::DeclRefExpr>(link->getBase()->IgnoreParenImpCasts())
            ->getDecl());
    if (!unlinked.contains(node) || trails.contains(node))
      return nullptr;
    // (It has a block already, or it is known where it is.)
    if (const auto state = flow.owners.find(Place{.root = node});
        state != flow.owners.end() &&
        (!lent(node) || state->second.how != How::Lent))
      return nullptr;
    if (const auto borrow = flow.borrows.find(node);
        borrow != flow.borrows.end() &&
        (borrow->second.ended || borrow->second.given || borrow->second.gone ||
         borrow->second.slot))
      return nullptr;
    if (destination.named) {
      const unsigned bits = stateOf(flow, destination.place).bits;
      if ((bits & (StateMoved | StatePending)) != 0 || bits == StateNull)
        return nullptr;
    }
    return node;
  }

  /// Amendments 31 and 34: the local owner that borrows the block of the slot
  /// `destination`, which `source` is assigned to: it owns the block now, and
  /// `source` is read from it (`*p = e->next;`). No `source`: the statement
  /// after `by` assigns the slot.
  void takeBack(Flow &flow, const Located &destination,
                const clang::Expr *target, const clang::Expr *source,
                const clang::Stmt *by) {
    if (!destination.known)
      return;
    const bool referred = destination.barrier == Barrier::Reference;
    const clang::VarDecl *taker =
        destination.barrier == Barrier::None || referred
            ? borrowerOf(flow, target)
            : nullptr;
    // (A slot of what a reference points to is a borrower's own alone.)
    if (taker != nullptr && flow.borrows[taker].slot &&
        flow.borrows[taker].slot->apart == referred)
      taker = nullptr;
    if (taker == nullptr) {
      taker = takenOut(flow, destination, by);
      if (taker == nullptr)
        return;
      endNodes(flow, taker->getType(), taker, How::Replaced, by);
      if (emit && summary == nullptr)
        unit.unlinks.push_back(llvm::cast<clang::BinaryOperator>(by));
    }
    takeInto(flow, destination, taker, source, by);
  }

  /// Amendment 130: `memmove(&a[i], &a[i + 1], …)` writes over `a[i]`, whose
  /// block a local borrows: that owns it now.
  void takeClosed(Flow &flow, const clang::CallExpr &call) {
    const clang::VarDecl *taker = nullptr;
    const clang::Expr *slot = nullptr;
    for (const auto &[variable, borrow] : flow.borrows)
      if (borrow.slot && borrow.slot->written != nullptr &&
          closesGap(call, borrow.slot->written) &&
          borrowerOf(flow, borrow.slot->written) == variable) {
        taker = variable;
        slot = borrow.slot->written;
      }
    if (taker != nullptr)
      takeInto(flow, placeOf(slot), taker, nullptr, &call);
  }

  /// The local `taker`, which borrows the block of `destination`, owns it.
  void takeInto(Flow &flow, const Located &destination,
                const clang::VarDecl *taker, const clang::Expr *source,
                const clang::Stmt *by) {
    Flow before = flow;
    const bool given = flow.borrows[taker].given;
    const Place whole{.root = taker};
    if (destination.named) {
      if ((stateOf(flow, destination.place).bits &
           (StateMoved | StatePending)) != 0)
        return;
      // What was moved out from below the place was moved from the local's.
      const std::map<Place, OwnerState> below =
          given ? std::map<Place, OwnerState>()
                : statesBelow(flow, destination.place, whole);
      eraseBelow(flow, destination.place);
      for (const auto &[place, state] : below)
        if (const auto [known, added] = flow.owners.emplace(place, state);
            !added && (state.bits & (StateMoved | StatePending)) != 0)
          known->second = state;
      flow.owners[destination.place] =
          OwnerState{.bits = StateMoved, .how = How::Stored, .cause = by};
    }
    if (given) {
      // (`n->next = cur;` gave the block to another owner.)
      flow.borrows[taker].slot.reset();
      flow.borrows[taker].behind = {};
      flow.borrows[taker].given = false;
      return;
    }
    const bool partly = flow.borrows[taker].partly;
    flow.borrows.erase(taker);
    // (Where the local is null, so was the place.)
    const unsigned held = flow.owners[whole].bits;
    unsigned bits = held == StateNull ? StateNull : StateHolds;
    if (partly)
      bits |= held & StateNull;
    flow.owners[whole] = OwnerState{.bits = bits, .since = by};
    if (destination.named) {
      endBelow(flow, destination.place, How::Replaced, by);
      loosen(flow, destination.place);
    } else {
      endReplaced(flow, destination, whole, source, by);
    }
    // (A parameter may point to a global: one block has two slots then.)
    eachBorrow(
        flow, [&](const clang::VarDecl *, const Place *, BorrowState &borrow) {
          if (borrow.slot &&
              outside(borrow.slot->place) != outside(destination.place))
            borrow.slot.reset();
          if (borrow.behind.head.place.root != nullptr &&
              outside(borrow.behind.head.place) != outside(destination.place))
            borrow.behind = {};
        });
    if (!llvm::is_contained(destination.place.path, StepIndex))
      standing.emplace(destination.place, whole);
    noteGoneOn(flow, *taker, by);
    if (source == nullptr)
      return;
    // What is assigned is no owner that may still be below the block.
    const Value value = classify(source);
    // (`a[0] = a[--n]; a[n] = NULL;`: whatever it was, it is not there.)
    bool apart = value.kind != Value::Kind::Load || !value.place.owner ||
                 value.place.named || emptiedAfter(stripCasts(source), by);
    // (Amendment 136: or the compiler clears it then.)
    if (!apart && clearedTaken(source->IgnoreParenCasts(), by)) {
      apart = true;
      if (emit && summary == nullptr)
        unit.takes.push_back({.element = source->IgnoreParenCasts(),
                              .how = SafeUnit::Taken::Stored,
                              .after = nullptr});
    }
    if (value.kind == Value::Kind::OwnedCall)
      forEachStatement(source, [&](const clang::Stmt *each) {
        if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each))
          for (unsigned i = 0; i < call->getNumArgs(); ++i)
            apart = apart && effectOf(*call, i) == Effect::Borrow;
      });
    if (!apart) {
      flow = std::move(before);
      standing.reset();
    }
  }

  /// Amendment 47: `free(n); l->head = NULL;`: the call `by` takes the block
  /// that `n` borrows from a place that the next statement assigns. The local
  /// owns it from here on.
  bool takeNow(Flow &flow, const Value &value, const clang::Stmt *by) {
    if (value.kind != Value::Kind::Load || !value.place.place.path.empty() ||
        !lent(value.place.place.root))
      return false;
    const clang::VarDecl *local = value.place.place.root;
    const auto borrow = flow.borrows.find(local);
    if (borrow == flow.borrows.end() || borrow->second.ended ||
        borrow->second.given || !borrow->second.slot)
      return false;
    const clang::Expr *slot = borrow->second.slot->written;
    if (slot == nullptr) {
      slot = lentFrom(stateOf(flow, value.place.place).cause);
      if (slot == nullptr)
        return false;
      slot = stripLoad(slot);
      if (!sameAs(*borrow->second.slot, slot))
        return false;
    }
    if (borrowerOf(flow, slot) != local || !assignedNext(slot, by))
      return false;
    takeBack(flow, placeOf(slot), slot, nullptr, by);
    standing.reset();
    return !lent(local);
  }

  /// Amendment 76: `x->right = y; y->left = t;`, a rotation, with `x` lent the
  /// block of `y->left`: `y` is given to a block that it owns, which `x` takes
  /// first, as the next statement assigns its place.
  bool takeAbove(Flow &flow, const clang::Expr *target,
                 const clang::Expr *source, const clang::Stmt *by) {
    const clang::VarDecl *given = variableOf(source->IgnoreParenCasts());
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(target->IgnoreParenImpCasts());
    if (given == nullptr || !isOwnerVariable(*given) || member == nullptr ||
        !member->isArrow())
      return false;
    const clang::Expr *base = member->getBase()->IgnoreParenImpCasts();
    const clang::VarDecl *local = variableOf(base);
    const auto borrow = flow.borrows.find(local);
    if (local == nullptr || borrow == flow.borrows.end() ||
        !borrow->second.slot || borrow->second.slot->place.root != given ||
        borrow->second.slot->place.path.empty())
      return false;
    const auto value = classify(member->getBase());
    const Place place = borrow->second.slot->place;
    if (!takeNow(flow, value, by))
      return false;
    refilled = place;
    return true;
  }

  /// `a[0] = last;`, whose block the local `whole` took: every borrow of one
  /// of the array's blocks ends but `last`, if the statement that follows
  /// assigns the place it was read from too (`a[n - 1] = NULL;`). That may be
  /// the same place, and `last` the block that `whole` has now: it points
  /// below both.
  void endReplaced(Flow &flow, const Located &destination, const Place &whole,
                   const clang::Expr *source, const clang::Stmt *by) {
    const Value value = source != nullptr ? classify(source) : Value{};
    const clang::VarDecl *giver =
        value.kind == Value::Kind::Load && value.place.place.path.empty()
            ? value.place.place.root
            : nullptr;
    std::optional<BorrowState> kept;
    if (const auto borrow = flow.borrows.find(giver);
        giver != nullptr && borrow != flow.borrows.end() &&
        ownerLocals.contains(giver) && !borrow->second.ended &&
        !borrow->second.given &&
        (clearedNow(flow, *giver, borrow->second, by) != nullptr ||
         replacedNext(*giver, borrow->second, by)))
      kept = borrow->second;
    const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(by);
    endUnnamed(flow, destination, How::Replaced, by,
               source != nullptr && assign != nullptr &&
                       assign->getRHS()->IgnoreParenCasts() ==
                           source->IgnoreParenCasts()
                   ? assign->getLHS()
                   : nullptr);
    loosen(flow, destination.place);
    if (!kept)
      return;
    addUnique(kept->anchors, Anchor{.place = whole, .below = true});
    addUnique(kept->roots, whole.root);
    flow.borrows[giver] = *std::move(kept);
  }

  /// Whether an owner below the block that `variable` borrows was moved out.
  [[nodiscard]] static bool emptiedBelow(const Flow &flow,
                                         const clang::VarDecl *variable,
                                         const BorrowState &borrow) {
    return llvm::any_of(flow.owners, [&](const auto &each) {
      const auto &[place, state] = each;
      return (state.bits & (StateMoved | StatePending)) != 0 &&
             !place.path.empty() &&
             (place.root == variable ||
              (borrow.slot && borrow.slot->place.covers(place) &&
               !(place == borrow.slot->place)));
    });
  }

  /// Amendment 136: the element that `variable` borrows from, if the compiler
  /// clears it after the assignment `by`.
  [[nodiscard]] const clang::Expr *clearedNow(const Flow &flow,
                                              const clang::VarDecl &variable,
                                              const BorrowState &borrow,
                                              const clang::Stmt *by) {
    const clang::Expr *slot = borrow.slot ? borrow.slot->written : nullptr;
    const clang::Stmt *read = stateOf(flow, Place{.root = &variable}).cause;
    return slot != nullptr && read != nullptr && within(read, slot) &&
                   clearedLater(slot, read) == by
               ? slot
               : nullptr;
  }

  /// Amendment 34: `n->next = cur;`, where the statement that follows assigns
  /// the place `cur` was read from: the block goes from that place to this.
  bool giveOn(Flow &flow, const Located &destination, const Value &value,
              const clang::Expr *target, const clang::Stmt *by, bool drop) {
    if (value.kind != Value::Kind::Load || !value.place.place.path.empty())
      return false;
    const clang::VarDecl *variable = value.place.place.root;
    const auto borrow = flow.borrows.find(variable);
    if (borrow == flow.borrows.end() || !ownerLocals.contains(variable) ||
        (!lent(variable) &&
         stateOf(flow, value.place.place).bits != StateNull) ||
        borrow->second.ended || borrow->second.given ||
        emptiedBelow(flow, variable, borrow->second))
      return false;
    // (Amendment 136: the compiler clears the place then.)
    const clang::Expr *slot = clearedNow(flow, *variable, borrow->second, by);
    if (slot == nullptr && !replacedNext(*variable, borrow->second, by))
      return false;
    if (destination.named) {
      if (drop)
        dropCheck(flow, destination.place, target, "is assigned over", by);
      eraseBelow(flow, destination.place);
      flow.owners[destination.place] =
          OwnerState{.bits = StateHolds | StateNull, .since = by};
      endBelow(flow, destination.place, How::Replaced, by);
    } else {
      forget(flow, &destination, regionOf(flow, destination),
             StateHolds | StateNull);
    }
    // (The block stands below another element now.)
    forgetElements(flow);
    // (What `destination` is below may end no borrow of `cur` itself.)
    if (const auto after = flow.borrows.find(variable);
        after != flow.borrows.end() && !after->second.ended) {
      after->second.given = true;
      if (slot != nullptr) {
        if (emit && summary == nullptr)
          unit.takes.push_back(
              {.element = slot,
               .how = SafeUnit::Taken::Stored,
               .after = llvm::cast<clang::BinaryOperator>(by)});
        takeInto(flow, placeOf(slot), variable, nullptr, by);
      }
    }
    return true;
  }

  /// Whether the statement after `by` assigns the place `variable` was read
  /// from, on every path, a plain value.
  [[nodiscard]] bool replacedNext(const clang::VarDecl &variable,
                                  const BorrowState &borrow,
                                  const clang::Stmt *by) const {
    // What `statement` assigns, if it is one assignment that calls nothing.
    const auto assigns =
        [&](const clang::Stmt *statement) -> const clang::Expr * {
      if (const auto *block =
              llvm::dyn_cast_or_null<clang::CompoundStmt>(statement);
          block != nullptr && !block->body_empty())
        statement = *block->body_begin();
      const auto *assign =
          llvm::dyn_cast_or_null<clang::BinaryOperator>(statement);
      if (assign == nullptr || assign->getOpcode() != clang::BO_Assign ||
          (!llvm::isa<clang::DeclRefExpr>(stripLoad(assign->getRHS())) &&
           classify(assign->getRHS()).kind != Value::Kind::Null) ||
          reads(assign->getRHS(), variable))
        return nullptr;
      return assign->getLHS();
    };
    const auto slotIs = [&](const Slot &slot, const clang::Expr *target) {
      return target != nullptr && sameAs(slot, target);
    };
    const clang::Stmt *next = storeAfter(by);
    if (borrow.slot && slotIs(*borrow.slot, assigns(next)))
      return true;
    const auto trail = trails.find(&variable);
    const auto *branch = llvm::dyn_cast_or_null<clang::IfStmt>(next);
    if (trail == trails.end() || branch == nullptr ||
        branch->getElse() == nullptr ||
        borrow.behind.first == Behind::Part::Unknown ||
        borrow.behind.later == Behind::Part::Unknown)
      return false;
    // `if (prev)`, `if (!prev)`, `if (prev == NULL)`, `if (cur == l->head)`.
    const clang::Expr *condition = branch->getCond()->IgnoreParenImpCasts();
    bool whenSet = true;
    bool first = false;
    if (const auto *negated = llvm::dyn_cast<clang::UnaryOperator>(condition);
        negated != nullptr && negated->getOpcode() == clang::UO_LNot) {
      whenSet = false;
      condition = negated->getSubExpr();
    } else if (const auto *compared =
                   llvm::dyn_cast<clang::BinaryOperator>(condition);
               compared != nullptr && compared->isEqualityOp() &&
               classify(compared->getRHS()).kind == Value::Kind::Null) {
      whenSet = compared->getOpcode() == clang::BO_NE;
      condition = compared->getLHS();
    } else if (compared != nullptr && compared->isEqualityOp()) {
      // (Amendment 110: a node with one before it is not the first.)
      const auto isFirst = [&](const clang::Expr *node,
                               const clang::Expr *slot) {
        return reads(node, variable) &&
               borrow.behind.first == Behind::Part::Holds &&
               slotIs(borrow.behind.head, stripLoad(slot));
      };
      whenSet = compared->getOpcode() == clang::BO_NE;
      first = isFirst(compared->getLHS(), compared->getRHS()) ||
              isFirst(compared->getRHS(), compared->getLHS());
    }
    if (!first &&
        (borrow.behind.start || !reads(condition, *trail->second.prior)))
      return false;
    const clang::Expr *after =
        assigns(whenSet ? branch->getThen() : branch->getElse());
    const clang::Expr *start =
        assigns(whenSet ? branch->getElse() : branch->getThen());
    return after != nullptr &&
           linkOf(after, *trail->second.prior) == trail->second.link &&
           (borrow.behind.first == Behind::Part::Never
                ? start != nullptr
                : slotIs(borrow.behind.head, start));
  }

  /// Stores `source` into the owner place `destination`.
  void storeOwner(Flow &flow, const Located &destination,
                  const clang::Expr *target, const clang::Expr *source,
                  const clang::Stmt *by, bool drop) {
    const auto done = llvm::scope_exit([this] { standing.reset(); });
    flow.stored.reset();
    forgetAbove(flow);
    if (const clang::Expr *share = takeShare(flow, source, by))
      source = share;
    if (const auto inside = insideLocals.find(destination.place.root);
        inside != insideLocals.end() && destination.place.path.empty() &&
        arrayAt(source) == inside->second) {
      if (drop)
        dropCheck(flow, destination.place, target, "is assigned over", by);
      flow.borrows.erase(destination.place.root);
      flow.owners[destination.place] = OwnerState{.bits = StateInside};
      eraseBelow(flow, destination.place);
      return;
    }
    takeBack(flow, destination, target, source, by);
    if (!destination.named || !destination.place.path.empty())
      forgetReferred(flow, destination.barrier == Barrier::Reference);
    if (takeAbove(flow, target, source, by)) {
      storeOwner(flow, placeOf(target), target, source, by, drop);
      refilled.reset();
      return;
    }
    const Value value = classify(source);
    if (giveOn(flow, destination, value, target, by, drop))
      return;
    // Amendment 27: a block given to an owner reached through a reference
    // (`l->tail->next = n;`). What that owner held is released by nothing,
    // so that no borrow of it ends.
    const bool appended =
        destination.known && !destination.named &&
        destination.barrier == Barrier::Reference &&
        (value.kind == Value::Kind::OwnedCall ||
         (value.kind == Value::Kind::Load && value.place.owner));
    if (!appended && !checkPath(destination, target, How::Replaced))
      return;
    const bool between = value.kind == Value::Kind::Load && value.place.owner &&
                         destination.named && value.place.named;
    if (between && value.place.place == destination.place)
      return; // `p = p` (the pair of a count that shrank)
    if (lendLocal(flow, destination, value, target, source, by, drop) ||
        takeLater(flow, destination, value, target, source, by, drop))
      return;
    // The block stays where it is: borrows of it follow it to its new owner
    // (`T *q = p; list->head = p; list->tail = q;`).
    llvm::SmallVector<Anchored, 2> followers;
    const bool fromNamed = value.kind == Value::Kind::Load &&
                           value.place.owner && value.place.named;
    if (fromNamed && destination.known && value.place.barrier == Barrier::None)
      followers = detach(flow, value.place.place);
    const clang::VarDecl *giver =
        value.kind == Value::Kind::Load && value.place.owner &&
                value.place.named && value.place.place.path.empty()
            ? value.place.place.root
            : nullptr;
    // (`a[i + 1] = a[i];`: the block stays one of the array's.)
    const auto *to =
        llvm::dyn_cast<clang::ArraySubscriptExpr>(target->IgnoreParens());
    const auto *from =
        llvm::dyn_cast<clang::ArraySubscriptExpr>(stripLoad(source));
    withinArray = !destination.named && !value.place.named && to != nullptr &&
                  from != nullptr && sameSlot(to->getBase(), from->getBase());
    // What is known below the block goes with it (`l->head = n; n->name =
    // strdup(s);`).
    std::map<Place, OwnerState> carried;
    bool fresh = false;
    if (between && value.place.barrier == Barrier::None) {
      fresh = stateOf(flow, value.place.place).fresh;
      carried = statesBelow(flow, value.place.place, destination.place);
      const auto known = carried.size();
      std::erase_if(carried, [](const auto &each) {
        return fieldCount(each.first) > MaxFields;
      });
      fresh = fresh && carried.size() == known;
    }
    OwnerState next = takeOwner(flow, source, "'" + text(target) + "'",
                                How::Stored, by, {declarationOf(target)});
    next.fresh = next.fresh || fresh;
    withinArray = false;
    if (destination.place.path.empty() && destination.named)
      flow.borrows.erase(destination.place.root);
    if (destination.named) {
      if (drop)
        dropCheck(flow, destination.place, target, "is assigned over", by);
      flow.owners[destination.place] = next;
      eraseBelow(flow, destination.place);
      flow.owners.merge(carried);
      if (value.kind == Value::Kind::OwnedCall && !next.fresh) {
        std::set<Place> nulls;
        nullsOf(source, nulls);
        for (const Place &path : nulls) {
          Place place = destination.place.with(StepDeref);
          place.path.append(path.path.begin(), path.path.end());
          flow.owners[place] = OwnerState{.bits = StateNull};
        }
      }
      endBelow(flow, destination.place, How::Replaced, by);
      for (const Anchored &follower : followers) {
        BorrowState &borrow = follower.view ? flow.views[*follower.view]
                                            : flow.borrows[follower.variable];
        Anchor anchor = follower.anchor;
        Place below = destination.place;
        below.path.append(anchor.place.path.begin(), anchor.place.path.end());
        // (A list that a loop builds goes on for ever: past the places the
        // function names, somewhere below the new owner.)
        if (fieldCount(below) > MaxFields)
          anchor = {.place = destination.place, .below = true};
        else
          anchor.place = std::move(below);
        addUnique(borrow.anchors, anchor);
        addUnique(borrow.roots, destination.place.root);
      }
    } else {
      for (const Anchored &follower : followers) {
        if (follower.view)
          continue;
        const BorrowState stored =
            borrowOf(flow, loadOf(target), *follower.variable);
        BorrowState &borrow = flow.borrows[follower.variable];
        for (Anchor anchor : stored.anchors) {
          anchor.below = anchor.below || !follower.anchor.place.path.empty();
          addUnique(borrow.anchors, anchor);
        }
        for (const clang::VarDecl *root : stored.roots)
          addUnique(borrow.roots, root);
        borrow.loose = borrow.loose || stored.loose;
      }
      forget(flow, &destination, regionOf(flow, destination),
             next.bits | StateNull);
    }
    const clang::VarDecl *holder =
        giver != nullptr ? holderOf(flow, target, giver, followers) : nullptr;
    lend(flow, giver, target);
    if (holder != nullptr)
      flow.holders[giver] = holder;
    if (fromNamed && giver == nullptr)
      flow.stored = value.place.place;
  }

  //===--------------------------------------------------------------------===//
  // Structs that hold owners (§2)
  //===--------------------------------------------------------------------===//

  /// What the owners of a struct hold once it took a value: each by its path
  /// below the struct.
  using Taken = std::map<Place, OwnerState>;

  /// Amendment 122: the initializer of the `const` struct that `lvalue` names
  /// (`static const struct s empty = {NULL, 0};`), if it owns nothing: a copy
  /// moves nothing out of it.
  [[nodiscard]] const clang::Expr *
  emptyConstant(const clang::Expr *lvalue) const {
    const clang::VarDecl *variable = variableOf(lvalue);
    if (variable == nullptr)
      if (const auto *reference =
              llvm::dyn_cast<clang::DeclRefExpr>(lvalue->IgnoreParens()))
        variable = llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
    if (variable == nullptr || !variable->getType().isConstQualified() ||
        variable->getType().isVolatileQualified())
      return nullptr;
    const clang::Expr *value = variable->getAnyInitializer();
    const auto *list =
        value == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::InitListExpr>(value->IgnoreParenImpCasts());
    return list != nullptr && givesNoOwner(*list) ? list : nullptr;
  }

  /// The value of a struct expression: an initializer list, a load, or what
  /// else makes one.
  [[nodiscard]] const clang::Expr *
  recordValue(const clang::Expr *expression) const {
    const clang::Expr *e = throughValue(expression);
    while (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e)) {
      if (cast->getCastKind() == clang::CK_LValueToRValue) {
        const auto *literal = llvm::dyn_cast<clang::CompoundLiteralExpr>(
            cast->getSubExpr()->IgnoreParens());
        if (literal == nullptr) {
          const clang::Expr *nothing = emptyConstant(cast->getSubExpr());
          return nothing != nullptr ? nothing : cast;
        }
        e = throughValue(literal->getInitializer());
        continue;
      }
      e = throughValue(cast->getSubExpr());
    }
    return e;
  }

  /// Whether the owner at `path` below the struct `whole` is in a member of a
  /// tagged union that the tests before `whole` say is not the one in use.
  [[nodiscard]] bool emptyByTag(const clang::Expr &whole,
                                const Place &path) const {
    if (path.path.size() < 2 || path.path[0] == StepDeref ||
        path.path[0] == StepIndex || path.path[1] == StepDeref ||
        path.path[1] == StepIndex)
      return false;
    const std::optional<TaggedUnion> tagged =
        taggedUnion(*fieldOf(path.path[0]));
    return tagged && excludedByTag(whole, *tagged, *fieldOf(path.path[1]),
                                   parents, ast, [](const clang::Stmt *each) {
                                     return ends(each, /*leaves=*/true);
                                   });
  }

  /// The owners of the struct `source` move to the one that takes its value.
  /// `at` is that one's path below what `out` describes.
  void takeRecord(Flow &flow, const clang::Expr *source, const Place &at,
                  How how, const clang::Stmt *by, Taken &out) {
    flow.stored.reset();
    const clang::Expr *value = recordValue(source);
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(value)) {
      takeList(flow, *list, at, how, by, out);
      return;
    }
    llvm::SmallVector<Place, 8> fields;
    ownerFields(source->getType(), Place{}, fields, Members::Any);
    const auto below = [](Place place, const Place &path) {
      place.path.append(path.path.begin(), path.path.end());
      return place;
    };
    for (const Place &field : fields)
      out[below(at, field)] =
          OwnerState{.bits = StateHolds | StateNull, .since = by};
    if (const auto *conditional =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(value)) {
      for (const clang::Expr *arm :
           {conditional->getTrueExpr(), conditional->getFalseExpr()}) {
        if (llvm::isa<clang::CallExpr, clang::InitListExpr>(recordValue(arm))) {
          Taken unused;
          takeRecord(flow, arm, Place{}, how, by, unused);
          continue;
        }
        error(arm->getExprLoc(), rule::OwnerSource,
              "'" + text(arm) +
                  "' holds owners, and they are moved from one struct, not "
                  "through '?:'",
              {}, "assign in each branch of an 'if' instead");
      }
      return;
    }
    const clang::Expr *lvalue = nullptr;
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(value))
      lvalue = cast->getSubExpr();
    else if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(value);
             assign != nullptr && assign->getOpcode() == clang::BO_Assign)
      lvalue = assign->getLHS();
    if (lvalue == nullptr) {
      // A call's result: the struct that takes it is the only one.
      std::set<Place> nulls;
      nullsOf(value, nulls);
      for (const Place &path : nulls)
        out[below(at, path)] = OwnerState{.bits = StateNull, .since = by};
      return;
    }
    // Amendment 106: `if (v->type == TEXT) return text(v->as.s); return *v;`.
    llvm::erase_if(fields, [&](const Place &field) {
      if (!emptyByTag(*lvalue, field))
        return false;
      out[below(at, field)] = OwnerState{.bits = StateNull, .since = by};
      return true;
    });
    if (fields.empty())
      return;
    // (A tagged union copied apart from its tag is `union-pointer`.)
    if (const auto *member =
            llvm::dyn_cast<clang::MemberExpr>(lvalue->IgnoreParens());
        member != nullptr && source->getType()->isUnionType())
      if (const auto *field =
              llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
          field != nullptr && taggedUnion(*field))
        return;
    const Located from = placeOf(lvalue);
    if (!from.known) {
      error(lvalue->getExprLoc(), rule::OwnerSource,
            "copying '" + text(lvalue) +
                "' moves its owners, and this function does not know what "
                "owns it",
            {},
            "reach it from a parameter or a local through owners, or have "
            "the function that gives it return the struct, which moves it");
      return;
    }
    if (!checkPath(from, lvalue, How::Moved))
      return;
    if (lentRecords.contains(from.place.root) &&
        !llvm::is_contained(from.place.path, StepDeref)) {
      takeShares(flow, lvalue, from.place.root, fields, how, by);
      return;
    }
    if (!from.named) {
      checkAliases(flow, regionOf(flow, from), lvalue,
                   [&] { return cat("'", text(lvalue), "' is copied"); });
      checkSlot(lvalue, by, how);
      noteEmptied(flow, from);
      endUnnamed(flow, from, how, by);
      return;
    }
    checkWhole(flow, from.place, lvalue,
               [&] { return cat("'", text(lvalue), "' is copied"); });
    for (const Place &field : fields) {
      const Place owner = below(from.place, field);
      if ((stateOf(flow, owner).bits & StatePending) != 0) {
        Located pending;
        pending.known = pending.named = pending.owner = true;
        pending.place = owner;
        useOwner(flow, pending, lvalue);
      }
      const OwnerState state = stateOf(flow, owner);
      const unsigned held = state.bits & (StateHolds | StateNull);
      out[below(at, field)] =
          OwnerState{.bits = held != 0 ? held : StateNull,
                     .since = state.since != nullptr ? state.since : by};
      OwnerState &moved = flow.owners[owner];
      moved = OwnerState{.bits = StateMoved, .how = how, .cause = by};
      eraseBelow(flow, owner);
      endBelow(flow, owner, how, by);
    }
  }

  /// An initializer list gives each owner its value, and null to those it
  /// does not name.
  void takeList(Flow &flow, const clang::InitListExpr &visited, const Place &at,
                How how, const clang::Stmt *by, Taken &out) {
    const clang::InitListExpr &list =
        visited.isSyntacticForm() && visited.getSemanticForm() != nullptr
            ? *visited.getSemanticForm()
            : visited;
    const auto element = [&](const clang::Expr *value, clang::QualType type,
                             const Place &place, const std::string &name) {
      if (value == nullptr || llvm::isa<clang::ImplicitValueInitExpr>(value))
        return;
      if (isOwnerType(type))
        out[place] = takeOwner(flow, value, name, how, by);
      else if (!holdsOwners(type))
        return;
      else if (type->isRecordType())
        takeRecord(flow, value, place, how, by, out);
      else if (const auto *nested =
                   llvm::dyn_cast<clang::InitListExpr>(value->IgnoreParens()))
        takeList(flow, *nested, place, how, by, out);
    };
    if (const auto *array = ast.getAsArrayType(list.getType())) {
      // (An array's elements are not followed: they take their values, and
      // the array may hold blocks.)
      const unsigned given = list.getNumInits();
      Taken elements;
      for (unsigned i = 0; i < given; ++i) {
        std::swap(out, elements);
        element(list.getInit(i), array->getElementType(), at,
                "element " + std::to_string(i));
        std::swap(out, elements);
      }
      if (llvm::any_of(elements, [](const auto &each) {
            return each.second.bits != StateNull;
          }))
        out[at] = OwnerState{.bits = StateHolds | StateNull, .since = by};
      return;
    }
    const clang::RecordDecl *record = list.getType()->getAsRecordDecl();
    if (record == nullptr || record->getDefinition() == nullptr)
      return;
    llvm::SmallVector<Place, 8> fields;
    ownerFields(list.getType(), at, fields, Members::Any);
    for (const Place &field : fields)
      out[field] = OwnerState{.bits = StateNull};
    const auto field = [&](const clang::FieldDecl *each,
                           const clang::Expr *value) {
      element(value, each->getType(), at.with(stepOf(each)),
              "'" + each->getName().str() + "'");
    };
    if (record->isUnion()) {
      if (const clang::FieldDecl *chosen = list.getInitializedFieldInUnion();
          chosen != nullptr && list.getNumInits() != 0)
        field(chosen, list.getInit(0));
      return;
    }
    unsigned index = 0;
    for (const clang::FieldDecl *each : record->getDefinition()->fields()) {
      if (each->isUnnamedBitField())
        continue;
      if (index >= list.getNumInits())
        break;
      field(each, list.getInit(index++));
    }
  }

  /// A struct took a value: its owners hold what `taken` says.
  static void storeRecord(Flow &flow, const Located &destination,
                          const Taken &taken, const clang::Stmt *by) {
    for (const auto &[path, state] : taken) {
      Place place = destination.place;
      place.path.append(path.path.begin(), path.path.end());
      flow.owners[place] = state;
      eraseBelow(flow, place);
      endBelow(flow, place, How::Replaced, by);
    }
  }

  //===--------------------------------------------------------------------===//
  // Statements
  //===--------------------------------------------------------------------===//

  void transfer(Flow &flow, const clang::Stmt *statement) {
    here = &flow;
    if (changesCount(flow, *statement))
      return;
    if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(statement)) {
      if (cast->getCastKind() != clang::CK_LValueToRValue)
        return;
      const Located located = placeOf(cast->getSubExpr());
      if (!located.known)
        return;
      if (located.owner)
        useOwner(flow, located, cast);
      else if (located.place.path.empty() &&
               (borrows(located.place.root) || plainParameter(located.place)))
        useBorrow(flow, located.place.root, cast);
      else
        for (const Located &each : viewsAt(flow, located))
          useViews(flow, each, cast);
      recordInPlace(located, cast);
      return;
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(statement)) {
      forgetAnswers(flow);
      handleCall(flow, *call);
      if (assignedThrough(*call)) {
        const clang::VarDecl *local = heldResult(*call);
        eraseBelow(flow, Place{.root = local});
        flow.borrows[local] = borrowOf(flow, call, *local);
      }
      forgetKnown(flow);
      if (!sparesOwners(*call) && !leavesMembers(*call) &&
          !leavesGlobals(*call))
        flow.walks.clear();
      if (!sparesOwners(*call)) {
        flow.holders.clear();
        flow.copies.clear();
      }
      return;
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(statement)) {
      if (binary->getOpcode() == clang::BO_Assign) {
        // (`p = node = head;` with `p` the walker is `p = head; node = p;`.)
        if (const auto walked = walkers.find(binary); walked != walkers.end()) {
          const clang::Expr *walker = walked->second->getLHS();
          const clang::Expr *read = loadOf(walker);
          for (const auto &[to, from] :
               {std::pair(walker,
                          static_cast<const clang::Expr *>(binary->getRHS())),
                std::pair(static_cast<const clang::Expr *>(binary->getLHS()),
                          read)}) {
            forgetEither(flow, variableOf(to));
            forgetHolder(flow, variableOf(to));
            handleAssign(flow, to, from, binary);
            noteResult(flow, variableOf(to), from);
            noteCopy(flow, variableOf(to), from);
            noteWalk(flow, variableOf(to), from);
          }
          return;
        }
        if (const auto *chained = llvm::dyn_cast<clang::BinaryOperator>(
                binary->getRHS()->IgnoreParenCasts());
            chained != nullptr && walkers.contains(chained))
          return;
        const clang::VarDecl *local = variableOf(binary->getLHS());
        if (local != nullptr)
          forgetEither(flow, local);
        else
          forgetKnown(flow);
        if (local != nullptr)
          forgetHolder(flow, local);
        // (An owner in memory takes a block, or a struct with some does: what
        // was known before the store is not after it.)
        const std::map<const clang::VarDecl *, const clang::VarDecl *> before =
            local == nullptr && !givesNoBlock(*binary)
                ? flow.holders
                : std::map<const clang::VarDecl *, const clang::VarDecl *>();
        const std::map<Place, OwnerState> holes = holesIn(flow, *binary);
        fillHole(flow, *binary);
        for (const auto &[hole, state] : holes)
          filledLate.push_back(hole);
        handleAssign(flow, binary->getLHS(), binary->getRHS(), binary);
        filledLate.clear();
        // (Said of the node, whichever place the paths here gave it to.)
        const Place stored =
            holes.empty() ? Place{} : placeOf(binary->getLHS()).place;
        for (const auto &[hole, state] : holes) {
          flow.owners.erase(stored.with(StepDeref).with(hole.path.back()));
          flow.owners.insert_or_assign(hole, state);
        }
        dropCounted(flow, binary->getLHS(), binary);
        if (const auto *whole = llvm::dyn_cast<clang::UnaryOperator>(
                binary->getLHS()->IgnoreParens());
            whole != nullptr && whole->getOpcode() == clang::UO_Deref &&
            refcountOf(whole->getType()) != nullptr)
          noteCountSet(flow, whole->getSubExpr());
        std::erase_if(flow.holders, [&](const auto &each) {
          const auto known = before.find(each.first);
          return known != before.end() && known->second == each.second;
        });
        noteResult(flow, variableOf(binary->getLHS()), binary->getRHS());
        noteCopy(flow, local, binary->getRHS());
        forgetWalks(flow, binary->getLHS());
        noteWalk(flow, local, binary->getRHS());
        forgetSlots(flow, binary->getLHS());
        giveLeft(flow, local, binary->getLHS(), binary->getRHS(), binary);
      } else if (binary->isCompoundAssignmentOp()) {
        arithmetic(flow, binary->getLHS());
        clearTagged(flow, *binary);
        forgetHolder(flow, variableOf(binary->getLHS()));
        forgetSlots(flow, binary->getLHS());
        noteResult(flow, variableOf(binary->getLHS()), nullptr);
        noteCopy(flow, variableOf(binary->getLHS()), nullptr);
        forgetWalks(flow, binary->getLHS());
        noteWalk(flow, variableOf(binary->getLHS()), nullptr);
      }
      return;
    }
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(statement)) {
      if (unary->isIncrementDecrementOp()) {
        arithmetic(flow, unary->getSubExpr());
        if (const Located stepped = placeOf(unary->getSubExpr()); stepped.known)
          clearTagged(flow, stepped, unary->getSubExpr());
        forgetHolder(flow, variableOf(unary->getSubExpr()));
        forgetSlots(flow, unary->getSubExpr());
        noteResult(flow, variableOf(unary->getSubExpr()), nullptr);
        noteCopy(flow, variableOf(unary->getSubExpr()), nullptr);
        forgetWalks(flow, unary->getSubExpr());
        noteWalk(flow, variableOf(unary->getSubExpr()), nullptr);
      }
      return;
    }
    if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(statement)) {
      for (const clang::Decl *decl : declaration->decls())
        if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(decl)) {
          // (Another one, each time around a loop.)
          eachBorrow(flow, [&](const clang::VarDecl *, const Place *,
                               BorrowState &borrow) {
            if (borrow.element && mentions(borrow.element->written, *variable))
              borrow.element.reset();
          });
          forgetEither(flow, variable);
          forgetHolder(flow, variable);
          dropCounted(flow, nameOf(*variable), declaration);
          handleDecl(flow, *variable, declaration);
          noteResult(flow, variable, variable->getInit());
          noteCopy(flow, variable, variable->getInit());
          noteWalk(flow, variable, variable->getInit());
          if (lefts.contains(variable) && variable->hasInit())
            giveLeft(flow, variable, nameOf(*variable), variable->getInit(),
                     declaration);
        }
      return;
    }
    if (const auto *ret = llvm::dyn_cast<clang::ReturnStmt>(statement)) {
      handleReturn(flow, *ret);
      return;
    }
    // `f(&(struct s){p})`: the literal is an object, which took `p`. (One
    // read as a value is what takes that value's.)
    if (const auto *literal =
            llvm::dyn_cast<clang::CompoundLiteralExpr>(statement);
        literal != nullptr && holdsOwners(literal->getType())) {
      const clang::Stmt *parent = parents.getParentIgnoreParens(
          // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
          const_cast<clang::CompoundLiteralExpr *>(literal));
      const auto *cast =
          llvm::dyn_cast_or_null<clang::ImplicitCastExpr>(parent);
      const auto *list =
          llvm::dyn_cast<clang::InitListExpr>(literal->getInitializer());
      if (list != nullptr &&
          (cast == nullptr ||
           cast->getCastKind() != clang::CK_LValueToRValue)) {
        Taken unused;
        takeList(flow, *list, Place{}, How::Stored, literal, unused);
      }
    }
  }

  void recordInPlace(const Located &located, const clang::Expr *at) {
    if (!emit || summary != nullptr || located.place.root == nullptr ||
        located.place.root->hasLocalStorage() || located.place.path.empty() ||
        located.place.path.front() != StepDeref ||
        !isOwnerType(located.place.root->getType()) ||
        !recordedGlobals.insert(located.place.root).second)
      return;
    const clang::PresumedLoc where = sources.getPresumedLoc(at->getExprLoc());
    unit.inPlace.push_back({.function = function.getName().str(),
                            .global = located.place.root->getName().str(),
                            .file = where.isValid() ? where.getFilename() : "",
                            .line = where.isValid() ? where.getLine() : 0});
  }

  /// `target` is assigned: an element that a local borrows, and that its
  /// value names (`a[i]`, once `i` is another), is not named so from now on.
  static void forgetSlots(Flow &flow, const clang::Expr *target) {
    target = target->IgnoreParenImpCasts();
    const auto *variable = llvm::dyn_cast<clang::DeclRefExpr>(target);
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(target);
    const auto reads = [&](const Slot &slot) {
      bool found = false;
      if (slot.written == nullptr || target == slot.written)
        return found;
      forEachStatement(slot.written, [&](const clang::Stmt *each) {
        if (variable != nullptr) {
          const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(each);
          found = found ||
                  (named != nullptr && named->getDecl() == variable->getDecl());
        } else if (member != nullptr) {
          const auto *named = llvm::dyn_cast<clang::MemberExpr>(each);
          found = found || (named != nullptr &&
                            named->getMemberDecl() == member->getMemberDecl());
        } else if (target->getType()->isArithmeticType()) {
          const auto *load = llvm::dyn_cast<clang::CastExpr>(each);
          found = found || (load != nullptr &&
                            load->getCastKind() == clang::CK_LValueToRValue &&
                            load->getType()->isArithmeticType() &&
                            variableOf(load->getSubExpr()) == nullptr);
        }
      });
      return found;
    };
    eachBorrow(flow,
               [&](const clang::VarDecl *, const Place *, BorrowState &borrow) {
                 if (borrow.slot && reads(*borrow.slot))
                   borrow.slot.reset();
                 if (borrow.element && reads(*borrow.element))
                   borrow.element.reset();
                 if (reads(borrow.behind.head))
                   borrow.behind = {};
               });
  }

  void arithmetic(Flow &flow, const clang::Expr *lvalue) {
    const Located located = placeOf(lvalue);
    if (located.known && located.place.path.empty())
      forgetFrom(flow, located.place.root);
    // A borrow that is stepped points elsewhere.
    if (located.known && located.place.path.empty())
      if (const auto found = flow.borrows.find(located.place.root);
          found != flow.borrows.end()) {
        // Amendment 94: it is past what it pointed to from now on.
        for (auto &[place, state] : flow.owners)
          if (state.by == located.place.root)
            state.past = true;
        found->second.target.reset();
        eraseBelow(flow, located.place);
      }
    if (!located.known || !located.owner)
      return;
    const std::string name = text(lvalue);
    error(lvalue->getExprLoc(), rule::OwnerSource,
          "'" + name +
              "' is an owner: arithmetic would leave it pointing inside its "
              "block",
          {},
          "keep the owner as it is and step a borrow: 'T *q = " + name +
              "; q++;'");
  }

  /// Where an owned call's result goes: whether that keeps it.
  void checkKept(const clang::CallExpr &call) {
    const clang::Stmt *child = &call;
    const clang::Stmt *parent = parents.getParent(child);
    bool mixed = false;
    while (parent != nullptr) {
      if (llvm::isa<clang::ParenExpr, clang::ImplicitCastExpr>(parent)) {
        child = parent;
        parent = parents.getParent(child);
        continue;
      }
      if (const auto *cast = llvm::dyn_cast<clang::CStyleCastExpr>(parent);
          cast != nullptr && !cast->getType()->isVoidType()) {
        child = parent;
        parent = parents.getParent(child);
        continue;
      }
      // `c ? f() : g()`, which both give an owner.
      if (const auto *conditional =
              llvm::dyn_cast<clang::AbstractConditionalOperator>(parent);
          conditional != nullptr && conditional->getCond() != child) {
        // (Amendment 114: where only one does, what takes it is looked at.)
        mixed = mixed || classify(conditional).kind != Value::Kind::OwnedCall;
        child = parent;
        parent = parents.getParent(child);
        continue;
      }
      // `strcpy(f(), s)`, which gives back what it is given.
      if (const auto *outer = llvm::dyn_cast<clang::CallExpr>(parent);
          outer != nullptr && resultArgument(*outer) == child) {
        child = parent;
        parent = parents.getParent(child);
        continue;
      }
      break;
    }
    // A parameter that keeps what it is given takes this block over.
    const clang::Decl *keeper = nullptr;
    if (parent != nullptr) {
      if (mixed &&
          !llvm::isa<clang::BinaryOperator, clang::DeclStmt, clang::ReturnStmt>(
              parent)) {
        error(call.getExprLoc(), rule::OwnerSource,
              "the result of '" + calleeName(call) +
                  "' is an owner and goes through '?:'",
              {}, "assign it to an owner in each branch of an 'if' instead");
        return;
      }
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(parent);
          assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
          (assign->getRHS() == child ||
           assign->getRHS()->IgnoreParenCasts() == call.IgnoreParenCasts()))
        return;
      if (llvm::isa<clang::DeclStmt, clang::InitListExpr>(parent))
        return;
      if (llvm::isa<clang::ReturnStmt>(parent)) {
        if (!isOwnerType(function.getReturnType()))
          error(call.getExprLoc(), rule::OwnerLeak,
                cat("the result of '", calleeName(call), "' owns a block and '",
                    function.getName().str(), "' does not return an owner"),
                {},
                "declare the result 'WEAVEC_OWNED' (after its '*'): the caller "
                "releases it",
                Want{.kind = Want::Kind::Owned,
                     .declaration = &function,
                     .subjects = {}});
        return;
      }
      if (const auto *outer = llvm::dyn_cast<clang::CallExpr>(parent))
        for (unsigned i = 0; i < outer->getNumArgs(); ++i)
          if (outer->getArg(i) == child) {
            const Effect effect = effectOf(*outer, i);
            if (effect == Effect::Consume || effect == Effect::Release ||
                effect == Effect::Realloc)
              return;
            if (hasAnnotation(annotationsOf(parameterType(*outer, i), ast),
                              EscapesAnnotation))
              keeper = parameterOf(*outer, i);
          }
    }
    if (onlyNull(call))
      return;
    error(call.getExprLoc(), rule::OwnerLeak,
          "the result of '" + calleeName(call) +
              "' owns a block and is not kept in an owner",
          {},
          "store it in an owner ('T *p = " + calleeName(call) +
              "(...);') and release it",
          Want{.kind =
                   keeper != nullptr ? Want::Kind::Owned : Want::Kind::Subject,
               .declaration = keeper,
               .subjects = {}});
  }

  /// `memset`, `bzero` and their built-in forms.
  [[nodiscard]] static bool isFill(const clang::CallExpr &call) {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    if (callee == nullptr || call.getNumArgs() == 0)
      return false;
    const unsigned id = callee->getBuiltinID();
    return id == clang::Builtin::BImemset ||
           id == clang::Builtin::BI__builtin_memset ||
           id == clang::Builtin::BI__builtin___memset_chk ||
           id == clang::Builtin::BIbzero ||
           id == clang::Builtin::BI__builtin_bzero;
  }

  /// Whether all that a function of the file returns is null (`fail(p, "…")`,
  /// for `return fail(p, "…");`).
  [[nodiscard]] bool onlyNull(const clang::CallExpr &call) const {
    const clang::FunctionDecl *definition = definitionOf(call);
    bool only = definition != nullptr;
    if (only)
      forEachStatement(definition->getBody(), [&](const clang::Stmt *each) {
        const auto *made = llvm::dyn_cast<clang::ReturnStmt>(each);
        only = only && (made == nullptr ||
                        (made->getRetValue() != nullptr &&
                         made->getRetValue()->isNullPointerConstant(
                             ast, clang::Expr::NPC_ValueDependentIsNotNull) !=
                             clang::Expr::NPCK_NotNull));
      });
    return only;
  }

  /// A struct a call returns by value holds its owners: something keeps it.
  void checkRecordKept(const clang::CallExpr &call) {
    const clang::Stmt *parent = parents.getParentIgnoreParenCasts(&call);
    if (parent != nullptr &&
        llvm::isa<clang::Expr, clang::DeclStmt, clang::ReturnStmt>(parent) &&
        !llvm::isa<clang::MemberExpr, clang::StmtExpr>(parent) &&
        (!llvm::isa<clang::BinaryOperator>(parent) ||
         llvm::cast<clang::BinaryOperator>(parent)->isAssignmentOp()))
      return;
    error(call.getExprLoc(), rule::OwnerLeak,
          "the result of '" + calleeName(call) +
              "' holds owners and is not kept",
          {}, "store it in a local, and release what it owns");
  }

  /// RFC 0062 §5: whether what gave up a place's block took it whatever it
  /// returned, by the place's own name.
  static bool wholly(const OwnerState &state) {
    return state.givenTo == nullptr && state.by == nullptr &&
           (state.bits & StatePending) == 0 && state.how != How::Realloc;
  }

  /// RFC 0062 §5: the places that hold a pointer to a block they gave up,
  /// where `call` runs, or (null) where an owner of a `pointee` is read by a
  /// path that is not followed.
  void leavesPlaces(const Flow &flow, const clang::CallExpr *call,
                    clang::QualType pointee) {
    if (!emit || summary != nullptr)
      return;
    for (const auto &[place, state] : flow.owners) {
      if ((state.bits & (StateMoved | StatePending)) == 0 ||
          state.cause == nullptr ||
          // (One found in a place, which owns the block still.)
          (place.path.empty() &&
           equalities.contains(
               llvm::dyn_cast<clang::BinaryOperator>(state.cause))))
        continue;
      // (A struct lent to calls that are over, `set_text(&s, "a"); push(l, s);
      // print(l);`: no one else can read it.)
      const bool local = place.root->hasLocalStorage() && !place.path.empty() &&
                         !place.root->getType()->isPointerType();
      if (local && !exposed.contains(place.root))
        continue;
      // (A parameter's block: its caller's place may hold it still.)
      if (place.path.empty()
              ? !outside(place) && !llvm::isa<clang::ParmVarDecl>(place.root)
              : !local && !outside(place) &&
                    !place.root->getType()->isPointerType())
        continue;
      const clang::QualType type = typeAt(place);
      if (type.isNull() || !type->isPointerType() ||
          (!pointee.isNull() && !clang::ASTContext::hasSameUnqualifiedType(
                                    type->getPointeeType(), pointee)))
        continue;
      if (call != nullptr && !givesShare(state.cause) &&
          !givesPointer(*state.cause, ast)) {
        // (`*a = *b;`: no pointer to keep the block of.)
        error(call->getExprLoc(), rule::OwnerSlot,
              cat("'", text(place),
                  "' is moved out and still holds the pointer when '",
                  calleeName(*call), "' runs"),
              locationOf(state.cause),
              cat("moved here; assign '", text(place), "' before the call"));
        continue;
      }
      leftBy(state.cause, call, type, wholly(state));
    }
  }
  void leftBy(const clang::Stmt *cause, const clang::CallExpr *call,
              clang::QualType type, bool whole) {
    llvm::SmallPtrSet<const clang::Stmt *, 4> seen;
    llvm::SmallVector<std::pair<const clang::Stmt *, bool>, 4> next = {
        {cause, whole}};
    while (!next.empty()) {
      auto [each, own] = next.pop_back_val();
      if (each == nullptr || !seen.insert(each).second)
        continue;
      if (givesShare(each))
        each = givenAway.at(llvm::cast<clang::CallExpr>(each))->step.at;
      unit.left.push_back({.cause = each,
                           .call = call,
                           .pointee = type->getPointeeType().getTypePtr(),
                           .whole = own});
      if (const auto also = alsoLeft.find(each); also != alsoLeft.end())
        for (const auto &[other, all] : also->second)
          next.emplace_back(other, all);
    }
  }

  void handleCall(Flow &flow, const clang::CallExpr &call) {
    flow.stored.reset();
    stayed.clear();
    if (emit && question != nullptr && answer == nullptr &&
        call.getDirectCallee() != nullptr &&
        call.getDirectCallee()->getCanonicalDecl() == question->callee &&
        givesHolding(flow, call))
      answer = &call;
    // Its arguments are not evaluated.
    if (asksObjectSize(call))
      return;
    if (rowOf(call).entry == nullptr ||
        llvm::any_of(call.arguments(), [](const clang::Expr *argument) {
          return argument->getType()->isFunctionPointerType();
        }))
      leavesPlaces(flow, &call, {});
    if (!viewLocals.empty())
      callViews(flow, call);
    if (movesElements(call, ast))
      takeClosed(flow, call);
    if (rowOf(call).entry == nullptr)
      forgetReferred(flow);
    if (mayReorder(call)) {
      forgetElements(flow);
      forgetSlots(flow, call);
    }
    // Any function of the program may change a global (or a local whose
    // address it has), unless its body shows that it does not.
    if (!leavesGlobals(call))
      eachBorrow(flow, [&](const clang::VarDecl *, const Place *,
                           BorrowState &borrow) {
        if (borrow.slot && outside(borrow.slot->place)) {
          borrow.slot.reset();
          borrow.between = &call;
        }
        if (borrow.behind.head.place.root != nullptr &&
            outside(borrow.behind.head.place)) {
          borrow.behind = {};
          borrow.between = &call;
        }
      });
    if (returnsOwner(call))
      checkKept(call);
    if (call.getType()->isRecordType() && holdsOwners(call.getType()))
      checkRecordKept(call);
    // Byte copies and fills of what holds owners.
    if (const clang::FunctionDecl *callee = call.getDirectCallee()) {
      const unsigned id = callee->getBuiltinID();
      const bool fill = isFill(call);
      const bool copy = id == clang::Builtin::BImemcpy ||
                        id == clang::Builtin::BI__builtin_memcpy ||
                        id == clang::Builtin::BI__builtin___memcpy_chk ||
                        id == clang::Builtin::BImemmove ||
                        id == clang::Builtin::BI__builtin_memmove ||
                        id == clang::Builtin::BI__builtin___memmove_chk;
      if ((fill || copy) && call.getNumArgs() > 0) {
        const clang::Expr *destination = call.getArg(0)->IgnoreParenCasts();
        const clang::QualType pointee =
            destination->getType()->isPointerType()
                ? destination->getType()->getPointeeType()
                : clang::QualType();
        if (!pointee.isNull() &&
            (holdsOwners(pointee) || isOwnerType(pointee))) {
          if (copy) {
            if (!movesElements(call, ast))
              error(
                  call.getExprLoc(), rule::OwnerSource,
                  "copying '" + pointee.getAsString() +
                      "' as bytes would leave two owners of its blocks",
                  {},
                  holdsOwners(pointee)
                      ? "assign it as a struct ('*a = *b'), which moves its "
                        "owners; within one array, 'memmove(&a[i], &a[j], n * "
                        "sizeof *a)' moves them"
                      : "assign the owner ('*a = *b; *b = NULL;'); within one "
                        "array, 'memmove(&a[i], &a[j], n * sizeof *a)' moves "
                        "them");
          } else {
            const Located target = pointeeOf(call.getArg(0));
            if (target.known && target.named) {
              llvm::SmallVector<Place, 8> fields;
              ownerFields(pointee, target.place, fields);
              for (const Place &field : fields)
                dropCheck(flow, field, &call, "is cleared");
              fields.clear();
              ownerFields(pointee, target.place, fields, Members::Any);
              for (const Place &field : fields)
                flow.owners[field] = OwnerState{.bits = StateNull};
            }
          }
          // A fill sets its owners to null; a copy was rejected.
          return;
        }
      }
    }
    struct Argument {
      Effect effect = Effect::Borrow;
      Value value;
      llvm::SmallVector<Anchor, 2> reach;
      bool changing = false;
      bool owners = false;
    };
    llvm::SmallVector<Argument, 6> arguments;
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      Argument argument;
      argument.effect = effectOf(call, i);
      argument.value = classify(call.getArg(i));
      // A borrow of a place the function names is that place.
      if (argument.effect == Effect::Borrow &&
          argument.value.kind == Value::Kind::Load)
        if (std::optional<Located> target = targetOf(argument.value.place)) {
          argument.value.kind = Value::Kind::Address;
          argument.value.place = std::move(*target);
        }
      if (argument.value.kind == Value::Kind::Conditional)
        eachArm(*call.getArg(i), [&](const clang::Expr &arm) {
          for (const Anchor &each : reachOf(flow, classify(&arm)))
            addUnique(argument.reach, each);
        });
      else
        argument.reach = reachOf(flow, argument.value);
      // (Through a `void *`, what the argument is.)
      argument.owners = owns(pointeeGiven(call.getArg(i)));
      // (The address of an owner, for a function that puts another there.)
      argument.changing = argument.effect == Effect::Update ||
                          argument.effect == Effect::Replace ||
                          changesThrough(call, i);
      arguments.push_back(std::move(argument));
    }
    // `call-alias`: one error per call.
    bool aliased = false;
    for (std::size_t i = 0; i < arguments.size() && !aliased; ++i) {
      if (!arguments[i].changing || arguments[i].reach.empty())
        continue;
      for (std::size_t j = 0; j < arguments.size(); ++j) {
        // (`swap(&a[i], &a[j])`: two elements, as far as their names say.)
        const bool apart = arguments[j].effect != Effect::Borrow &&
                           (arguments[i].effect == Effect::Borrow ||
                            !arguments[i].value.place.named ||
                            !arguments[j].value.place.named);
        if (i == j || arguments[j].effect == Effect::Consume ||
            arguments[j].effect == Effect::Release ||
            arguments[j].effect == Effect::Realloc || apart ||
            !arguments[j].owners || arguments[j].reach.empty() ||
            !overlaps(arguments[i].reach, arguments[j].reach) ||
            unlinksIn(call, static_cast<unsigned>(i)) != nullptr ||
            unlinksIn(call, static_cast<unsigned>(j)) != nullptr ||
            !readsApart(call, static_cast<unsigned>(j)) ||
            touchesApart(flow, call, static_cast<unsigned>(j),
                         arguments[i].reach) ||
            touchesApart(flow, call, static_cast<unsigned>(i),
                         arguments[j].reach) ||
            onlyRefers(call, static_cast<unsigned>(i)) ||
            onlyRefers(call, static_cast<unsigned>(j)))
          continue;
        const clang::Expr *other = call.getArg(static_cast<unsigned>(j));
        const clang::Expr *changed = call.getArg(static_cast<unsigned>(i));
        error(
            other->getExprLoc(), rule::CallAlias,
            "'" + text(other) + "' and '" + text(changed) + "' overlap, and '" +
                calleeName(call) + "' may change owners through argument " +
                std::to_string(i + 1),
            {},
            aliasNote(call, static_cast<unsigned>(i), static_cast<unsigned>(j)),
            takeOutWant(call, static_cast<unsigned>(i),
                        static_cast<unsigned>(j)));
        aliased = true;
        break;
      }
    }
    // An owner consumed by the call is not passed to it again.
    bool twice = false;
    for (unsigned i = 0; i < call.getNumArgs() && !twice; ++i) {
      const Argument &consumed = arguments[i];
      if ((consumed.effect != Effect::Consume &&
           consumed.effect != Effect::Release &&
           consumed.effect != Effect::Realloc) ||
          consumed.value.kind != Value::Kind::Load ||
          !consumed.value.place.owner || !consumed.value.place.named)
        continue;
      for (unsigned j = 0; j < call.getNumArgs(); ++j) {
        const Value &other = arguments[j].value;
        if (i == j || !other.place.known ||
            !consumed.value.place.place.covers(other.place.place))
          continue;
        error(call.getArg(j)->getExprLoc(), rule::OwnerMoved,
              "'" + text(call.getArg(i)) + "' is moved to '" +
                  calleeName(call) + "' (argument " + std::to_string(i + 1) +
                  ") and passed to it again (argument " +
                  std::to_string(j + 1) + ")",
              {},
              "pass a copy, or call it with distinct objects: the callee may "
              "release the first before it reads the second");
        twice = true;
        break;
      }
    }
    const clang::VarDecl *result = resultLocal(call);
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      Argument &argument = arguments[i];
      const clang::Expr *expression = call.getArg(i);
      // A struct passed by value is copied, which moves its owners.
      if (expression->getType()->isRecordType() &&
          holdsOwners(expression->getType())) {
        // (RFC 0064 §4: or lends them.)
        if (isLent(parameterType(call, i))) {
          lendRecord(flow, expression, call);
          continue;
        }
        Taken unused;
        takeRecord(flow, expression, Place{}, How::Moved, &call, unused);
        continue;
      }
      switch (argument.effect) {
      case Effect::Consume:
      case Effect::Release:
      case Effect::Realloc: {
        if (argument.effect == Effect::Consume && !isGiven(call))
          if (const clang::Expr *share = takeShare(flow, expression, &call)) {
            expression = share;
            argument.value = classify(share);
          }
        if (takeNow(flow, argument.value, &call))
          argument.value = classify(expression);
        const Value &value = argument.value;
        if (argument.effect != Effect::Consume)
          checkFamily(flow, value, call, stripCasts(expression));
        noteGiven(flow, call, i, value);
        checkStarted(flow, call, i, value);
        if (value.kind == Value::Kind::OwnedCall &&
            argument.effect == Effect::Consume && leavesWith(call, i) != 0)
          error(expression->getExprLoc(), rule::OwnerLeak,
                "'" + calleeName(call) + "' does not take the block of '" +
                    text(expression) +
                    "' with some results, and nothing "
                    "owns it then",
                {},
                "keep it in a local first, and release that where the result "
                "says so");
        if (value.kind == Value::Kind::Null ||
            value.kind == Value::Kind::OwnedCall)
          break;
        if (value.kind == Value::Kind::Load && value.place.owner) {
          How how = How::Moved;
          if (argument.effect == Effect::Release)
            how = How::Released;
          else if (argument.effect == Effect::Realloc)
            how = How::Realloc;
          const OwnerState given =
              argument.effect == Effect::Consume && value.place.named
                  ? givenUnless(flow, value.place.place, call, i)
                  : OwnerState{};
          moveOut(flow, value.place, stripCasts(expression), how, &call,
                  result);
          if (how == How::Realloc && result == nullptr && value.place.named &&
              reallocatesInPlace(call, expression))
            flow.owners[value.place.place].bits = StatePending;
          giveUnless(flow, value.place.place, given);
          break;
        }
        if (movedBefore(flow, value, expression))
          break;
        if (argument.effect == Effect::Consume) {
          ownerSource(value, expression,
                      "argument " + std::to_string(i + 1) + " of '" +
                          calleeName(call) + "'",
                      {parameterOf(call, i)});
          break;
        }
        if (lost(expression))
          break;
        const std::string from = text(expression);
        std::string note = "release a block through its owner; declare the "
                           "pointer that is responsible for it 'WEAVEC_OWNED'";
        if (value.kind == Value::Kind::Load && value.place.place.path.empty() &&
            llvm::isa<clang::ParmVarDecl>(value.place.place.root))
          note = "take the parameter as 'T *WEAVEC_OWNED " + from +
                 "' if the function releases it";
        else if (linksBack(stripCasts(expression)->getType()))
          note = throughItsLink(stripCasts(expression)->getType());
        error(expression->getExprLoc(), rule::OwnerSource,
              "'" + from + "' is released by '" + calleeName(call) +
                  "' and is not an owner",
              {}, note,
              ownedWant((value.kind == Value::Kind::Load ||
                         value.kind == Value::Kind::Other) &&
                                !besideOwner(expression)
                            ? expression
                            : nullptr));
        break;
      }
      case Effect::Replace:
      case Effect::Update: {
        const Located target = pointeeOf(expression);
        if (!target.known || !target.owner || !checkConst(*expression, call, i))
          break;
        if (target.named) {
          // (Amendment 37: a function of the file that only sets it.)
          const bool sets = argument.effect == Effect::Replace ||
                            summaryOf(call).initializes.contains(i);
          Before before;
          before.note(target.place, stateOf(flow, target.place),
                      flow.owners.contains(target.place));
          if (sets)
            dropCheck(flow, target.place, expression,
                      "is replaced by '" + calleeName(call) + "'");
          else
            useOwner(flow, target, expression);
          leave(flow, target.place, argument.effect == Effect::Replace, call, i,
                {}, before);
          eraseBelow(flow, target.place);
          endBelow(flow, target.place, How::Replaced, &call);
        } else {
          checkPath(target, expression, How::Replaced);
          useAlias(flow, target, expression);
          endUnnamed(flow, target, How::Replaced, &call);
          forget(flow, &target, regionOf(flow, target), StateHolds | StateNull);
        }
        // (The elements of an array, and what is below them.)
        endReach(flow, argument, expression, call);
        break;
      }
      case Effect::Borrow:
        // (A callee that initializes the struct assigns what was moved.)
        if (argument.changing && summaryOf(call).initializes.contains(i))
          argument.owners = false;
        if (argument.owners)
          checkAliases(flow, anchorsOf(flow, argument.value), expression, [&] {
            return cat("'", text(expression), "' is passed to '",
                       calleeName(call), "'");
          });
        if (argument.owners && argument.value.kind == Value::Kind::Load &&
            argument.value.place.named)
          checkWhole(flow, argument.value.place.place.with(StepDeref),
                     expression, [&] {
                       return cat("'", text(expression), "' is passed to '",
                                  calleeName(call), "'");
                     });
        else if (argument.owners &&
                 argument.value.kind == Value::Kind::Address &&
                 argument.value.place.named)
          checkWhole(flow, argument.value.place.place, expression, [&] {
            return cat("'", text(expression), "' is passed to '",
                       calleeName(call), "'");
          });
        if (argument.changing) {
          const Before before = ownersBefore(flow, argument.value);
          checkInitialized(flow, call, i, argument.value);
          if (argument.value.kind == Value::Kind::Address &&
              argument.value.place.storage &&
              !argument.value.place.storage->below &&
              !argument.value.place.named)
            flow.emptied.insert(argument.value.place.storage->place);
          else
            for (const Anchor &reach : argument.reach)
              flow.emptied.insert(reach.place);
          // (RFC 0062: given a reference, what is borrowed is kept.)
          eachArm(*expression, [&](const clang::Expr &arm) {
            (void)checkConst(arm, call, i);
          });
          endReach(flow, argument, expression, call);
          forget(flow, nullptr,
                 argument.value.kind == Value::Kind::Conditional ||
                         argument.value.kind == Value::Kind::Other
                     ? argument.reach
                     : anchorsOf(flow, argument.value),
                 StateHolds | StateNull);
          leaveToCallee(flow, argument.value, isDrops(parameterType(call, i)),
                        call, i, before);
        }
        break;
      }
    }
    // (Amendment 102: what it changed other than below a local.)
    for (const Argument &each : arguments) {
      if (!each.changing)
        continue;
      const clang::VarDecl *given = each.value.kind == Value::Kind::Load &&
                                            each.value.place.place.path.empty()
                                        ? each.value.place.place.root
                                        : nullptr;
      const auto found = flow.borrows.find(given);
      const llvm::SmallVector<const clang::VarDecl *, 2> above =
          given == nullptr || found == flow.borrows.end()
              ? llvm::SmallVector<const clang::VarDecl *, 2>{}
              : found->second.above;
      for (auto &[variable, borrow] : flow.borrows)
        if (variable != given && !llvm::is_contained(above, variable))
          borrow.above.clear();
    }
    lendKept(flow, call);
    endUnlinked(flow, call);
    countedBy(flow, call);
  }

  /// Amendment 75: the results (`Result…`) with which a function leaves the
  /// block of its parameter `i`, an owner, to whoever called it: with each of
  /// the others it took it. None if one result says both.
  /// `taken`: those others.
  [[nodiscard]] static unsigned leavesWith(const OwnerSummary &made, unsigned i,
                                           unsigned *taken = nullptr) {
    unsigned left = 0;
    unsigned took = 0;
    for (const auto &[result, outcome] : llvm::enumerate(made.outcomes)) {
      const auto found = outcome.owned.find(i);
      if (!made.settled || !outcome.seen || found == outcome.owned.end())
        continue;
      const bool gone = (found->second & (StateMoved | StatePending)) != 0;
      if ((found->second & StateHolds) != 0) {
        if (gone)
          return 0;
        left |= 1U << result;
      } else if (gone) {
        took |= 1U << result;
      }
    }
    if (taken != nullptr)
      *taken = took;
    return took != 0 ? left : 0;
  }
  /// RFC 0063: or as the declaration of its parameter says.
  [[nodiscard]] unsigned leavesWith(const clang::CallExpr &call, unsigned i,
                                    unsigned *taken = nullptr) const {
    if (const std::optional<unsigned> takes =
            ownedIf(parameterType(call, i), ast)) {
      if (taken != nullptr)
        *taken = *takes;
      return ResultAny & ~*takes;
    }
    return leavesWith(call.getDirectCallee(), i, taken);
  }
  [[nodiscard]] unsigned leavesWith(const clang::FunctionDecl *callee,
                                    unsigned i,
                                    unsigned *taken = nullptr) const {
    // (Where no caller gives it up afterwards, the function is to take it.)
    const unsigned left = leavesWith(summaryOf(callee), i, taken);
    return left != 0 && onlyCalled(callee) &&
                   uses().givenUpAfter.contains({callee->getCanonicalDecl(), i})
               ? left
               : 0;
  }

  /// Amendment 72: whether `callee` leaves the block of its parameter `i`,
  /// which it takes out of the place that owns it, to whoever calls it: on
  /// every path, and every call of it is in this file.
  [[nodiscard]] bool leavesToCaller(const clang::FunctionDecl *callee,
                                    unsigned i) const {
    const clang::FunctionDecl *definition = definitionOf(callee);
    if (definition == nullptr)
      return false;
    const OwnerSummary &made = summaryOf(definition);
    const auto found = made.unlinks.find(i);
    return made.settled && found != made.unlinks.end() &&
           !found->second.stays &&
           found->second.end == OwnerSummary::Unlink::End::Left &&
           onlyCalled(definition);
  }

  /// How the functions of this file are used.
  [[nodiscard]] const OwnerSummaries::Uses &uses() const {
    if (!summaries.uses) {
      UseFinder finder;
      finder.TraverseDecl(ast.getTranslationUnitDecl());
      finder.handOn();
      summaries.uses = std::move(finder.uses);
    }
    return *summaries.uses;
  }

  /// Whether every use of `callee` is a call in this file.
  [[nodiscard]] bool onlyCalled(const clang::FunctionDecl *callee) const {
    const clang::FunctionDecl *definition = definitionOf(callee);
    if (definition == nullptr || definition->isExternallyVisible())
      return false;
    return !uses().addressTaken.contains(definition->getCanonicalDecl());
  }

  /// Amendment 70: whether the function that `call` calls takes the block of
  /// its parameter `i` out of the place that owns it (null: no), and what it
  /// does with it.
  [[nodiscard]] const OwnerSummary::Unlink *
  unlinksIn(const clang::CallExpr &call, unsigned i) const {
    const OwnerSummary &callee = summaryOf(call);
    const auto found = callee.unlinks.find(i);
    return callee.settled && found != callee.unlinks.end() ? &found->second
                                                           : nullptr;
  }

  /// Amendment 75: `call` is given the block of `place` as its argument `i`:
  /// if it does not take it with some results, the state that says so, for
  /// `giveUnless`.
  [[nodiscard]] OwnerState givenUnless(const Flow &flow, const Place &place,
                                       const clang::CallExpr &call,
                                       unsigned i) const {
    OwnerState given;
    given.backWith = leavesWith(call, i, &given.takenWith);
    if (given.backWith == 0)
      return given;
    given.givenTo = &call;
    const OwnerState was = stateOf(flow, place);
    given.bits = was.bits;
    given.since = was.since;
    llvm::SmallVector<Place, 8> fields;
    partsOf(place, fields);
    const bool empty =
        place.path.empty() && llvm::all_of(fields, [&](const Place &field) {
          return stateOf(flow, field).bits == StateNull;
        });
    // (RFC 0063: a function that its declaration speaks for leaves it as it
    // was.)
    const bool stated = ownedIf(parameterType(call, i), ast).has_value();
    bool changed = false;
    bool filled = stated;
    for (const auto &[result, outcome] :
         llvm::enumerate(summaryOf(call).outcomes))
      if (!stated && (given.backWith & (1U << result)) != 0) {
        changed = changed || outcome.changed.contains(i);
        filled = filled || outcome.filled.contains(i);
      }
    if (!filled || (!changed && empty)) {
      given.parts = OwnerState::Parts::Empty;
    } else if (!changed) {
      given.parts = OwnerState::Parts::Same;
      GivenParts parts;
      parts.fresh = was.fresh;
      const Place below = place.with(StepDeref);
      for (const auto &[each, state] : flow.owners)
        if (below.covers(each))
          parts.owners.emplace(each, state);
      given.before = std::make_shared<const GivenParts>(std::move(parts));
    }
    return given;
  }
  static void giveUnless(Flow &flow, const Place &place,
                         const OwnerState &given) {
    const auto state = flow.owners.find(place);
    if (given.backWith == 0 || state == flow.owners.end() ||
        state->second.bits != StateMoved)
      return;
    state->second.bits |= given.bits & (StateHolds | StateNull);
    state->second.since = given.since;
    state->second.givenTo = given.givenTo;
    state->second.backWith = given.backWith;
    state->second.takenWith = given.takenWith;
    state->second.parts = given.parts;
    state->second.before = given.before;
  }

  //===--------------------------------------------------------------------===//
  // Shares: structs that count their owners (RFC 0064)
  //===--------------------------------------------------------------------===//

  /// Whether a parameter of `type` is a struct that is only lent.
  [[nodiscard]] bool isLent(clang::QualType type) const {
    return !type.isNull() && type->isRecordType() && holdsOwners(type) &&
           hasAnnotation(annotationsOf(type, ast), BorrowedAnnotation);
  }

  /// The function of the program that counts a share of a struct and returns
  /// it, if one does (`struct obj *WEAVEC_OWNED obj_ref(struct obj *o)`).
  [[nodiscard]] const clang::FunctionDecl *
  sharingFunction(clang::QualType pointer) const {
    const auto same = [&](clang::QualType type) {
      return type->isPointerType() &&
             clang::ASTContext::hasSameUnqualifiedType(
                 type->getPointeeType(), pointer->getPointeeType());
    };
    for (const clang::Decl *each : ast.getTranslationUnitDecl()->decls())
      if (const auto *candidate = llvm::dyn_cast<clang::FunctionDecl>(each);
          candidate != nullptr && candidate->getNumParams() == 1 &&
          candidate->getCanonicalDecl() != function.getCanonicalDecl() &&
          same(candidate->getReturnType()) &&
          isOwnerType(candidate->getReturnType()) &&
          same(candidate->getParamDecl(0)->getType()) &&
          !isOwnerType(candidate->getParamDecl(0)->getType()))
        return candidate;
    return nullptr;
  }
  /// `o->refs`, and `r->base.refs` of `&r->base`.
  static std::string memberOf(llvm::StringRef pointer,
                              const std::string &member) {
    return pointer.consume_front("&") ? cat(pointer.str(), ".", member)
                                      : cat(pointer.str(), "->", member);
  }

  /// What to write for one more share of what `pointer` points to; nothing if
  /// its struct does not count its owners.
  [[nodiscard]] std::string shareNote(clang::QualType pointer,
                                      const std::string &name) const {
    const clang::FieldDecl *count =
        pointer.isNull() || !pointer->isPointerType()
            ? nullptr
            : refcountOf(pointer->getPointeeType());
    if (count == nullptr)
      return {};
    const clang::FunctionDecl *shares = sharingFunction(pointer);
    return shares != nullptr
               ? cat("count a share of it: '", shares->getNameAsString(), "(",
                     name, ")'")
               : cat("count a share of it first: '",
                     memberOf(name, count->getNameAsString()), "++;'");
  }
  [[nodiscard]] std::string shareNote(const clang::Expr *source) const {
    return shareNote(source->IgnoreParenCasts()->getType(), text(source));
  }

  /// §4: `source`, or a part of it, is copied out of the parameter that lends
  /// it: a share of each block that the function counted.
  void takeShares(Flow &flow, const clang::Expr *source,
                  const clang::VarDecl *lent, llvm::ArrayRef<Place> fields,
                  How how, const clang::Stmt *by) {
    const std::optional<std::string> base = spelledPlace(source);
    const std::string name = text(source);
    for (const Place &field : fields) {
      std::string key = base.value_or(std::string());
      for (const std::uintptr_t step : field.path)
        key += step == StepDeref || step == StepIndex
                   ? std::string("[]")
                   : cat(".", fieldOf(step)->getNameAsString());
      const clang::QualType type = fieldOf(field.path.back())->getType();
      const auto counted = flow.counted.find(key);
      if (counted != flow.counted.end() &&
          (counted->second.none || counted->second.least > 0)) {
        if (counted->second.most > 0)
          --counted->second.most;
        if (counted->second.least > 0)
          --counted->second.least;
        if (counted->second.most == 0 && !counted->second.none)
          flow.counted.erase(counted);
        continue;
      }
      const std::string inner = cat(name, text(field, 0));
      const std::string share = shareNote(type, inner);
      error(source->getExprLoc(), rule::OwnerSource,
            cat("'", lent->getName().str(), "' is lent for this call, and '",
                inner, "' is ", described(how, by), " as an owner"),
            {},
            share.empty() ? "copy the block, or take the parameter without "
                            "'WEAVEC_BORROWED' if the function keeps it"
                          : share);
      return;
    }
  }

  /// RFC 0064 §5: whether the function only looks at `parameter`, a struct
  /// with owners that it takes by value, or returns it with shares of its own.
  [[nodiscard]] bool onlyLent(const clang::ValueDecl *parameter) const {
    const auto *own = llvm::dyn_cast_or_null<clang::ParmVarDecl>(parameter);
    const auto *in =
        own == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::FunctionDecl>(own->getDeclContext());
    if (in == nullptr || !in->doesThisDeclarationHaveABody() ||
        ast.getLangOpts().CPlusPlus || !own->getType()->isRecordType() ||
        !holdsOwners(own->getType()) || isLent(own->getType()))
      return false;
    const clang::ParentMap above(in->getBody());
    bool counted = false;
    forEachStatement(in->getBody(), [&](const clang::Stmt *each) {
      const std::optional<CountStep> step = countStep(*each, ast);
      counted =
          counted || (step && step->by > 0 && mentions(step->object, *own));
    });
    bool only = true;
    forEachStatement(in->getBody(), [&](const clang::Stmt *each) {
      // (One that gives a share up, or a part of it to an owner.)
      if (const std::optional<CountStep> step = countStep(*each, ast))
        only = only && (step->by > 0 || !mentions(step->object, *own));
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each))
        for (unsigned i = 0; i < call->getNumArgs(); ++i)
          only = only && (effectOf(*call, i) == Effect::Borrow ||
                          !mentions(call->getArg(i), *own));
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(each);
      if (named == nullptr || named->getDecl() != own)
        return;
      const clang::Stmt *parent = above.getParentIgnoreParenImpCasts(
          // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
          const_cast<clang::DeclRefExpr *>(named));
      if (llvm::isa_and_nonnull<clang::MemberExpr>(parent) ||
          (counted && llvm::isa_and_nonnull<clang::ReturnStmt>(parent)))
        return;
      const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(parent);
      for (unsigned i = 0; call != nullptr && i < call->getNumArgs(); ++i)
        if (call->getArg(i)->IgnoreParenImpCasts() == named &&
            isLent(parameterType(*call, i)))
          return;
      only = false;
    });
    return only;
  }
  /// The fix where a struct with owners was given by value to a function that
  /// only looks at it.
  [[nodiscard]] std::optional<Want> lentTo(const clang::Stmt *cause,
                                           const Place &inner) const {
    const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(cause);
    const clang::FunctionDecl *callee =
        call == nullptr ? nullptr : definitionOf(call->getDirectCallee());
    for (unsigned i = 0; callee != nullptr && i < call->getNumArgs() &&
                         i < callee->getNumParams();
         ++i) {
      const clang::Expr *given = call->getArg(i)->IgnoreParenImpCasts();
      if (!given->getType()->isRecordType() || !given->isLValue())
        continue;
      if (const Located from = placeOf(given);
          from.known && from.place.covers(inner) &&
          onlyLent(callee->getParamDecl(i)))
        return lentWant(callee->getParamDecl(i));
    }
    return std::nullopt;
  }
  [[nodiscard]] static Want lentWant(const clang::ValueDecl *parameter) {
    return {.kind = Want::Kind::Lent, .declaration = parameter, .subjects = {}};
  }

  /// §4: `argument`, a struct with owners, is lent to `call`.
  void lendRecord(Flow &flow, const clang::Expr *argument,
                  const clang::CallExpr &call) {
    const clang::Expr *value = recordValue(argument);
    const auto *cast = llvm::dyn_cast<clang::CastExpr>(value);
    if (cast == nullptr) {
      if (llvm::isa<clang::CallExpr>(value))
        error(argument->getExprLoc(), rule::OwnerLeak,
              cat("the result of '",
                  calleeName(*llvm::cast<clang::CallExpr>(value)),
                  "' holds owners, and '", calleeName(call),
                  "' only borrows it"),
              {}, "store it in a local, and release what it owns");
      return;
    }
    const clang::Expr *lvalue = cast->getSubExpr();
    const Located from = placeOf(lvalue);
    if (from.known && from.named)
      checkWhole(flow, from.place, lvalue, [&] {
        return cat("'", text(lvalue), "' is lent to '", calleeName(call), "'");
      });
  }

  /// A call that stands for `step`: of a function that takes the share its
  /// argument is unless the count is zero then (`int f(T *WEAVEC_OWNED_IF(
  /// return != 0))`), or of one that returns another (`T *WEAVEC_OWNED f(T
  /// *)`). Errors name it by what the program wrote.
  [[nodiscard]] const clang::CallExpr *standFor(const CountStep &step) const {
    const clang::QualType object = step.object->getType();
    const auto owned = [&](llvm::StringRef condition) {
      clang::Expr *argument =
          condition.empty()
              ? nullptr
              : clang::StringLiteral::Create(
                    ast, condition, clang::StringLiteralKind::Ordinary, false,
                    ast.getStringLiteralArrayType(
                        ast.CharTy, static_cast<unsigned>(condition.size())),
                    clang::SourceLocation());
      return ast.getAttributedType(
          clang::AnnotateTypeAttr::CreateImplicit(
              ast, OwnedAnnotation, argument == nullptr ? nullptr : &argument,
              argument == nullptr ? 0 : 1),
          object, object);
    };
    const bool gives = step.by < 0;
    const clang::QualType parameter = gives ? owned("return != 0") : object;
    const clang::QualType result = gives ? ast.IntTy : owned("");
    const clang::QualType type = ast.getFunctionType(
        result, {parameter}, clang::FunctionProtoType::ExtProtoInfo());
    const clang::SourceLocation at = step.object->getBeginLoc();
    clang::FunctionDecl *callee = clang::FunctionDecl::Create(
        ast, ast.getTranslationUnitDecl(), at, at,
        clang::DeclarationName(&ast.Idents.get(text(step.at))), type,
        ast.getTrivialTypeSourceInfo(type), clang::SC_Extern);
    callee->setParams({clang::ParmVarDecl::Create(
        ast, callee, at, at, nullptr, parameter,
        ast.getTrivialTypeSourceInfo(parameter), clang::SC_None, nullptr)});
    callee->setImplicit();
    auto *reference =
        clang::DeclRefExpr::Create(ast, clang::NestedNameSpecifierLoc(), {},
                                   callee, false, at, type, clang::VK_LValue);
    auto *called = clang::ImplicitCastExpr::Create(
        ast, ast.getPointerType(type), clang::CK_FunctionToPointerDecay,
        reference, nullptr, clang::VK_PRValue, clang::FPOptionsOverride());
    return clang::CallExpr::Create(
        ast, called,
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        {const_cast<clang::Expr *>(step.object)}, result, clang::VK_PRValue,
        step.object->getEndLoc(), clang::FPOptionsOverride());
  }

  /// Whether `call` counts one more share of its argument `i` for this
  /// function (§3).
  [[nodiscard]] bool countsFor(const clang::CallExpr &call, unsigned i) const {
    const clang::QualType type = parameterType(call, i);
    if (type.isNull() || !type->isPointerType())
      return false;
    if (hasAnnotation(annotationsOf(type, ast), SharesAnnotation))
      return true;
    const clang::FunctionDecl *definition =
        definitionOf(call.getDirectCallee());
    if (definition == nullptr || !onlyCalled(definition) ||
        refcountOf(type->getPointeeType()) == nullptr)
      return false;
    const OwnerSummary &made = summaryOf(definition);
    const auto found = made.shares.find(i);
    return made.settled && found != made.shares.end() && found->second;
  }

  /// What the statement `each` counts, if that is all it does: also under a
  /// test of the pointer, or in the block of a macro.
  [[nodiscard]] const Count *countedAlone(const clang::Stmt *each) const {
    while (each != nullptr) {
      if (const auto *expression = llvm::dyn_cast<clang::Expr>(each)) {
        const auto found = countSteps.find(expression->IgnoreParenCasts());
        return found == countSteps.end() ? nullptr : &found->second;
      }
      if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(each))
        each = block->size() == 1 ? block->body_front() : nullptr;
      else if (const auto *loop = llvm::dyn_cast<clang::DoStmt>(each))
        each = loop->getCond()->isIntegerConstantExpr(ast) &&
                       loop->getCond()->EvaluateKnownConstInt(ast).isZero()
                   ? loop->getBody()
                   : nullptr;
      else if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(each))
        each = branch->getElse() == nullptr &&
                       spelledPlace(branch->getCond()).has_value()
                   ? branch->getThen()
                   : nullptr;
      else
        each = nullptr;
    }
    return nullptr;
  }

  /// Every change of a count, and the assignments that take a share which the
  /// statements after them count (`h->obj = o; o->refs++;`).
  void findCounts(const clang::Stmt *body) {
    if (ast.getLangOpts().CPlusPlus)
      return;
    forEachStatement(body, [&](const clang::Stmt *each) {
      std::optional<CountStep> step = countStep(*each, ast);
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
          !step && call != nullptr)
        for (unsigned i = 0; i < call->getNumArgs() && !step; ++i)
          if (countsFor(*call, i))
            step = CountStep{.at = call, .object = call->getArg(i), .by = 1};
      if (!step)
        return;
      relevant = true;
      const auto [added, first] =
          countSteps.try_emplace(each, Count{.step = *step});
      if (!first)
        return;
      added->second.call = standFor(*step);
      added->second.left = step->by;
      if (step->by < 0)
        givenAway.try_emplace(added->second.call, &added->second);
      else if (const std::optional<std::string> name =
                   spelledPlace(step->object))
        countedNames.insert(*name);
    });
    if (countedNames.empty())
      return;
    forEachStatement(body, [&](const clang::Stmt *each) {
      const auto *block = llvm::dyn_cast<clang::CompoundStmt>(each);
      if (block == nullptr)
        return;
      const llvm::SmallVector<const clang::Stmt *, 16> all(block->body());
      for (std::size_t k = 1; k < all.size(); ++k)
        if (const Count *count = countedAlone(all[k]);
            count != nullptr && count->step.by > 0)
          takenBefore(llvm::ArrayRef(all).take_front(k), *count);
    });
  }

  /// The assignments at the end of `before` that take what `count` counts.
  void takenBefore(llvm::ArrayRef<const clang::Stmt *> before,
                   const Count &count) {
    Count &mine = countSteps.at(count.step.at);
    const std::optional<std::string> name = spelledPlace(mine.step.object);
    for (; name && mine.left > 0 && !before.empty();
         before = before.drop_back()) {
      const clang::Stmt *statement = before.back();
      if (countedAlone(statement) != nullptr)
        continue;
      if (const auto *declaration =
              llvm::dyn_cast<clang::DeclStmt>(statement)) {
        const auto *variable =
            declaration->isSingleDecl()
                ? llvm::dyn_cast<clang::VarDecl>(declaration->getSingleDecl())
                : nullptr;
        const clang::Expr *init =
            variable == nullptr ? nullptr : variable->getInit();
        if (init == nullptr || !isOwnerVariable(*variable) ||
            (spelledPlace(init) != name &&
             spelledPlace(nameOf(*variable)) != name))
          return;
        takenFirst.try_emplace(declaration, mine.call);
        --mine.left;
        continue;
      }
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(statement);
      if (assign == nullptr || assign->getOpcode() != clang::BO_Assign)
        return;
      const clang::VarDecl *local = localOf(assign->getLHS());
      const bool into = spelledPlace(assign->getLHS()) == name;
      if (assign->getType()->isPointerType() &&
          (into || spelledPlace(assign->getRHS()) == name) &&
          (local == nullptr || isOwnerVariable(*local))) {
        if (takenFirst.try_emplace(assign, mine.call).second)
          --mine.left;
      } else if (into || !assign->HasSideEffects(ast, false)) {
        return;
      }
      bool calls = false;
      forEachStatement(assign, [&](const clang::Stmt *part) {
        calls = calls || llvm::isa<clang::CallExpr>(part);
      });
      if (into || calls)
        return;
    }
  }

  /// §2, *No other write*: what the program does to a count that no rule
  /// follows.
  void checkCounts(const clang::Stmt *body) {
    if (ast.getLangOpts().CPlusPlus)
      return;
    const llvm::SaveAndRestore<bool> reporting(emit, true);
    forEachStatement(body, [&](const clang::Stmt *each) {
      const auto *expression = llvm::dyn_cast<clang::Expr>(each);
      if (expression == nullptr)
        return;
      if (const std::optional<CountStep> step = countStep(*each, ast)) {
        if (step->by < -1)
          error(expression->getExprLoc(), rule::OwnerCount,
                cat("'", text(expression), "' gives up more than one share, ",
                    "and '", text(step->object), "' is one"),
                {}, "give each up through the owner that is it");
        return;
      }
      const auto wrong = [&](const clang::Expr *count) {
        const std::string name = text(count);
        error(expression->getExprLoc(), rule::OwnerCount,
              cat("'", name, "' counts owners, and this changes it in a way ",
                  "that says nothing of them"),
              {},
              cat("count one more with '", name, "++' and one less with '--",
                  name, "'; a new block starts with '", name, " = 1'"));
      };
      if (const std::optional<CountSet> set = countSet(*each)) {
        clang::Expr::EvalResult value;
        if (!set->value->EvaluateAsInt(value, ast))
          wrong(llvm::isa<clang::BinaryOperator>(each)
                    ? llvm::cast<clang::BinaryOperator>(each)->getLHS()
                    : set->object);
        return;
      }
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
          assign != nullptr && assign->isCompoundAssignmentOp() &&
          countPlace(assign->getLHS())) {
        wrong(assign->getLHS());
      } else if (const auto *address =
                     llvm::dyn_cast<clang::UnaryOperator>(each);
                 address != nullptr &&
                 address->getOpcode() == clang::UO_AddrOf &&
                 countPlace(address->getSubExpr())) {
        const clang::Stmt *parent = parents.getParentIgnoreParenCasts(
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
            const_cast<clang::UnaryOperator *>(address));
        const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(parent);
        const clang::FunctionDecl *callee =
            call == nullptr ? nullptr : call->getDirectCallee();
        if (!llvm::isa_and_nonnull<clang::AtomicExpr>(parent) &&
            (callee == nullptr || callee->getBuiltinID() == 0))
          wrong(address->getSubExpr());
      }
    });
  }

  /// The share of `source` that the function counted for `by`, which takes
  /// one: the call that stands for it; null if it counted none.
  const clang::Expr *takeShare(Flow &flow, const clang::Expr *source,
                               const clang::Stmt *by) {
    if (const auto first = takenFirst.find(by); first != takenFirst.end())
      return first->second;
    if (flow.counted.empty())
      return nullptr;
    const std::optional<std::string> name = spelledPlace(source);
    const auto found = name ? flow.counted.find(*name) : flow.counted.end();
    if (found == flow.counted.end() || found->second.least == 0)
      return nullptr;
    const clang::CallExpr *share = found->second.share;
    --found->second.least;
    if (--found->second.most == 0)
      flow.counted.erase(found);
    return share;
  }

  /// `if (--o->refs == 0) f(o);`, or `if (o && --o->refs == 0) f(o);`: what
  /// gives a share up and the block with the last one, as one call would: `o`.
  [[nodiscard]] const clang::Expr *
  droppedBy(const clang::Stmt *statement) const {
    if (countSteps.empty() || statement == nullptr ||
        llvm::isa<clang::Expr>(statement))
      return nullptr;
    const clang::Expr *shared = nullptr;
    unsigned releases = 0;
    bool only = true;
    const std::function<void(const clang::Stmt *)> visit =
        [&](const clang::Stmt *each) {
          if (const auto *block =
                  llvm::dyn_cast_or_null<clang::CompoundStmt>(each)) {
            for (const clang::Stmt *part : block->body())
              visit(part);
          } else if (const auto *loop =
                         llvm::dyn_cast_or_null<clang::DoStmt>(each)) {
            clang::Expr::EvalResult again;
            only = only && loop->getCond()->EvaluateAsInt(again, ast) &&
                   again.Val.getInt().isZero();
            visit(loop->getBody());
          } else if (const auto *branch =
                         llvm::dyn_cast_or_null<clang::IfStmt>(each)) {
            only = only && branch->getElse() == nullptr;
            forEachStatement(branch->getCond(), [&](const clang::Stmt *part) {
              const auto step = countSteps.find(part);
              if (step == countSteps.end() || step->second.step.by > 0)
                return;
              only = only && shared == nullptr;
              shared = step->second.step.object->IgnoreParenCasts();
            });
            visit(branch->getThen());
          } else if (const auto *call =
                         llvm::dyn_cast_or_null<clang::CallExpr>(each);
                     call != nullptr && call->getNumArgs() == 1 &&
                     shared != nullptr && releases == 0) {
            const Effect effect = effectOf(*call, 0);
            only = only &&
                   (effect == Effect::Release || effect == Effect::Consume) &&
                   sameSlot(call->getArg(0), shared);
            ++releases;
          } else {
            only = false;
          }
        };
    visit(statement);
    return only && releases == 1 ? shared : nullptr;
  }

  /// Whether `by` runs only where the share of `slot`, a place that is not
  /// followed, was the last: `if (--a[i]->refs == 0) free(a[i]);`.
  [[nodiscard]] bool underLast(const clang::Expr *slot,
                               const clang::Stmt *by) const {
    if (countSteps.empty() || by == nullptr)
      return false;
    const auto last = [&](const clang::Expr *each) {
      each = each->IgnoreParenImpCasts();
      bool not0 = false;
      if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(each);
          unary != nullptr && unary->getOpcode() == clang::UO_LNot) {
        not0 = true;
        each = unary->getSubExpr()->IgnoreParenImpCasts();
      }
      const auto *compared = llvm::dyn_cast<clang::BinaryOperator>(each);
      clang::Expr::EvalResult value;
      if (!not0 && compared != nullptr &&
          compared->getOpcode() == clang::BO_EQ &&
          compared->getRHS()->EvaluateAsInt(value, ast))
        each = compared->getLHS()->IgnoreParenImpCasts();
      else if (!not0)
        return false;
      const auto step = countSteps.find(each);
      return step != countSteps.end() && step->second.step.by == -1 &&
             sameSlot(step->second.step.object, slot) &&
             (not0 ? !step->second.step.before
                   : value.Val.getInt() == (step->second.step.before ? 1 : 0));
    };
    const std::function<bool(const clang::Expr *)> within =
        [&](const clang::Expr *condition) {
          const auto *both = llvm::dyn_cast<clang::BinaryOperator>(
              condition->IgnoreParenImpCasts());
          return both != nullptr && both->getOpcode() == clang::BO_LAnd
                     ? within(both->getLHS()) || within(both->getRHS())
                     : last(condition);
        };
    const clang::Stmt *below = by;
    for (const clang::Stmt *each = parents.getParent(by); each != nullptr;
         below = each, each = parents.getParent(each))
      if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(each);
          branch != nullptr && branch->getThen() == below &&
          within(branch->getCond()))
        return true;
    return false;
  }

  /// The statement that gives up the share of `slot` which `by` is part of,
  /// and what it does with the last one.
  [[nodiscard]] const clang::Stmt *dropAround(const clang::Expr *slot,
                                              const clang::Stmt *by) const {
    const clang::Stmt *at = by;
    if (const auto given = givenAway.find(llvm::dyn_cast<clang::CallExpr>(by));
        given != givenAway.end())
      at = given->second->step.at;
    else if (countSteps.empty())
      return nullptr;
    const clang::Stmt *whole = nullptr;
    for (const clang::Stmt *each = at; each != nullptr;
         each = parents.getParent(each)) {
      if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(each)) {
        bool tests = false;
        forEachStatement(branch->getCond(), [&](const clang::Stmt *part) {
          const auto step = countSteps.find(part);
          tests =
              tests || (step != countSteps.end() && step->second.step.by < 0 &&
                        sameSlot(step->second.step.object, slot));
        });
        if (tests)
          whole = branch;
      } else if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(each);
                 whole != nullptr && block != nullptr && block->size() == 1) {
        whole = block;
      } else if (const auto *loop = llvm::dyn_cast<clang::DoStmt>(each);
                 whole != nullptr && loop != nullptr &&
                 loop->getBody() == whole) {
        whole = loop;
      } else if (whole != nullptr) {
        break;
      }
    }
    // (The body of a function or of a loop is no statement of a list.)
    while (const auto *block =
               llvm::dyn_cast_or_null<clang::CompoundStmt>(whole))
      whole = block->body_front();
    return whole;
  }

  /// Whether `call` stands for a change that gives a share up; whether its
  /// value is the count before that.
  [[nodiscard]] bool isGiven(const clang::CallExpr &call) const {
    return givenAway.contains(&call);
  }
  [[nodiscard]] bool givesShare(const clang::Stmt *by) const {
    const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(by);
    return call != nullptr && isGiven(*call);
  }
  /// `place` may have been the last share, which nothing tests: whether that is
  /// the error.
  bool untested(const OwnerState &state, const Place &place,
                clang::SourceLocation at) {
    if (state.givenTo == nullptr || !isGiven(*state.givenTo))
      return false;
    const CountStep &step = givenAway.at(state.givenTo)->step;
    const std::string name = text(place);
    std::string test = text(step.at);
    if (step.atomic && step.before)
      test += " == 1";
    else
      test = cat("--", memberOf(name, step.field->getNameAsString()), " == 0");
    error(step.at->getExprLoc(), rule::OwnerCount,
          cat("'", text(step.at), "' may give up the last share of '", name,
              "', and nothing releases the block then"),
          at,
          cat("test the count: 'if (", test, ")', and release '", name,
              "' there"));
    return true;
  }
  [[nodiscard]] bool countsBefore(const clang::CallExpr &call) const {
    const auto found = givenAway.find(&call);
    return found != givenAway.end() && found->second->step.before;
  }
  [[nodiscard]] const clang::CallExpr *givenShare(const clang::Expr &e) const {
    const auto found = countSteps.find(&e);
    return found == countSteps.end() || found->second.step.by > 0
               ? nullptr
               : found->second.call;
  }

  /// `resultsWhere`; a count is never less than zero.
  [[nodiscard]] unsigned sharesWhere(const clang::CallExpr &call,
                                     clang::BinaryOperatorKind op,
                                     const llvm::APSInt &value) const {
    const unsigned results = resultsWhere(op, value);
    const unsigned natural = results & ~ResultNegative;
    return isGiven(call) && natural != 0 ? natural : results;
  }

  /// Whether `at` reads the pointer of `o->refs` right after `o->refs--;`,
  /// which another thread does not change.
  [[nodiscard]] bool readsCount(const OwnerState &state,
                                const clang::Expr *at) const {
    if (state.givenTo == nullptr || !isGiven(*state.givenTo))
      return false;
    const clang::Stmt *parent = parents.getParentIgnoreParenCasts(at);
    while (const auto *member =
               llvm::dyn_cast_or_null<clang::MemberExpr>(parent)) {
      if (const std::optional<CountPlace> place = countPlace(member))
        return !place->field->getType()->isAtomicType() &&
               !givenAway.at(state.givenTo)->step.atomic;
      parent = parents.getParentIgnoreParenCasts(member);
    }
    return false;
  }

  /// `statement` changes a count: whether that is all it does.
  bool changesCount(Flow &flow, const clang::Stmt &statement) {
    if (const auto found = countSteps.find(&statement);
        found != countSteps.end()) {
      const Count &count = found->second;
      const auto *call = llvm::dyn_cast<clang::CallExpr>(&statement);
      if (call != nullptr && count.step.field == nullptr)
        return false; // (`countedBy`, once its arguments were looked at.)
      if (count.step.by > 0)
        countUp(flow, count);
      else
        countDown(flow, count);
      return true;
    }
    if (const std::optional<CountSet> set = countSet(statement))
      noteCountSet(flow, set->object);
    return false;
  }

  /// The count of the block that `object` points to is set.
  void noteCountSet(Flow &flow, const clang::Expr *object) {
    // (`&r->base`, where the count is in `base`.)
    if (const auto *address =
            llvm::dyn_cast<clang::UnaryOperator>(object->IgnoreParenCasts());
        address != nullptr && address->getOpcode() == clang::UO_AddrOf &&
        refcountOf(address->getSubExpr()->getType()) != nullptr) {
      const clang::Expr *at = address->getSubExpr()->IgnoreParens();
      while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(at)) {
        at = member->getBase()->IgnoreParens();
        if (member->isArrow()) {
          object = at;
          break;
        }
      }
    }
    const Value value = classify(object);
    if (value.kind != Value::Kind::Load || !value.place.owner ||
        !value.place.named)
      return;
    if (const auto found = flow.owners.find(value.place.place);
        found != flow.owners.end() && found->second.shared == Shared::Unset)
      found->second.shared = Shared::Whole;
  }

  void countUp(Flow &flow, const Count &count) {
    // (Of more than that, the function names each owner it gives one.)
    constexpr int MaxCounted = 64;
    const Value value = classify(count.step.object);
    if (value.kind == Value::Kind::Load && value.place.owner &&
        value.place.named) {
      OwnerState state = stateOf(flow, value.place.place);
      if (state.shared != Shared::Unset)
        state.shared = Shared::Share;
      flow.owners[value.place.place] = std::move(state);
    }
    if (count.left == 0)
      return;
    const std::optional<std::string> name = spelledPlace(count.step.object);
    if (!name) {
      error(count.step.at->getExprLoc(), rule::OwnerCount,
            cat("'", text(count.step.at), "' counts a share of a pointer that ",
                "has no name here, and no owner can take it"),
            {},
            cat("name it first: '",
                shownType(count.step.object->getType()->getPointeeType(), ast),
                " *", unusedName("shared"), " = ", text(count.step.object),
                ";'"));
      return;
    }
    Flow::Counted &all = flow.counted[*name];
    all.none = false;
    all.least = std::min(all.least + count.left, MaxCounted);
    all.most = std::min(all.most + count.left, MaxCounted);
    all.at = count.step.at;
    all.object = count.step.object;
    all.share = count.call;
  }

  void countDown(Flow &flow, const Count &count) {
    const clang::Expr *object = count.step.object;
    const Value value = classify(object);
    if (value.kind != Value::Kind::Load || !value.place.owner) {
      // (One that the function counted and gave nobody.)
      if (const auto found =
              flow.counted.find(spelledPlace(object).value_or(std::string()));
          found != flow.counted.end() && found->second.least > 0) {
        --found->second.least;
        if (--found->second.most == 0)
          flow.counted.erase(found);
        return;
      }
      if (lost(object) || movedBefore(flow, value, object))
        return;
      const std::string name = text(object);
      const bool parameter =
          value.kind == Value::Kind::Load && value.place.place.path.empty() &&
          llvm::isa<clang::ParmVarDecl>(value.place.place.root);
      error(count.step.at->getExprLoc(), rule::OwnerSource,
            cat("'", text(count.step.at), "' gives up a share, and '", name,
                "' is not an owner"),
            {},
            parameter ? cat("take the parameter as '",
                            shownType(object->getType()->getPointeeType(), ast),
                            " *WEAVEC_OWNED ", name, "'")
                      : "give it up through the owner that is the share",
            ownedWant(object));
      return;
    }
    const Place place = value.place.place;
    if (value.place.named && stateOf(flow, place).shared == Shared::More) {
      moveOut(flow, value.place, stripCasts(object), How::Moved, count.call);
      return;
    }
    const OwnerState given = value.place.named
                                 ? givenUnless(flow, place, *count.call, 0)
                                 : OwnerState{};
    moveOut(flow, value.place, stripCasts(object), How::Moved, count.call);
    giveUnless(flow, place, given);
  }

  /// §3: `call` counted a share of an argument.
  void countedBy(Flow &flow, const clang::CallExpr &call) {
    if (const auto found = countSteps.find(&call);
        found != countSteps.end() && found->second.step.field == nullptr)
      countUp(flow, found->second);
    // (And a function that is given a new block may set its count.)
    for (const clang::Expr *argument : call.arguments())
      if (argument->getType()->isPointerType() &&
          !argument->getType()->getPointeeType().isConstQualified() &&
          rowOf(call).entry == nullptr)
        noteCountSet(flow, argument);
  }

  /// `lvalue` is another from here on: the shares counted of what it named.
  void dropCounted(Flow &flow, const clang::Expr *lvalue,
                   const clang::Stmt *by) {
    if (flow.counted.empty())
      return;
    const clang::VarDecl *variable = variableOf(lvalue);
    const std::optional<std::string> name = spelledPlace(lvalue);
    std::erase_if(flow.counted, [&](const auto &each) {
      const bool gone =
          variable != nullptr
              ? mentions(each.second.object, *variable)
              : name && llvm::StringRef(each.first).starts_with(*name);
      if (gone)
        nobodyTook(each.second, cat("before '", text(lvalue), "' is assigned"),
                   by);
      return gone;
    });
  }

  /// Whether the function gives `parameter` to nothing that could take it.
  [[nodiscard]] bool onlyCounted(const clang::ParmVarDecl &parameter) const {
    bool only = true;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(each);
      if (named == nullptr || named->getDecl() != &parameter)
        return;
      const clang::Stmt *parent = parents.getParentIgnoreParenCasts(named);
      const auto *binary =
          llvm::dyn_cast_or_null<clang::BinaryOperator>(parent);
      only = only &&
             !llvm::isa_and_nonnull<clang::CallExpr, clang::ReturnStmt,
                                    clang::DeclStmt, clang::InitListExpr>(
                 parent) &&
             (binary == nullptr || !binary->isAssignmentOp());
    });
    return only;
  }

  /// The fix of a share that no owner took: the function counts it for its
  /// caller, or returns the struct that holds the pointer.
  [[nodiscard]] Want countedWant(const Flow::Counted &counted) const {
    const clang::VarDecl *root = nullptr;
    forEachStatement(counted.object, [&](const clang::Stmt *each) {
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(each);
          named != nullptr && root == nullptr)
        root = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    });
    if (onlyLent(root))
      return lentWant(root);
    if (const auto *parameter = llvm::dyn_cast_or_null<clang::ParmVarDecl>(
            variableOf(counted.object->IgnoreParenCasts()));
        parameter != nullptr && counted.least == 1 && counted.most == 1 &&
        onlyCounted(*parameter))
      return {
          .kind = Want::Kind::Shares, .declaration = parameter, .subjects = {}};
    return {};
  }

  void nobodyTook(const Flow::Counted &counted, const std::string &when,
                  const clang::Stmt *by) {
    if (counted.none || counted.most == 0)
      return;
    const std::string object = text(counted.object);
    const clang::VarDecl *variable =
        variableOf(counted.object->IgnoreParenCasts());
    const auto *parameter =
        llvm::dyn_cast_or_null<clang::ParmVarDecl>(variable);
    error(counted.at->getExprLoc(), rule::OwnerCount,
          cat("'", text(counted.at), "' counts a share of '", object,
              "' that no owner ", counted.least > 0 ? "takes " : "takes on ",
              counted.least > 0 ? "" : "some path ", when),
          locationOf(by),
          cat("store '", object,
              "' in an owner ('WEAVEC_OWNED'), or return it as one",
              parameter != nullptr
                  ? cat("; or, if '", function.getName().str(),
                        "' counts it for its caller, declare the parameter '",
                        shownType(parameter->getType()->getPointeeType(), ast),
                        " *WEAVEC_SHARES ", object, "'")
                  : std::string()),
          countedWant(counted));
  }

  /// §3, at an edge into the exit: the shares that the function leaves to its
  /// caller, and those it loses.
  void exitCounted(const Flow &flow, clang::SourceLocation at) {
    if (ast.getLangOpts().CPlusPlus)
      return;
    std::set<std::string> left;
    for (const clang::ParmVarDecl *parameter : function.parameters()) {
      const clang::QualType type = parameter->getType();
      if (!type->isPointerType())
        continue;
      const bool declared =
          hasAnnotation(annotationsOf(type, ast), SharesAnnotation);
      if (!declared && refcountOf(type->getPointeeType()) == nullptr)
        continue;
      const unsigned i = parameter->getFunctionScopeIndex();
      const std::string name = spelledPlace(nameOf(*parameter)).value();
      const auto found = flow.counted.find(name);
      const Flow::Counted counted =
          found == flow.counted.end() ? Flow::Counted() : found->second;
      if (counted.none || flow.nulls.contains(parameter))
        continue;
      const bool one = counted.least == 1 && counted.most == 1;
      if (summary != nullptr) {
        const auto [known, first] = summary->shares.try_emplace(i, one);
        known->second = known->second && one;
        continue;
      }
      if (declared && !one)
        error(at, rule::OwnerCount,
              cat("returning with ",
                  counted.least == 0 ? "no share" : "more than one share",
                  " of '", parameter->getName().str(),
                  "' counted, and it is WEAVEC_SHARES"),
              {},
              cat("count one on every path: '", parameter->getName().str(),
                  "->",
                  refcountOf(type->getPointeeType()) == nullptr
                      ? "refs"
                      : refcountOf(type->getPointeeType())->getName().str(),
                  "++;'"));
      const OwnerSummary &mine = summaryOf(&function);
      const auto all = mine.shares.find(i);
      if (declared ||
          (onlyCalled(&function) && all != mine.shares.end() && all->second))
        left.insert(name);
    }
    for (const auto &[name, counted] : flow.counted)
      if (!left.contains(name))
        nobodyTook(counted,
                   cat("before '", function.getName().str(), "' returns"),
                   nullptr);
  }

  /// What a test of the pointer that `lvalue` is says of its shares.
  void refineCounted(Flow &flow, const clang::Expr *lvalue,
                     bool nonNull) const {
    if (countedNames.empty())
      return;
    const std::optional<std::string> name = spelledPlace(lvalue);
    if (!name || !countedNames.contains(*name))
      return;
    const auto found = flow.counted.find(*name);
    if (!nonNull && found == flow.counted.end())
      flow.counted[*name].none = true;
    else if (nonNull && found != flow.counted.end() && found->second.none)
      flow.counted.erase(found);
  }

  /// `place`, which a test found null, or empty by its tag: it has no share.
  void noneCounted(Flow &flow, const Place &place) {
    const bool record = lentRecords.contains(place.root);
    if (place.root == nullptr || (countedNames.empty() && !record))
      return;
    std::string key = spelledPlace(nameOf(*place.root)).value_or("");
    for (const std::uintptr_t step : place.path) {
      if (step == StepDeref || step == StepIndex)
        return;
      key += cat(".", fieldOf(step)->getNameAsString());
    }
    if ((record || countedNames.contains(key)) && !flow.counted.contains(key))
      flow.counted[key].none = true;
  }

  /// What a test of a count says: `if (p->refs == 1)`, or after `p->refs--;`,
  /// `if (p->refs == 0)`.
  void refineCount(Flow &flow, const clang::Expr *condition, bool truth) {
    const clang::Expr *tested = condition->IgnoreParenImpCasts();
    clang::BinaryOperatorKind op = clang::BO_NE;
    llvm::APSInt against = llvm::APSInt::get(0);
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(tested);
        binary != nullptr && binary->isComparisonOp() &&
        binary->getOpcode() != clang::BO_Cmp) {
      clang::Expr::EvalResult value;
      op = binary->getOpcode();
      tested = binary->getLHS();
      if (!binary->getRHS()->getType()->isIntegralOrEnumerationType())
        return;
      if (!binary->getRHS()->EvaluateAsInt(value, ast)) {
        if (!tested->EvaluateAsInt(value, ast))
          return;
        tested = binary->getRHS();
        op = clang::BinaryOperator::reverseComparisonOp(op);
      }
      against = value.Val.getInt();
    }
    const std::optional<CountPlace> place = countPlace(tested);
    if (!place)
      return;
    if (!truth)
      op = clang::BinaryOperator::negateComparisonOp(op);
    const Value value = classify(place->object);
    // Amendment 9: nobody owns an object that is never released, and nobody
    // counts it.
    if (onlyImmortal(op, against)) {
      if (const std::optional<std::string> name = spelledPlace(place->object);
          name && countedNames.contains(*name) && !flow.counted.contains(*name))
        flow.counted[*name].none = true;
      if (value.kind == Value::Kind::Load && value.place.owner &&
          value.place.named) {
        OwnerState state = stateOf(flow, value.place.place);
        if (state.givenTo == nullptr && (state.bits & StateHolds) != 0) {
          state.bits = (state.bits & ~StateHolds) | StateNull;
          flow.owners[value.place.place] = std::move(state);
        }
      }
      return;
    }
    if (value.kind != Value::Kind::Load || !value.place.owner ||
        !value.place.named)
      return;
    OwnerState state = stateOf(flow, value.place.place);
    const bool atomic = place->field->getType()->isAtomicType();
    if (state.givenTo != nullptr && isGiven(*state.givenTo)) {
      if (!atomic)
        refineResult(flow, *state.givenTo,
                     sharesWhere(*state.givenTo, op, against));
      return;
    }
    if ((state.bits & StateHolds) == 0)
      return;
    // (No count is as large as what does not fit.)
    const std::int64_t with = against.tryExtValue().value_or(
        std::numeric_limits<std::int64_t>::max());
    const auto holds = [&](std::int64_t count) {
      switch (op) {
      case clang::BO_EQ:
        return count == with;
      case clang::BO_NE:
        return count != with;
      case clang::BO_LT:
        return count < with;
      case clang::BO_LE:
        return count <= with;
      case clang::BO_GT:
        return count > with;
      default:
        return count >= with;
      }
    };
    const bool more = holds(2) || holds(std::max<std::int64_t>(with, 2)) ||
                      holds(std::max<std::int64_t>(with, 2) + 1);
    if (holds(1) && !more)
      state.shared = Shared::Whole;
    else if (!holds(1) && !atomic)
      state.shared = Shared::More;
    else
      return;
    flow.owners[value.place.place] = std::move(state);
  }

  /// §2, *The whole* and *A new one*: `located` is given up.
  void checkShare(const Flow &flow, const Located &located,
                  const clang::Expr *expr, How how, const clang::Stmt *by) {
    const clang::QualType type =
        located.type.isNull() ? expr->getType() : located.type;
    if (!emit || !type->isPointerType() || ast.getLangOpts().CPlusPlus ||
        refcountOf(type->getPointeeType()) == nullptr)
      return;
    const OwnerState state =
        located.named ? stateOf(flow, located.place) : OwnerState{};
    if (located.named && (state.bits & StateHolds) == 0)
      return;
    const std::string name = text(expr);
    const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(by);
    if (call != nullptr && isGiven(*call))
      return;
    bool whole = how == How::Released || how == How::Realloc;
    for (unsigned i = 0; call != nullptr && i < call->getNumArgs(); ++i)
      if (const clang::QualType taken = parameterType(*call, i);
          stripCasts(call->getArg(i)) == expr && !taken.isNull() &&
          taken->isPointerType() && taken->getPointeeType()->isVoidType())
        whole = true;
    Shared shared = state.shared;
    if (shared == Shared::Unknown &&
        (!located.named || !located.place.path.empty()) && !underLast(expr, by))
      shared = Shared::Share;
    if (whole) {
      // (The program looks where the function does not.)
      if (shared == Shared::Unknown && call != nullptr && summary == nullptr)
        if (const std::optional<CountReleased> counted =
                countReleased(*call, ast))
          unit.dropped.emplace_back(call, counted->field);
      if (shared != Shared::Share && shared != Shared::More)
        return;
      bool others = false;
      const clang::FunctionDecl *releaser = releaserOf(
          type->getPointeeType(),
          [&](const clang::FunctionDecl &candidate) {
            return isOwnerType(candidate.getParamDecl(0)->getType());
          },
          others);
      const std::string count =
          refcountOf(type->getPointeeType())->getNameAsString();
      error(expr->getExprLoc(), rule::OwnerCount,
            cat("'", name, "' is ", described(how, by),
                ", and it is one share of its block: others may have one"),
            {},
            releaser != nullptr
                ? cat("give up the share: '", releaser->getName().str(), "(",
                      name, ");'")
                : cat("give up the share, and release the block if it was "
                      "the last: 'if (--",
                      memberOf(name, count), " == 0) …'"));
      return;
    }
    if (shared != Shared::Unset || how == How::Lent)
      return;
    if (const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(by);
        (assign != nullptr && localOf(assign->getLHS()) != nullptr) ||
        llvm::isa_and_nonnull<clang::DeclStmt>(by))
      return;
    const std::string count =
        refcountOf(type->getPointeeType())->getNameAsString();
    error(expr->getExprLoc(), rule::OwnerCount,
          cat("the new block of '", name, "' is ", described(how, by),
              " before its count is set"),
          {}, cat("count its first owner: '", memberOf(name, count), " = 1;'"));
  }

  /// The owners in the block of the owner `place`, a variable.
  void partsOf(const Place &place, llvm::SmallVectorImpl<Place> &fields) const {
    if (place.path.empty() && place.root->getType()->isPointerType())
      ownerFields(place.root->getType()->getPointeeType(),
                  place.with(StepDeref), fields);
  }

  /// Amendment 70: after `list_remove(l, n)`, `n` points to no node, and a
  /// borrow of what a node owns may have been of that one.
  void endUnlinked(Flow &flow, const clang::CallExpr &call) {
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      const OwnerSummary::Unlink *unlink = unlinksIn(call, i);
      if (unlink == nullptr)
        continue;
      using End = OwnerSummary::Unlink::End;
      const bool gone = unlink->end == End::Gone;
      const clang::Expr *argument = call.getArg(i);
      const auto *named =
          llvm::dyn_cast<clang::DeclRefExpr>(argument->IgnoreParenCasts());
      const auto *local =
          named == nullptr ? nullptr
                           : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
      endNodes(flow, argument->IgnoreParenCasts()->getType(), local,
               gone ? How::Released : How::Call, &call);
      if (leavesToCaller(call.getDirectCallee(), i)) {
        ownUnlinked(flow, call, i, local, *unlink);
        continue;
      }
      const auto *parameter = llvm::dyn_cast_or_null<clang::ParmVarDecl>(local);
      if (summary != nullptr && parameter != nullptr) {
        const unsigned index = parameter->getFunctionScopeIndex();
        End &mine =
            summary->unlinks.try_emplace(index, *unlink).first->second.end;
        mine = std::max(mine, unlink->end);
      }
      if (gone && local != nullptr && local->hasLocalStorage() &&
          !addressed.contains(local))
        endTaken(flow, call, i, local);
    }
  }

  /// Amendment 72: `detach(l, n);`: `local`, the argument `i` of `call`, owns
  /// the block that the function took out and left.
  void ownUnlinked(Flow &flow, const clang::CallExpr &call, unsigned i,
                   const clang::VarDecl *local,
                   const OwnerSummary::Unlink &unlink) {
    const clang::Expr *argument = call.getArg(i);
    if (local == nullptr ||
        !(unlinked.contains(local) || isOwnerVariable(*local))) {
      error(argument->getExprLoc(), rule::OwnerLeak,
            "'" + calleeName(call) + "' takes the block of '" + text(argument) +
                "' out of the place that owns it, and nothing here owns it "
                "then",
            {},
            cat("name it by a local first ('",
                shownType(argument->getType()->getPointeeType(), ast), " *",
                unusedName("taken"), " = ", text(argument),
                ";'), pass that, and release the block through it, or store it "
                "in an owner, after the call"));
      return;
    }
    const Place whole{.root = local};
    flow.borrows.erase(local);
    eraseBelow(flow, whole);
    flow.owners[whole] = OwnerState{.bits = StateHolds, .since = &call};
    for (const auto &[path, bits] : unlink.owners) {
      Place place = whole;
      place.path.insert(place.path.end(), path.begin(), path.end());
      flow.owners[place] =
          OwnerState{.bits = bits, .how = How::Call, .cause = &call};
    }
  }

  /// Ends the borrows but `kept`'s that may be of what a struct that `node`
  /// points to owns: a function does not know which it took out.
  void endNodes(Flow &flow, clang::QualType node, const clang::VarDecl *kept,
                How how, const clang::Stmt *by) {
    const clang::RecordDecl *record =
        node->isPointerType() ? node->getPointeeType()->getAsRecordDecl()
                              : nullptr;
    if (record == nullptr)
      return;
    eachBorrow(flow, [&](const clang::VarDecl *variable, const Place *view,
                         BorrowState &borrow) {
      if (variable == kept)
        return;
      for (const Anchor &anchor : borrow.anchors)
        if (anchor.place.root != kept &&
            llvm::any_of(anchor.place.path, [&](std::uintptr_t step) {
              const clang::FieldDecl *field =
                  step == StepDeref || step == StepIndex ? nullptr
                                                         : fieldOf(step);
              return field != nullptr &&
                     field->getParent()->getCanonicalDecl() ==
                         record->getCanonicalDecl();
            })) {
          const auto *call = llvm::dyn_cast<clang::CallExpr>(by);
          if (call == nullptr || !movedBy(flow, borrow, *call,
                                          view == nullptr ? variable : nullptr))
            endBorrow(borrow, how, by, anchor.place);
          return;
        }
    });
  }

  /// The tagged unions with owners in the bytes of a `type`, each with the
  /// members that lead to it.
  static void
  unionsIn(clang::QualType type,
           llvm::SmallVectorImpl<const clang::FieldDecl *> &to,
           llvm::function_ref<void(const TaggedUnion &,
                                   llvm::ArrayRef<const clang::FieldDecl *>)>
               visit) {
    const clang::RecordDecl *record = type->getAsRecordDecl();
    record = record == nullptr ? nullptr : record->getDefinition();
    if (record == nullptr || record->isUnion() || to.size() > 8)
      return;
    for (const clang::FieldDecl *field : record->fields()) {
      to.push_back(field);
      if (const std::optional<TaggedUnion> tagged = taggedUnion(*field))
        visit(*tagged, to);
      else
        unionsIn(field->getType(), to, visit);
      to.pop_back();
    }
  }

  /// The value of the tag with which the union holds `member`, as its
  /// declaration writes it, if it is one.
  [[nodiscard]] static std::string whenOf(const clang::FieldDecl &member,
                                          const TaggedUnion &tagged) {
    const auto values = tagged.when.find(&member);
    const std::uint64_t full =
        tagged.tagWidth >= 8 ? ~std::uint64_t{0}
                             : (std::uint64_t{1} << (tagged.tagWidth * 8)) - 1;
    if (values == tagged.when.end() || values->second.size() != 1 ||
        (tagged.mask & full) != full)
      return {};
    for (const auto *when : member.specific_attrs<clang::AnnotateAttr>())
      if (when->getAnnotation() == WhenAnnotation && when->args_size() == 1)
        if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
                (*when->args_begin())->IgnoreImplicit()->IgnoreParenImpCasts()))
          return named->getDecl()->getNameAsString();
    return std::to_string(values->second.front());
  }

  /// Amendment 140: `local`, which `expr` releases, has a tagged union that
  /// may own a block, and the function never looks at what it holds. What it
  /// made itself is as it left it; and a use of the whole, or of a part that
  /// the union is in, may give the block up.
  void checkUnions(const clang::VarDecl &local, const clang::Expr &expr) {
    if (!local.getType()->isPointerType() ||
        madeIn(function).blocks.contains(&local))
      return;
    llvm::SmallVector<const clang::FieldDecl *, 4> to;
    unionsIn(
        local.getType()->getPointeeType(), to,
        [&](const TaggedUnion &tagged,
            llvm::ArrayRef<const clang::FieldDecl *> path) {
          const clang::FieldDecl *owner = nullptr;
          for (const clang::FieldDecl *field :
               tagged.field->getType()->getAsRecordDecl()->fields())
            if (tagged.when.contains(field) &&
                (isOwnerType(field->getType()) ||
                 holdsOwners(field->getType()))) {
              owner = field;
              break;
            }
          if (owner == nullptr || !tagged.problem.empty() ||
              tagged.tag == nullptr)
            return;
          bool seen = false;
          forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
            const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(each);
            seen = seen || (named != nullptr && named->getDecl() == &local &&
                            looksInto(*named, path, *tagged.tag, expr));
          });
          if (seen)
            return;
          std::string above = local.getName().str();
          const char *step = "->";
          for (const clang::FieldDecl *field : path.drop_back()) {
            above += step + field->getName().str();
            step = ".";
          }
          const std::string tag = cat(above, step, tagged.tag->getName().str());
          std::string held = above;
          if (tagged.field->getIdentifier() != nullptr) {
            held += step + tagged.field->getName().str();
            step = ".";
          }
          held += step + owner->getName().str();
          std::string release = cat(", under a test of '", tag, "'");
          if (const std::string value = whenOf(*owner, tagged);
              !value.empty() && isOwnerType(owner->getType())) {
            Place at = Place{.root = &local}.with(StepDeref);
            for (const clang::FieldDecl *field : path)
              at = at.with(stepOf(field));
            release = cat(": 'if (", tag, " == ", value, ") ",
                          freeing(at.with(stepOf(owner)), held, {}), "'");
          }
          error(expr.getExprLoc(), rule::OwnerLeak,
                cat("'", held, "' may own a block when '",
                    local.getName().str(), "' is released, and '", tag,
                    "', which says so, is not read"),
                {}, cat("release what the union holds first", release));
        });
  }

  /// Whether a use of a pointer to a struct may look into the union that `path`
  /// leads to, or its tag: any but a test for null, `released` itself, and a
  /// use of another member.
  [[nodiscard]] bool looksInto(const clang::DeclRefExpr &named,
                               llvm::ArrayRef<const clang::FieldDecl *> path,
                               const clang::FieldDecl &tag,
                               const clang::Expr &released) const {
    const clang::Stmt *at = &named;
    const auto above = [&] {
      const clang::Stmt *up = parents.getParent(at);
      while (llvm::isa_and_nonnull<clang::ParenExpr, clang::CastExpr>(up)) {
        at = up;
        up = parents.getParent(up);
      }
      return up;
    };
    for (const clang::FieldDecl *field : path) {
      const clang::Stmt *up = above();
      const auto *member = llvm::dyn_cast_or_null<clang::MemberExpr>(up);
      if (member == nullptr) {
        if (at != &named && field != path.front())
          return true;
        break;
      }
      if (member->getMemberDecl() != field)
        return member->getMemberDecl() == &tag;
      at = up;
      if (field == path.back())
        return true;
    }
    const clang::Stmt *up = above();
    if (stripCasts(&released)->getExprLoc() == named.getExprLoc())
      return false;
    if (const auto *unary = llvm::dyn_cast_or_null<clang::UnaryOperator>(up))
      return unary->getOpcode() != clang::UO_LNot;
    if (const auto *binary = llvm::dyn_cast_or_null<clang::BinaryOperator>(up))
      return !binary->isEqualityOp() && !binary->isLogicalOp();
    return !llvm::isa_and_nonnull<clang::IfStmt, clang::ConditionalOperator,
                                  clang::WhileStmt>(up);
  }

  /// Amendment 25: a callee that initializes the struct it is given forgets
  /// what the struct owns.
  void checkInitialized(Flow &flow, const clang::CallExpr &call, unsigned i,
                        const Value &value) {
    const clang::Expr *argument = call.getArg(i);
    const clang::QualType pointer = argument->IgnoreParenImpCasts()->getType();
    if (!pointer->isPointerType() || !summaryOf(call).initializes.contains(i))
      return;
    Place base;
    if (value.kind == Value::Kind::Address && value.place.named)
      base = value.place.place;
    else if (value.kind == Value::Kind::Load && value.place.named)
      base = value.place.place.with(StepDeref);
    else
      return;
    llvm::SmallVector<Place, 8> fields;
    ownerFields(pointer->getPointeeType(), base, fields);
    // A parameter that is only handed on is initialized by this function.
    const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(base.root);
    if (parameter != nullptr && !isOwnerType(parameter->getType()) &&
        !reassigned.contains(parameter) && base.path.size() == 1 &&
        base.path.front() == StepDeref &&
        llvm::none_of(fields, [&](const Place &field) {
          return flow.owners.contains(field);
        })) {
      if (summary != nullptr)
        summary->initializes.insert(parameter->getFunctionScopeIndex());
      return;
    }
    for (const Place &field : fields) {
      // (Amendment 101: `p = b->data; init(b);`: the local has the block.)
      if (const clang::VarDecl *taker =
              llvm::is_contained(field.path, StepIndex)
                  ? nullptr
                  : borrowerOf(flow, nullptr, &field)) {
        Located target;
        target.known = true;
        target.place = field;
        target.named = true;
        target.owner = true;
        takeInto(flow, target, taker, nullptr, &call);
      }
      dropCheck(flow, field, argument,
                "is initialized again by '" + calleeName(call) + "'");
    }
  }

  /// The members below which the function that `call` calls changes owners,
  /// through its argument `given`; none if that is not known.
  [[nodiscard]] llvm::SmallVector<Anchor, 2>
  changedBelow(const clang::CallExpr &call, const clang::Expr *given) {
    const clang::FunctionDecl *definition = definitionOf(call);
    if (definition == nullptr)
      return {};
    for (unsigned i = 0; i < call.getNumArgs(); ++i)
      if (call.getArg(i) == given && i < definition->getNumParams()) {
        const OwnerChanges &changes = changesOf(*definition);
        const auto found = changes.parameters.find(i);
        return changes.all || found == changes.parameters.end()
                   ? llvm::SmallVector<Anchor, 2>{}
                   : membersOf(call, i, found->second);
      }
    return {};
  }

  /// The variable that `e` is reached from (`n->children[i]`), if it is one
  /// that says so.
  [[nodiscard]] static const clang::VarDecl *baseOf(const clang::Expr *e) {
    while (true) {
      e = e->IgnoreParenCasts();
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
        e = member->getBase();
      else if (const auto *element =
                   llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
        e = element->getBase();
      else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
               unary != nullptr && (unary->getOpcode() == clang::UO_Deref ||
                                    unary->getOpcode() == clang::UO_AddrOf))
        e = unary->getSubExpr();
      else
        return variableOf(e);
    }
  }

  /// Amendment 139: the locals of `of` that hold only blocks that it made, or
  /// null, and what is reached from them: nothing that a caller could have a
  /// pointer to.
  struct Made {
    llvm::SmallPtrSet<const clang::VarDecl *, 4> blocks;
    /// Those that were given what they own from elsewhere: `n->next = l->head`.
    llvm::SmallPtrSet<const clang::VarDecl *, 4> given;
    /// Those that were given another value.
    llvm::SmallPtrSet<const clang::VarDecl *, 4> assigned;
    /// Whether `e` is the block of one, or of what one owns.
    [[nodiscard]] bool has(const clang::Expr *e) const {
      if (blocks.contains(variableOf(e->IgnoreParenCasts())))
        return true;
      const clang::VarDecl *base = baseOf(e);
      return blocks.contains(base) && !given.contains(base);
    }
  };
  [[nodiscard]] Made madeIn(const clang::FunctionDecl &of) const {
    Made found;
    llvm::SmallPtrSet<const clang::VarDecl *, 4> &made = found.blocks;
    llvm::SmallPtrSet<const clang::VarDecl *, 4> other;
    const auto makes = [&](const clang::Expr *value) {
      if (value->isNullPointerConstant(
              ast, clang::Expr::NPC_ValueDependentIsNotNull))
        return true;
      const auto *call =
          llvm::dyn_cast<clang::CallExpr>(value->IgnoreParenCasts());
      if (call == nullptr || classify(call).kind != Value::Kind::OwnedCall)
        return false;
      // (`pop(l)` returns one that was there before.)
      if (rowOf(*call).entry != nullptr)
        return true;
      const clang::FunctionDecl *definition = definitionOf(*call);
      return definition != nullptr && returnsMade(*definition);
    };
    const auto assigned = [&](const clang::VarDecl *local,
                              const clang::Expr *value) {
      if (local == nullptr)
        return;
      (makes(value) ? made : other).insert(local);
      // (`m = n;` or `m = n->next;`: what is stored through `m` is below `n`.
      // Not `up = n->parent;`.)
      const auto *member =
          llvm::dyn_cast<clang::MemberExpr>(value->IgnoreParenCasts());
      if (local->getType()->isPointerType() &&
          (member == nullptr || isOwnerType(member->getType())))
        found.given.insert(baseOf(value));
    };
    forEachStatement(of.getBody(), [&](const clang::Stmt *each) {
      if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(each))
        for (const clang::Decl *decl : declared->decls())
          if (const auto *local = llvm::dyn_cast<clang::VarDecl>(decl);
              local != nullptr && local->getInit() != nullptr)
            assigned(local, local->getInit());
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
          assign != nullptr && assign->isAssignmentOp()) {
        if (const clang::VarDecl *local = variableOf(assign->getLHS()))
          assigned(local, assign->getRHS());
        else if ((isOwnerType(assign->getLHS()->getType()) ||
                  holdsOwners(assign->getLHS()->getType())) &&
                 !makes(assign->getRHS()))
          found.given.insert(baseOf(assign->getLHS()));
      }
      if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(each);
          address != nullptr && address->getOpcode() == clang::UO_AddrOf) {
        if (const clang::VarDecl *local = variableOf(address->getSubExpr()))
          other.insert(local);
        else if (isOwnerType(address->getSubExpr()->getType()) ||
                 holdsOwners(address->getSubExpr()->getType()))
          found.given.insert(baseOf(address->getSubExpr()));
      }
      // (`link(n, l);`)
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
          call != nullptr && rowOf(*call).entry == nullptr)
        for (unsigned i = 0; i < call->getNumArgs(); ++i)
          if (const clang::VarDecl *local = variableOf(call->getArg(i));
              local != nullptr && local->getType()->isPointerType() &&
              !local->getType()->getPointeeType().isConstQualified() &&
              givesBelow(call->getDirectCallee(), i))
            found.given.insert(local);
    });
    for (const clang::VarDecl *local : other)
      made.erase(local);
    llvm::SmallVector<const clang::VarDecl *, 4> gone;
    for (const clang::VarDecl *local : made)
      if (!local->hasLocalStorage() || llvm::isa<clang::ParmVarDecl>(local))
        gone.push_back(local);
    for (const clang::VarDecl *local : gone)
      made.erase(local);
    found.assigned = std::move(other);
    return found;
  }

  /// Whether `callee` may store owners that it did not make below its
  /// parameter `index`.
  [[nodiscard]] bool givesBelow(const clang::FunctionDecl *callee,
                                unsigned index) const {
    const clang::FunctionDecl *definition = definitionOf(callee);
    if (definition == nullptr || index >= definition->getNumParams())
      return true;
    const std::pair key{definition, index};
    if (const auto [known, first] = summaries.gives.try_emplace(key, true);
        !first)
      return known->second;
    return summaries.gives[key] =
               madeIn(*definition)
                   .given.contains(definition->getParamDecl(index));
  }

  /// Whether all that `of` returns are blocks that it made, or null.
  [[nodiscard]] bool returnsMade(const clang::FunctionDecl &of) const {
    const auto [known, first] = summaries.makes.try_emplace(&of, false);
    if (!first)
      return known->second;
    const Made made = madeIn(of);
    bool all = true;
    forEachStatement(of.getBody(), [&](const clang::Stmt *each) {
      const auto *back = llvm::dyn_cast<clang::ReturnStmt>(each);
      if (back == nullptr || back->getRetValue() == nullptr || !all)
        return;
      const clang::Expr *value = back->getRetValue();
      const auto *call =
          llvm::dyn_cast<clang::CallExpr>(value->IgnoreParenCasts());
      const clang::FunctionDecl *definition =
          call == nullptr ? nullptr : definitionOf(*call);
      const core::LibraryMatch row =
          call == nullptr ? core::LibraryMatch{} : rowOf(*call);
      all = value->isNullPointerConstant(
                ast, clang::Expr::NPC_ValueDependentIsNotNull) ||
            (made.has(value) && !made.given.contains(baseOf(value))) ||
            (row.entry != nullptr && row.entry->owned) ||
            (definition != nullptr && returnsMade(*definition));
    });
    return summaries.makes[&of] = all;
  }

  /// Amendments 135 and 139: the blocks that `of`, a function of the file, and
  /// what it calls may release, but those that they made themselves.
  [[nodiscard]] const Releases &releasesOf(const clang::FunctionDecl &of) {
    const auto [known, first] = summaries.releases.try_emplace(&of);
    if (!first)
      return known->second;
    Releases found;
    // A function, and which of its parameters are given what the caller made,
    // or a parameter of `of` (by its index), or what was reached from one.
    constexpr unsigned FromHere = ~0U;
    struct Origin {
      unsigned index = 0;
      bool inside = false;
      /// Owners were stored below it: only it itself is the caller's.
      bool given = false;
      auto operator<=>(const Origin &other) const = default;
    };
    using Origins = std::map<unsigned, Origin>;
    using Run = std::pair<const clang::FunctionDecl *, Origins>;
    Origins own;
    for (unsigned i = 0; i < of.getNumParams(); ++i)
      own[i] = {.index = i, .inside = false, .given = false};
    std::set<Run> seen = {{&of, own}};
    llvm::SmallVector<Run, 8> left = {{&of, own}};
    const auto runs = [&](const clang::FunctionDecl *callee, Origins given) {
      const clang::FunctionDecl *definition = definitionOf(callee);
      found.any = found.any || definition == nullptr || seen.size() > 64;
      if (definition == nullptr)
        return;
      Run run{definition, std::move(given)};
      if (seen.insert(run).second)
        left.push_back(std::move(run));
    };
    while (!found.any && !left.empty()) {
      const Run run = left.pop_back_val();
      Made mine = madeIn(*run.first);
      for (const auto &[index, from] : run.second)
        if (from.index == FromHere)
          mine.blocks.insert(run.first->getParamDecl(index));
      // Which parameter of `of` a value is, or was reached from.
      const auto fromOf =
          [&](const clang::Expr *value) -> std::optional<Origin> {
        const auto *parameter =
            llvm::dyn_cast_or_null<clang::ParmVarDecl>(baseOf(value));
        if (parameter == nullptr || mine.assigned.contains(parameter))
          return std::nullopt;
        const auto from = run.second.find(parameter->getFunctionScopeIndex());
        if (from == run.second.end() || from->second.index == FromHere)
          return std::nullopt;
        const bool given = from->second.given || mine.given.contains(parameter);
        const bool inside = variableOf(value->IgnoreParenCasts()) != parameter;
        if (inside && given)
          return std::nullopt;
        return Origin{.index = from->second.index,
                      .inside = from->second.inside || inside,
                      .given = given};
      };
      forEachStatement(run.first->getBody(), [&](const clang::Stmt *each) {
        found.any = found.any || llvm::isa<clang::AsmStmt>(each);
        const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
        if (call == nullptr || found.any)
          return;
        if (rowOf(*call).entry == nullptr) {
          const clang::FunctionDecl *callee = call->getDirectCallee();
          Origins given;
          for (unsigned i = 0; callee != nullptr && i < call->getNumArgs() &&
                               i < callee->getNumParams();
               ++i)
            if (mine.has(call->getArg(i)) &&
                !mine.given.contains(baseOf(call->getArg(i))))
              given[i] = {.index = FromHere, .inside = false, .given = false};
            else if (const std::optional<Origin> from = fromOf(call->getArg(i)))
              given[i] = *from;
          runs(callee, std::move(given));
          return;
        }
        for (unsigned i = 0; i < call->getNumArgs(); ++i) {
          const clang::Expr *argument = call->getArg(i)->IgnoreParenImpCasts();
          const Effect effect = effectOf(*call, i);
          if (effect == Effect::Release || effect == Effect::Realloc) {
            if (mine.has(argument))
              continue;
            const std::optional<Origin> from = fromOf(argument);
            if (from && from->inside)
              found.inside.insert(from->index);
            const clang::Type *type = argument->IgnoreParenCasts()
                                          ->getType()
                                          ->getPointeeType()
                                          .getCanonicalType()
                                          .getUnqualifiedType()
                                          .getTypePtrOrNull();
            found.any = found.any || type == nullptr;
            (from ? found.from[from->index] : found.types).insert(type);
          } else if (effect != Effect::Borrow) {
            found.any = true;
          }
          const clang::QualType type = argument->getType();
          if (!type->isFunctionType() && !type->isFunctionPointerType())
            continue;
          const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(argument);
          runs(named == nullptr
                   ? nullptr
                   : llvm::dyn_cast<clang::FunctionDecl>(named->getDecl()),
               {});
        }
      });
    }
    return summaries.releases[&of] = std::move(found);
  }

  /// Whether an object of type `inner` may be in one of type `outer`.
  [[nodiscard]] bool holdsType(const clang::Type *outer,
                               const clang::Type *inner,
                               unsigned depth = 0) const {
    outer = ast.getBaseElementType(clang::QualType(outer, 0)).getTypePtr();
    if (clang::ASTContext::hasSameUnqualifiedType(clang::QualType(outer, 0),
                                                  clang::QualType(inner, 0)))
      return true;
    const clang::RecordDecl *record = outer->getAsRecordDecl();
    if (record == nullptr)
      return false;
    record = record->getDefinition();
    return record == nullptr || depth > 8 ||
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             return holdsType(field->getType().getTypePtr(), inner, depth + 1);
           });
  }

  /// Amendment 139: whether what `variable` points to may be in a block that
  /// `releases` names, as the types tell. (An object may be made in a block of
  /// characters, one that owns nothing.) Where `call` is given `variable`
  /// itself, what the function released of that parameter is known by its
  /// result: only what it reached from others counts. And where `variable` was
  /// read from an owner in the block of `after` (`next = n->next;`), it is not
  /// that block (amendment 141).
  [[nodiscard]] bool mayRelease(const Releases &releases,
                                const clang::VarDecl *variable,
                                const clang::VarDecl *after,
                                const clang::CallExpr &call) const {
    if (releases.any)
      return true;
    std::set<const clang::Type *> types = releases.types;
    for (const auto &[index, from] : releases.from) {
      const clang::VarDecl *given =
          index < call.getNumArgs()
              ? variableOf(call.getArg(index)->IgnoreParenCasts())
              : nullptr;
      if (given == nullptr ||
          (given != variable &&
           (given != after || releases.inside.contains(index))))
        types.insert(from.begin(), from.end());
    }
    if (variable == nullptr || !variable->getType()->isPointerType())
      return !types.empty();
    return mayBeIn(variable->getType()->getPointeeType(), types);
  }

  /// Whether an object of type `to` may be in a block that is released as one
  /// of `types`.
  [[nodiscard]] bool mayBeIn(clang::QualType to,
                             const std::set<const clang::Type *> &types) const {
    if (types.empty())
      return false;
    if (to->isVoidType() || to->isIncompleteType())
      return true;
    const clang::Type *pointee =
        ast.getBaseElementType(to.getUnqualifiedType()).getTypePtr();
    return llvm::any_of(types, [&](const clang::Type *released) {
      if (released->isVoidType() ||
          (released->isCharType() && !holdsOwners(to)) ||
          holdsType(released, pointee))
        return true;
      // (`free(&r->base)` releases the struct that `base` begins.)
      const clang::Type *at = pointee;
      while (const clang::RecordDecl *record = at->getAsRecordDecl()) {
        record = record->getDefinition();
        if (record == nullptr || record->field_empty())
          return record == nullptr;
        at = ast.getBaseElementType(record->field_begin()->getType())
                 .getTypePtr();
        if (clang::ASTContext::hasSameUnqualifiedType(
                clang::QualType(at, 0), clang::QualType(released, 0)))
          return true;
      }
      return false;
    });
  }

  /// Amendment 135: `call`, which may move what `borrow` points to, does not
  /// release it: it is where it was, or below what the call was given. False if
  /// that is not known. The borrow is `variable`'s, or a struct's member's.
  bool movedBy(Flow &flow, BorrowState &borrow, const clang::CallExpr &call,
               const clang::VarDecl *variable) {
    if (variable != nullptr && stayed.contains(variable))
      return true;
    const clang::FunctionDecl *definition = definitionOf(call);
    // (A pointer that owns nothing takes nothing out: `arena_alloc(a, n)`.)
    if (borrow.ended || definition == nullptr ||
        (call.getType()->isPointerType() &&
         classify(&call).kind == Value::Kind::OwnedCall) ||
        call.getType()->isRecordType() ||
        mayRelease(releasesOf(*definition), variable, borrow.after, call))
      return false;
    if (const OwnerChanges &changes = changesOf(*definition);
        changes.all || changes.leaves)
      return false;
    for (const clang::Expr *argument : call.arguments()) {
      const clang::QualType type = argument->getType();
      if (type->isRecordType() && holdsOwners(type))
        return false;
      if (!type->isPointerType() || type->getPointeeType().isConstQualified())
        continue;
      // (One that this call ended was there before it.)
      const BorrowState at = borrowOf(flow, argument);
      if (at.ended && at.endedBy != &call)
        return false;
      bool any = !at.roots.empty();
      for (Anchor anchor : reachOf(flow, classify(argument))) {
        anchor.below = true;
        addUnique(borrow.anchors, anchor);
        any = true;
      }
      for (const clang::VarDecl *root : at.roots)
        addUnique(borrow.roots, root);
      borrow.loose = borrow.loose || at.loose || !any;
    }
    borrow.target.reset();
    borrow.from.reset();
    borrow.walks.reset();
    borrow.slot.reset();
    borrow.element.reset();
    borrow.part.reset();
    borrow.behind = {};
    borrow.above.clear();
    borrow.after = nullptr;
    if (variable != nullptr)
      stayed.insert(variable);
    return true;
  }
  /// The locals of which `movedBy` found that for the call that is handled.
  llvm::SmallPtrSet<const clang::VarDecl *, 4> stayed;

  template <typename ArgumentT>
  void endReach(Flow &flow, const ArgumentT &argument,
                const clang::Expr *expression, const clang::CallExpr &call) {
    // (Below the members that the callee's body changes.)
    llvm::SmallVector<Anchor, 2> reached(argument.reach.begin(),
                                         argument.reach.end());
    if (argument.effect == Effect::Borrow)
      if (llvm::SmallVector<Anchor, 2> places = changedBelow(call, expression);
          !places.empty())
        reached = std::move(places);
    const clang::VarDecl *self = nullptr;
    if (argument.value.kind == Value::Kind::Load &&
        argument.value.place.place.path.empty())
      self = argument.value.place.place.root;
    Place at = argument.reach.empty() ? Place{} : argument.reach.front().place;
    // (`t`, where what it points to is reached.)
    if (at.path.size() == 1 && at.path.back() == StepDeref)
      at.path.clear();
    if (argument.value.kind == Value::Kind::Load && argument.value.place.known)
      at = argument.value.place.place;
    // What the argument was reached from, for a borrow whose owner is known
    // by a reference alone (`p = &t->head; n = *p; clear(t);`).
    llvm::SmallVector<const clang::VarDecl *, 2> roots =
        borrowOf(flow, expression).roots;
    if (at.root != nullptr)
      addUnique(roots, at.root);
    const auto behind = [&](const BorrowState &borrow) {
      return llvm::any_of(borrow.anchors,
                          [&](const Anchor &anchor) {
                            return anchor.below && borrows(anchor.place.root);
                          }) &&
             llvm::any_of(borrow.roots, [&](const clang::VarDecl *root) {
               return llvm::is_contained(roots, root) && borrow.isVague(root);
             });
    };
    llvm::SmallVector<const clang::VarDecl *, 2> above;
    if (const auto given = flow.borrows.find(self);
        argument.effect == Effect::Borrow && given != flow.borrows.end())
      above = given->second.above;
    eachBorrow(flow, [&](const clang::VarDecl *variable, const Place *view,
                         BorrowState &borrow) {
      if (variable == self ||
          (view == nullptr && llvm::is_contained(above, variable)))
        return;
      for (const Anchor &anchor : borrow.anchors)
        if (llvm::any_of(reached, [&](const Anchor &reach) {
              return reach.place.covers(anchor.place) ||
                     (anchor.below && anchor.place.covers(reach.place));
            })) {
          if (!movedBy(flow, borrow, call,
                       view == nullptr ? variable : nullptr))
            endBorrow(borrow, How::Call, &call, at);
          return;
        }
      if (behind(borrow) &&
          !(borrow.walks && argument.value.place.known &&
            apart(*borrow.walks, argument.value.place.place)) &&
          !movedBy(flow, borrow, call, view == nullptr ? variable : nullptr))
        endBorrow(borrow, How::Call, &call, at);
    });
  }

  /// `p = realloc(p, n)` with `p` not a local: the classic leak.
  [[nodiscard]] bool reallocatesInPlace(const clang::CallExpr &call,
                                        const clang::Expr *argument) const {
    const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(
        parents.getParentIgnoreParenCasts(&call));
    return assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
           sameSlot(stripCasts(argument), assign->getLHS());
  }

  /// What the pointer `value` points to, where the function names it.
  [[nodiscard]] static bool pointedBy(const Value &value, Place &target,
                                      clang::QualType &type) {
    if (value.kind == Value::Kind::Address && value.place.named) {
      target = value.place.place;
      type = value.place.type;
      return true;
    }
    if (value.kind != Value::Kind::Load || !value.place.named ||
        !value.place.type->isPointerType())
      return false;
    target = value.place.place.with(StepDeref);
    type = value.place.type->getPointeeType();
    return true;
  }

  /// The owners that a call is about to be given: those that are null, and
  /// those that the function has not named yet.
  struct Before {
    std::set<Place> empty;
    std::set<Place> unnamed;
    std::set<Place> doubted;
    /// The calls that may have emptied them.
    std::map<Place, const clang::CallExpr *> emptied;
    void note(const Place &owner, const OwnerState &state, bool recorded) {
      if (state.emptied != nullptr)
        emptied[owner] = state.emptied;
      if (state.doubted)
        doubted.insert(owner);
      if (state.bits == StateNull)
        empty.insert(owner);
      else if (!recorded)
        unnamed.insert(owner);
    }
  };
  [[nodiscard]] Before ownersBefore(const Flow &flow,
                                    const Value &value) const {
    Before before;
    Place target;
    clang::QualType type;
    if (!pointedBy(value, target, type))
      return before;
    llvm::SmallVector<Place, 8> fields;
    ownerFields(type, target, fields, Members::Unions);
    for (const Place &field : fields)
      before.note(field, stateOf(flow, field), flow.owners.contains(field));
    return before;
  }

  /// Amendment: the owners below what a call may change are the callee's
  /// to leave (its exit check leaves none moved); the caller does not check
  /// them for leaks after it.
  void leaveToCallee(Flow &flow, const Value &value, bool drops,
                     const clang::CallExpr &call, unsigned argument,
                     const Before &before) {
    Place target;
    clang::QualType type;
    if (!pointedBy(value, target, type))
      return;
    eraseBelow(flow, target);
    llvm::SmallVector<Place, 8> fields;
    ownerFields(type, target, fields, Members::Unions);
    for (const Place &field : fields) {
      if (drops)
        flow.owners[field] = OwnerState{.bits = StateNull};
      else
        leave(flow, field, /*unknown=*/false, call, argument,
              llvm::ArrayRef<std::uintptr_t>(field.path)
                  .drop_front(target.path.size()),
              before);
    }
  }

  //===--------------------------------------------------------------------===//
  // What a call leaves, by its result (amendment 26)
  //===--------------------------------------------------------------------===//

  /// What a function does to a member, wherever it is.
  struct Emptying {
    /// It assigns null, or it goes on along the list in a loop.
    bool drains = false;
    /// It assigns what another member held (`q->head = n->next`), once.
    bool steps = false;
    /// It assigns another block.
    bool fills = false;
  };
  /// RFC 0061 amendment 5: what `callee` and the functions of this file that
  /// it calls assign to `field`.
  void findEmptying(const clang::FunctionDecl *callee,
                    const clang::FieldDecl *field, bool loops,
                    llvm::SmallPtrSetImpl<const clang::FunctionDecl *> &seen,
                    Emptying &found) const {
    const clang::FunctionDecl *definition =
        callee == nullptr ? nullptr : callee->getDefinition();
    if (definition == nullptr || definition->getBody() == nullptr ||
        !seen.insert(definition).second || seen.size() > 32)
      return;
    // The locals that hold what a member held.
    llvm::SmallPtrSet<const clang::VarDecl *, 8> stepped;
    const auto noteStep = [&](const clang::VarDecl *local,
                              const clang::Expr *value) {
      if (local != nullptr && value != nullptr &&
          llvm::isa<clang::MemberExpr>(value->IgnoreParenCasts()))
        stepped.insert(local);
    };
    forEachStatement(definition->getBody(), [&](const clang::Stmt *each) {
      if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(each))
        for (const clang::Decl *one : declared->decls())
          if (const auto *local = llvm::dyn_cast<clang::VarDecl>(one))
            noteStep(local, local->getInit());
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
          assign != nullptr && assign->getOpcode() == clang::BO_Assign)
        noteStep(variableOf(assign->getLHS()), assign->getRHS());
    });
    const auto look = [&](const clang::Stmt *each, bool loop) {
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each)) {
        findEmptying(call->getDirectCallee(), field, loop, seen, found);
        return;
      }
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
      if (assign == nullptr || assign->getOpcode() != clang::BO_Assign)
        return;
      const clang::Expr *value = assign->getRHS()->IgnoreParenCasts();
      while (const auto *chained = llvm::dyn_cast<clang::BinaryOperator>(value))
        if (chained->getOpcode() == clang::BO_Assign)
          value = chained->getRHS()->IgnoreParenCasts();
        else
          break;
      const auto *target =
          llvm::dyn_cast<clang::MemberExpr>(assign->getLHS()->IgnoreParens());
      if (target == nullptr || target->getMemberDecl() != field) {
        // (`*q = (struct queue){0};`)
        const clang::RecordDecl *record =
            assign->getLHS()->getType()->getAsRecordDecl();
        if (record != nullptr && record->getDefinition() != nullptr &&
            record->getDefinition() == field->getParent()->getDefinition()) {
          const bool cleared = llvm::isa<clang::CompoundLiteralExpr>(value);
          found.drains = found.drains || cleared;
          found.fills = found.fills || !cleared;
        }
        return;
      }
      const clang::VarDecl *local = variableOf(value);
      if (value->isNullPointerConstant(
              ast, clang::Expr::NPC_ValueDependentIsNotNull) !=
          clang::Expr::NPCK_NotNull)
        found.drains = true;
      else if (llvm::isa<clang::MemberExpr>(value) ||
               (local != nullptr && stepped.contains(local)))
        (loop ? found.drains : found.steps) = true;
      else
        found.fills = true;
    };
    const std::function<void(const clang::Stmt *, bool)> visit =
        [&](const clang::Stmt *statement, bool loop) {
          if (statement == nullptr)
            return;
          look(statement, loop);
          const bool inside =
              loop ||
              llvm::isa<clang::ForStmt, clang::WhileStmt, clang::DoStmt>(
                  statement);
          for (const clang::Stmt *child : statement->children())
            visit(child, inside);
        };
    visit(definition->getBody(), loops);
  }
  /// The call that may have emptied the owner at `path` below an argument of
  /// `call`, after it, if `before` had before it.
  [[nodiscard]] const clang::CallExpr *
  emptiedBy(const clang::CallExpr &call, llvm::ArrayRef<std::uintptr_t> path,
            const clang::CallExpr *before) const {
    if (fixes == nullptr || path.empty() || path.back() == StepDeref ||
        path.back() == StepIndex)
      return nullptr;
    Emptying found;
    llvm::SmallPtrSet<const clang::FunctionDecl *, 8> seen;
    findEmptying(call.getDirectCallee(), fieldOf(path.back()),
                 loopAround(call) != nullptr, seen, found);
    // (One that also puts a block there, as a buffer that grows, says
    // nothing.)
    if (found.fills)
      return nullptr;
    return found.drains ? &call : before;
  }
  /// The innermost loop that `statement` is in.
  [[nodiscard]] const clang::Stmt *
  loopAround(const clang::Stmt &statement) const {
    const clang::Stmt *at = parents.getParent(&statement);
    while (at != nullptr &&
           !llvm::isa<clang::ForStmt, clang::WhileStmt, clang::DoStmt>(at))
      at = parents.getParent(at);
    return at;
  }

  /// The statement that `at` is part of; null if it is a condition or a loop's
  /// part, which nothing can be written before.
  [[nodiscard]] const clang::Stmt *wholeStatement(const clang::Stmt *at) const {
    while (llvm::isa_and_nonnull<clang::Expr, clang::DeclStmt>(
        parents.getParent(at)))
      at = parents.getParent(at);
    const clang::Stmt *parent = parents.getParent(at);
    const auto *branch = llvm::dyn_cast_or_null<clang::IfStmt>(parent);
    return llvm::isa_and_nonnull<clang::CompoundStmt, clang::SwitchCase,
                                 clang::LabelStmt>(parent) ||
                   (branch != nullptr && branch->getCond() != at)
               ? at
               : nullptr;
  }

  /// Whether `statement` calls `emptied`, or names what `place` is in other
  /// than by another of its members.
  [[nodiscard]] bool usesOwner(const clang::Stmt &statement, const Place &place,
                               const clang::Stmt &emptied) const {
    const std::string name = text(place);
    bool uses = false;
    // (`*q = keep;` is what the stop is for.)
    const clang::Stmt *read = &statement;
    if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(read);
        assign != nullptr && assign->getOpcode() == clang::BO_Assign)
      read = assign->getRHS();
    forEachStatement(read, [&](const clang::Stmt *each) {
      const auto *member = llvm::dyn_cast<clang::MemberExpr>(each);
      uses = uses || each == &emptied ||
             (member != nullptr && text(member) == name);
      const auto *whole = llvm::dyn_cast<clang::DeclRefExpr>(each);
      if (whole != nullptr && whole->getDecl() == place.root)
        uses = uses || !llvm::isa_and_nonnull<clang::MemberExpr>(
                           parents.getParentIgnoreParenCasts(whole));
    });
    return uses;
  }

  /// RFC 0061 amendment 5: `if (q.head) abort();` before `at`, where a call
  /// that empties lists was given `place` since a block was last put there,
  /// and its loop is over.
  [[nodiscard]] std::optional<Want> emptyStop(const OwnerState &state,
                                              const Place &place,
                                              const clang::Stmt *at) const {
    if (fixes == nullptr || !emit || state.emptied == nullptr ||
        at == nullptr || (state.bits & (StateMoved | StatePending)) != 0)
      return std::nullopt;
    const std::string stop = cat("if (", text(place), ") abort();");
    Want wanted;
    wanted.kind = Want::Kind::Write;
    wanted.level = "likely";
    wanted.aspect = "slot";
    wanted.fact = stop;
    wanted.because = {place.root};
    const auto *block = llvm::dyn_cast<clang::CompoundStmt>(at);
    const clang::Stmt *statement = at;
    if (block == nullptr) {
      statement = wholeStatement(at);
      if (statement == nullptr)
        return std::nullopt;
    }
    // (`return finish(&q);`, `return q.head;`: it has a use for the block.)
    if (block == nullptr && usesOwner(*statement, place, *state.emptied))
      return std::nullopt;
    // (`return NULL;` ends in one.)
    if (at->getBeginLoc().isMacroID() ||
        (!llvm::isa<clang::ReturnStmt>(at) && at->getEndLoc().isMacroID()))
      return std::nullopt;
    // (`while ((m = pop(&q))) if (bad(m)) return -1;` leaves the rest.)
    if (const clang::Stmt *loop = loopAround(*state.emptied))
      for (const clang::Stmt *above = statement; above != nullptr;
           above = parents.getParent(above))
        if (above == loop)
          return std::nullopt;
    if (block != nullptr) {
      bool first = false;
      const clang::SourceLocation end = block->getRBracLoc();
      const std::string indent = indentation(end, first);
      wanted.insertions.emplace_back(end, first ? cat("  ", stop, "\n", indent)
                                                : cat(stop, " "));
    } else if (!insertBefore(wanted, *statement, "", stop)) {
      return std::nullopt;
    }
    wanted.description = cat("write '", stop, "' before this: '",
                             calleeName(*state.emptied), "' left it empty");
    return wanted;
  }

  /// Whether `callee` goes along a list: in a loop, or by calling itself.
  [[nodiscard]] static bool walks(const clang::FunctionDecl &callee) {
    const clang::FunctionDecl *definition = callee.getDefinition();
    if (definition == nullptr || definition->getBody() == nullptr)
      return false;
    bool found = false;
    forEachStatement(definition->getBody(), [&](const clang::Stmt *each) {
      const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
      found =
          found ||
          llvm::isa<clang::ForStmt, clang::WhileStmt, clang::DoStmt>(each) ||
          (call != nullptr && call->getDirectCallee() != nullptr &&
           call->getDirectCallee()->getCanonicalDecl() ==
               definition->getCanonicalDecl());
    });
    return found;
  }

  /// Records what `call` leaves in `owner`, which is at `path` below its
  /// argument (`unknown`: the callee's row does not say).
  void leave(Flow &flow, const Place &owner, bool unknown,
             const clang::CallExpr &call, unsigned argument,
             llvm::ArrayRef<std::uintptr_t> path, const Before &before) {
    const unsigned nulls = unknown ? 0
                                   : leavesNull(call, argument, path,
                                                before.empty.contains(owner));
    const unsigned kept = unknown || !before.unnamed.contains(owner)
                              ? 0
                              : leavesNull(call, argument, path, true);
    const auto earlier = before.emptied.find(owner);
    const clang::CallExpr *emptied =
        emptiedBy(call, path,
                  earlier == before.emptied.end() ? nullptr : earlier->second);
    if (nulls == ResultAny)
      flow.owners[owner] = OwnerState{.bits = StateNull};
    else if (kept == ResultAny)
      flow.owners.erase(owner);
    else
      flow.owners[owner] =
          OwnerState{.bits = StateHolds | StateNull,
                     .doubted = before.doubted.contains(owner),
                     .nullWith = nulls,
                     .keptWith = kept,
                     .since = &call,
                     .left = (nulls | kept) != 0 ? &call : nullptr,
                     .emptied = emptied};
  }

  /// Amendment 96: whether `known`, an owner in a struct that this function
  /// initializes, is as a function of another file, which was given its struct,
  /// left it: as null as it was, if that one starts a struct too.
  [[nodiscard]] bool
  startedElsewhere(const clang::ParmVarDecl &parameter,
                   std::map<Place, OwnerState>::const_iterator known,
                   const Flow &flow) const {
    if (!initialized.contains(&parameter) || known == flow.owners.end() ||
        (known->second.bits & (StateMoved | StatePending)) != 0)
      return false;
    const auto *call =
        llvm::dyn_cast_or_null<clang::CallExpr>(known->second.since);
    return call != nullptr && call->getDirectCallee() != nullptr &&
           definitionOf(call->getDirectCallee()) == nullptr &&
           rowOf(*call).entry == nullptr && !returnsOwner(*call);
  }

  /// The results with which `call` leaves the owner at `path` below its
  /// argument null (one it never returns is one of them). With `empty`, the
  /// owner was null before the call.
  [[nodiscard]] unsigned leavesNull(const clang::CallExpr &call,
                                    unsigned argument,
                                    llvm::ArrayRef<std::uintptr_t> path,
                                    bool empty) {
    if (path.empty())
      if (const clang::QualType type = parameterType(call, argument);
          !type.isNull() && type->isPointerType())
        if (const std::optional<unsigned> leaves =
                ownedIf(type->getPointeeType(), ast))
          return empty ? ResultAny & ~*leaves : 0U;
    const OwnerSummary &callee = summaryOf(call);
    if (!callee.settled)
      return 0;
    unsigned with = 0;
    for (const auto &[i, outcome] : llvm::enumerate(callee.outcomes)) {
      const auto says = [&](const auto &all) {
        const auto found = all.find(argument);
        return found != all.end() && found->second.contains(path.vec());
      };
      if (!outcome.seen || says(outcome.nulls) ||
          (empty && says(outcome.untouched)))
        with |= 1U << i;
    }
    return with;
  }

  /// The call whose result `expression` is, as it is or widened: a call, an
  /// assignment of one, or a local that holds one.
  [[nodiscard]] const clang::CallExpr *
  resultOf(const Flow &flow, const clang::Expr *expression) const {
    const clang::Expr *e = expression->IgnoreParens();
    if (const clang::CallExpr *given = givenShare(*e))
      return given;
    // (A pointer is null or it is not, whatever its type.)
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e);
        cast != nullptr && cast->getSubExpr()->getType()->isPointerType() &&
        (cast->getCastKind() == clang::CK_BitCast ||
         cast->getCastKind() == clang::CK_NoOp ||
         cast->getCastKind() == clang::CK_PointerToBoolean))
      return resultOf(flow, cast->getSubExpr());
    if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e)) {
      const clang::Expr *inner = cast->getSubExpr();
      if (cast->getCastKind() == clang::CK_LValueToRValue) {
        const auto *reference =
            llvm::dyn_cast<clang::DeclRefExpr>(inner->IgnoreParens());
        const auto *variable =
            reference == nullptr
                ? nullptr
                : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
        const auto found = flow.results.find(variable);
        return found == flow.results.end() ? nullptr : found->second;
      }
      const clang::QualType from = inner->getType();
      const clang::QualType to = cast->getType();
      // (A conversion that keeps the value, and so its sign.)
      const bool keeps =
          cast->getCastKind() == clang::CK_IntegralToBoolean ||
          (cast->getCastKind() == clang::CK_IntegralCast &&
           (ast.getTypeSize(from) < ast.getTypeSize(to)
                ? from->isUnsignedIntegerOrEnumerationType() ||
                      !to->isUnsignedIntegerOrEnumerationType()
                : ast.getTypeSize(from) == ast.getTypeSize(to) &&
                      from->isUnsignedIntegerOrEnumerationType() ==
                          to->isUnsignedIntegerOrEnumerationType()));
      return keeps ? resultOf(flow, inner) : nullptr;
    }
    if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(e))
      return assign->getOpcode() == clang::BO_Assign &&
                     clang::ASTContext::hasSameUnqualifiedType(
                         assign->getType(), assign->getRHS()->getType())
                 ? resultOf(flow, assign->getRHS())
                 : nullptr;
    return llvm::dyn_cast<clang::CallExpr>(e);
  }

  /// `variable` was given `value` (none: another it was not told).
  void noteResult(Flow &flow, const clang::VarDecl *variable,
                  const clang::Expr *value) {
    if (variable == nullptr || !variable->getType()->isScalarType())
      return;
    const clang::CallExpr *call =
        value != nullptr && variable->hasLocalStorage() &&
                !addressed.contains(variable) &&
                !variable->getType().isVolatileQualified()
            ? resultOf(flow, value)
            : nullptr;
    if (call != nullptr)
      flow.results[variable] = call;
    else
      flow.results.erase(variable);
  }

  /// Amendment 126: `p = node;` with `p` to walk the list from `node`, which
  /// keeps its block: what `node = p;` right after it does.
  void giveLeft(Flow &flow, const clang::VarDecl *walker,
                const clang::Expr *name, const clang::Expr *value,
                const clang::Stmt *by) {
    const auto left = lefts.find(walker);
    if (walker == nullptr || left == lefts.end() ||
        !reads(value, *left->second))
      return;
    const clang::Expr *read = loadOf(name);
    handleAssign(flow, nameOf(*left->second), read, by);
    noteCopy(flow, left->second, read);
  }

  /// An expression that names `variable`.
  const clang::Expr *nameOf(const clang::VarDecl &variable) {
    const clang::Expr *&reference = declaredNames[&variable];
    if (reference == nullptr)
      reference = clang::DeclRefExpr::Create(
          ast, clang::NestedNameSpecifierLoc(), clang::SourceLocation(),
          // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
          const_cast<clang::VarDecl *>(&variable), false,
          variable.getLocation(), variable.getType(), clang::VK_LValue);
    return reference;
  }

  /// Amendment 132: what a call left where it was may be elsewhere now.
  static void forgetAnswers(Flow &flow) {
    for (auto &[variable, borrow] : flow.borrows)
      borrow.answers.reset();
  }

  /// Amendment 121: `variable` was given `value` (null: another one), or, if it
  /// is null, something in memory changed.
  void noteCopy(Flow &flow, const clang::VarDecl *variable,
                const clang::Expr *value) const {
    if (variable == nullptr || addressed.contains(variable) ||
        !variable->hasLocalStorage()) {
      flow.copies.clear();
      forgetAnswers(flow);
      return;
    }
    std::erase_if(flow.names, [&](const auto &each) {
      return each.first == variable || each.second == variable;
    });
    if (const clang::VarDecl *from =
            value == nullptr ? nullptr : variableOf(stripLoad(value));
        from != nullptr && from != variable && from->hasLocalStorage() &&
        !addressed.contains(from) && variable->getType()->isPointerType()) {
      const auto first = flow.names.find(from);
      flow.names[variable] = first == flow.names.end() ? from : first->second;
    }
    std::erase_if(flow.copies, [&](const auto &each) {
      return each.first == variable || each.second.root == variable;
    });
    if (value == nullptr || !variable->getType()->isPointerType() ||
        variable->getType().isVolatileQualified())
      return;
    // (`node = p` gave the block of `p`, which only borrows it now; so does
    // `node = p = head`.)
    Value read = classify(value);
    const auto *chained =
        llvm::dyn_cast<clang::BinaryOperator>(value->IgnoreParenCasts());
    if (chained != nullptr && chained->getOpcode() != clang::BO_Assign)
      chained = nullptr;
    if (const clang::VarDecl *from = variableOf(
            chained != nullptr ? chained->getLHS() : stripLoad(value));
        from != nullptr && isOwnerVariable(*from) && from->hasLocalStorage() &&
        !addressed.contains(from)) {
      read.kind = Value::Kind::Load;
      if (chained != nullptr)
        read.place = placeOf(chained->getLHS());
      read.place.owner = true;
    }
    if (read.kind == Value::Kind::Load && read.place.owner &&
        read.place.named && read.place.barrier == Barrier::None &&
        read.place.place.root != nullptr && read.place.place.root != variable &&
        !llvm::is_contained(read.place.place.path, StepIndex))
      flow.copies.insert_or_assign(variable, read.place.place);
  }

  /// The local an lvalue names.
  [[nodiscard]] static const clang::VarDecl *
  variableOf(const clang::Expr *lvalue) {
    const auto *reference =
        llvm::dyn_cast<clang::DeclRefExpr>(lvalue->IgnoreParens());
    return reference == nullptr
               ? nullptr
               : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
  }

  /// `call` returned one of `results`: what it then left null is null, and
  /// what it kept is a borrow of where it is.
  void refineResult(Flow &flow, const clang::CallExpr &call,
                    unsigned results) const {
    for (auto &[variable, borrow] : flow.borrows)
      if (borrow.keptBy == &call) {
        if ((results & ~borrow.keptWith) == 0) {
          borrow.gone = false;
          borrow.keptBy = nullptr;
        } else if ((results & borrow.keptWith) == 0) {
          borrow.keptBy = nullptr;
        }
      }
    // Amendment 132: and what it left where it was.
    for (auto each = flow.borrows.begin(); each != flow.borrows.end();) {
      const auto at = each++;
      const std::shared_ptr<const BorrowAnswers> answers = at->second.answers;
      if (answers == nullptr || answers->call != &call)
        continue;
      std::optional<BorrowAnswers::Answer> any;
      for (const auto &[k, with] : llvm::enumerate(answers->with))
        if ((results & (1U << k)) != 0 && summaryOf(call).outcomes.at(k).seen)
          any = any ? BorrowAnswers::either(*any, with) : with;
      if (!any || !any->known)
        continue;
      if (any->borrow)
        at->second = std::move(*any->borrow);
      else
        flow.borrows.erase(at);
    }
    // Amendment 75: and what it did not take is the function's again.
    llvm::SmallVector<Place, 4> fields;
    llvm::SmallVector<std::shared_ptr<const GivenParts>, 2> again;
    for (auto &[place, state] : flow.owners)
      if (state.givenTo == &call) {
        if ((results & state.takenWith) == 0) {
          if (state.parts == OwnerState::Parts::Unknown)
            partsOf(place, fields);
          if (state.before != nullptr)
            again.push_back(state.before);
          state = OwnerState{
              .bits = state.bits & ~unsigned{StateMoved},
              .fresh = state.parts == OwnerState::Parts::Empty ||
                       (state.before != nullptr && state.before->fresh),
              .shared = isGiven(call) ? Shared::Whole : Shared::Unknown,
              .since = state.since};
          if (place.path.empty())
            flow.borrows.erase(place.root);
        } else if ((results & state.backWith) == 0) {
          state.bits = StateMoved;
          state.givenTo = nullptr;
          state.backWith = 0;
          state.takenWith = 0;
          state.before = nullptr;
        }
      }
    for (const Place &field : fields)
      flow.owners[field] = OwnerState{.bits = StateHolds | StateNull};
    for (const std::shared_ptr<const GivenParts> &each : again)
      for (const auto &[field, state] : each->owners)
        flow.owners.insert_or_assign(field, state);
    llvm::SmallVector<Place, 4> nulls;
    llvm::SmallVector<Place, 4> kept;
    for (auto &[place, state] : flow.owners)
      if (state.left == &call &&
          (state.bits & (StateMoved | StatePending)) == 0) {
        if ((results & ~state.nullWith) == 0)
          nulls.push_back(place);
        else if ((results & ~state.keptWith) == 0)
          kept.push_back(place);
      }
    for (const Place &place : kept)
      flow.owners.erase(place);
    for (const Place &place : nulls) {
      flow.owners[place] = OwnerState{.bits = StateNull};
      eraseBelow(flow, place);
    }
  }

  /// The results for which `result op value` holds, for an integer `value`.
  [[nodiscard]] static unsigned resultsWhere(clang::BinaryOperatorKind op,
                                             const llvm::APSInt &value) {
    const bool zero = value.isZero();
    const bool negative = value.isNegative();
    const bool positive = !zero && !negative;
    const auto given = [](bool condition, unsigned result) {
      return condition ? result : 0U;
    };
    switch (op) {
    case clang::BO_EQ:
      return given(negative, ResultNegative) | given(zero, ResultZero) |
             given(positive, ResultPositive);
    case clang::BO_NE:
      return zero ? ResultNegative | ResultPositive : ResultAny;
    case clang::BO_LT:
      return ResultNegative | given(positive, ResultZero) |
             given(positive && !value.isOne(), ResultPositive);
    case clang::BO_LE:
      return ResultNegative | given(!negative, ResultZero) |
             given(positive, ResultPositive);
    case clang::BO_GT:
      return ResultPositive | given(negative, ResultZero) |
             given(negative && !value.isAllOnes(), ResultNegative);
    case clang::BO_GE:
      return ResultPositive | given(!positive, ResultZero) |
             given(negative, ResultNegative);
    default:
      return ResultAny;
    }
  }

  /// What the test of a call's result says of what the call left.
  void refineOutcome(Flow &flow, const clang::Expr *condition, bool truth) {
    refineCount(flow, condition, truth);
    if (const clang::CallExpr *call = resultOf(flow, condition)) {
      if (countsBefore(*call))
        return;
      refineResult(flow, *call,
                   truth ? ResultNegative | ResultPositive : ResultZero);
      return;
    }
    const auto *binary =
        llvm::dyn_cast<clang::BinaryOperator>(condition->IgnoreParenImpCasts());
    if (binary == nullptr || !binary->isComparisonOp() ||
        binary->getOpcode() == clang::BO_Cmp)
      return;
    clang::BinaryOperatorKind op = binary->getOpcode();
    const clang::Expr *tested = binary->getLHS();
    if (binary->isEqualityOp() && tested->getType()->isPointerType()) {
      if (isZero(tested))
        tested = binary->getRHS();
      else if (!isZero(binary->getRHS()))
        return;
      if (const clang::CallExpr *call = resultOf(flow, tested))
        refineResult(flow, *call,
                     truth == (op == clang::BO_EQ) ? ResultZero
                                                   : ResultPositive);
      return;
    }
    clang::Expr::EvalResult value;
    if (!binary->getRHS()->getType()->isIntegralOrEnumerationType() ||
        !tested->getType()->isIntegralOrEnumerationType())
      return;
    if (!binary->getRHS()->EvaluateAsInt(value, ast)) {
      if (!tested->EvaluateAsInt(value, ast))
        return;
      tested = binary->getRHS();
      op = clang::BinaryOperator::reverseComparisonOp(op);
    }
    if (const clang::CallExpr *call = resultOf(flow, tested)) {
      llvm::APSInt against = value.Val.getInt();
      // (`p->refs-- == 1`: the count is zero now.)
      if (countsBefore(*call) && against.isRepresentableByInt64())
        against = llvm::APSInt::get(against.getExtValue() - 1);
      refineResult(
          flow, *call,
          sharesWhere(
              *call, truth ? op : clang::BinaryOperator::negateComparisonOp(op),
              against));
    }
  }

  /// Whether `value` is a local that only counts up from a constant that is
  /// not negative, and so is never negative (but where it wraps around, which
  /// costs a leak that is not reported).
  [[nodiscard]] bool counts(const clang::Expr *value) const {
    const clang::VarDecl *variable = variableOf(value->IgnoreParenImpCasts());
    const auto natural = [&](const clang::Expr *given) {
      clang::Expr::EvalResult constant;
      return given != nullptr && given->EvaluateAsInt(constant, ast) &&
             !constant.Val.getInt().isNegative();
    };
    if (variable == nullptr || !variable->hasLocalStorage() ||
        llvm::isa<clang::ParmVarDecl>(variable) ||
        addressed.contains(variable) || !natural(variable->getInit()))
      return false;
    bool up = true;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(each);
          unary != nullptr && unary->isDecrementOp() &&
          variableOf(unary->getSubExpr()) == variable)
        up = false;
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
      if (assign != nullptr && assign->isAssignmentOp() &&
          variableOf(assign->getLHS()) == variable)
        up = up &&
             (assign->getOpcode() == clang::BO_Assign ||
              assign->getOpcode() == clang::BO_AddAssign) &&
             natural(assign->getRHS());
    });
    return up;
  }

  /// Amendment 50: records where the block of the owner `parameter` is when
  /// the function returns: below which other parameters or globals, if it
  /// stored it there and nothing released it since.
  void summarizeKept(const Flow &flow, const clang::ParmVarDecl &parameter,
                     OwnerSummary::Outcome &outcome) const {
    const unsigned index = parameter.getFunctionScopeIndex();
    const auto lose = [&] {
      outcome.lost.insert(index);
      outcome.kept.erase(index);
    };
    if (outcome.lost.contains(index))
      return;
    // (Amendment 132: a node that it takes out of a place, `move(n, to)`, or
    // leaves where it is.)
    if (!isOwnerType(parameter.getType())) {
      const auto taken = flow.owners.find(Place{.root = &parameter});
      const auto borrow = flow.borrows.find(&parameter);
      const bool gone = borrow != flow.borrows.end() && borrow->second.ended;
      if (!gone &&
          (taken == flow.owners.end() || taken->second.bits == StateNull ||
           (taken->second.bits == StateMoved &&
            taken->second.how == How::Lent))) {
        outcome.stayed.insert(index);
        return;
      }
      if (gone || taken == flow.owners.end() ||
          taken->second.bits != StateMoved) {
        lose();
        return;
      }
    }
    const OwnerState state = stateOf(flow, Place{.root = &parameter});
    if (state.bits == StateNull) {
      outcome.kept.try_emplace(index);
      return;
    }
    // (Amendment 107: where it still owns its block, that is `owner-leak` if
    // another path with this result took it, and nothing released it.)
    if ((state.bits & ~(StateNull | StateHolds)) == 0 &&
        !reassigned.contains(&parameter) && !addressed.contains(&parameter))
      return;
    const auto borrow = flow.borrows.find(&parameter);
    if (reassigned.contains(&parameter) || addressed.contains(&parameter) ||
        (state.bits & StatePending) != 0 || borrow == flow.borrows.end() ||
        borrow->second.gone || borrow->second.ended ||
        (borrow->second.isLoose() && isOwnerType(parameter.getType()))) {
      lose();
      return;
    }
    std::set<const clang::VarDecl *> roots;
    const auto add = [&](const clang::VarDecl *root) {
      const auto *other = llvm::dyn_cast_or_null<clang::ParmVarDecl>(root);
      const bool known =
          root != nullptr &&
          (other != nullptr ? other->getType()->isPointerType() &&
                                  !isOwnerType(other->getType()) &&
                                  !reassigned.contains(other)
                            : root->hasGlobalStorage());
      if (known)
        roots.insert(root);
      return known;
    };
    // (Amendment 143: a local on the way to it is a part of a parameter's.)
    const auto addEach = [&](const clang::VarDecl *root) {
      const clang::ParmVarDecl *into = nullptr;
      if (root != nullptr && root->hasLocalStorage() &&
          !llvm::isa<clang::ParmVarDecl>(root) &&
          root->getType()->isPointerType() && !isOwnerType(root->getType()) &&
          givenEach(*root, [&](const clang::Expr &value) {
            const clang::ParmVarDecl *found = insideParameter(value);
            const bool same = into == nullptr || into == found;
            into = found;
            return found != nullptr && same;
          }))
        return add(into);
      return add(root);
    };
    bool known = true;
    for (const Anchor &anchor : borrow->second.anchors)
      known = addEach(anchor.place.root) && known;
    for (const clang::VarDecl *root : borrow->second.roots)
      known = addEach(root) && known;
    // (Amendment 134: `x->parent->left = y; y->left = x;`: `x` is somewhere
    // that no parameter says.)
    if (borrow->second.isLoose() || !known || roots.empty()) {
      if (isOwnerType(parameter.getType())) {
        lose();
        return;
      }
      outcome.loose.insert(index);
    }
    outcome.kept[index].insert(roots.begin(), roots.end());
  }

  /// Amendment 100: a parameter `T *WEAVEC_OWNED WEAVEC_ESCAPES`: the function
  /// takes the block, and it is below another argument when it returns.
  [[nodiscard]] bool keptBelow(clang::QualType type) const {
    return !type.isNull() && isOwnerType(type) &&
           hasAnnotation(annotationsOf(type, ast), EscapesAnnotation);
  }
  /// Whether a parameter of `type` can lead to where a block is kept.
  [[nodiscard]] bool mayKeep(clang::QualType type) const {
    return !type.isNull() && type->isPointerType() && !isOwnerType(type) &&
           !type->getPointeeType().isConstQualified() &&
           (type->getPointeeType()->isRecordType() ||
            isOwnerType(type->getPointeeType()));
  }

  /// Amendment 100: `local`, given to such a parameter, points into what the
  /// other arguments point to from then on.
  void lendDeclared(Flow &flow, const clang::CallExpr &call, unsigned i,
                    const clang::VarDecl &local) {
    BorrowState borrow;
    for (unsigned j = 0; j < call.getNumArgs(); ++j) {
      if (j == i || !mayKeep(parameterType(call, j)))
        continue;
      const clang::Expr *into = call.getArg(j);
      const Value value = classify(into);
      if (value.kind == Value::Kind::Null)
        continue;
      for (Anchor anchor : reachOf(flow, value)) {
        anchor.below = true;
        addUnique(borrow.anchors, anchor);
      }
      const BorrowState at = borrowOf(flow, into);
      for (const clang::VarDecl *each : at.roots)
        addUnique(borrow.roots, each);
      // (Not `isLoose`: what a pointer with roots alone leads to is above.)
      borrow.loose = borrow.loose || at.loose;
      borrow.ended = borrow.ended || at.ended;
    }
    if (!borrow.ended && (!borrow.anchors.empty() || !borrow.roots.empty()))
      flow.borrows[&local] = std::move(borrow);
  }

  /// Amendment 100, in the file that defines the function: each parameter
  /// that is declared so is below another one with every result, by the flow
  /// of the body; and, for the fixer, which of the others are.
  void checkKept() {
    const llvm::SaveAndRestore<bool> reporting(emit, true);
    for (const clang::ParmVarDecl *parameter : function.parameters()) {
      const bool declared = keptBelow(parameter->getType());
      if (!declared && (fixes == nullptr || !function.isExternallyVisible() ||
                        !parameter->getType()->isPointerType() ||
                        (!isOwnerType(parameter->getType()) &&
                         !holdsOwners(parameter->getType()->getPointeeType()))))
        continue;
      const OwnerSummary &made = summaryOf(&function);
      const unsigned index = parameter->getFunctionScopeIndex();
      if (fixes != nullptr && made.initializes.contains(index))
        fixes->report(fixes->factOf("initializes", *parameter));
      if (!isOwnerType(parameter->getType()))
        continue;
      bool kept = made.settled;
      bool somewhere = false;
      for (const OwnerSummary::Outcome &outcome : made.outcomes) {
        if (!outcome.seen)
          continue;
        const auto found = outcome.kept.find(index);
        kept = kept && found != outcome.kept.end() &&
               llvm::all_of(found->second, [&](const clang::VarDecl *root) {
                 return llvm::isa<clang::ParmVarDecl>(root) &&
                        mayKeep(root->getType());
               });
        somewhere = somewhere ||
                    (found != outcome.kept.end() && !found->second.empty());
      }
      if (kept && somewhere) {
        if (fixes != nullptr)
          fixes->report(fixes->factOf("kept", *parameter));
      } else if (declared) {
        error(parameter->getLocation(), rule::Escape,
              cat("'", parameter->getName().str(),
                  "' is declared WEAVEC_OWNED WEAVEC_ESCAPES, and is not below "
                  "another parameter on every path when '",
                  function.getName().str(), "' returns"),
              {},
              "a caller goes on using what it gave: remove WEAVEC_ESCAPES if "
              "the function may release the block, or keep it in a global or "
              "with some results only",
              Want{.kind = Want::Kind::Subject,
                   .declaration = parameter,
                   .subjects = {}});
      }
    }
  }

  /// Amendment 100: `append(parent, b); return b;`, where `append` is defined
  /// in another file: its declaration says that it keeps the block, if that
  /// file shows it.
  [[nodiscard]] std::optional<Want> keptWant(const Located &located,
                                             const OwnerState &state,
                                             const clang::Expr *at) const {
    const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(state.cause);
    if (fixes == nullptr || !emit || call == nullptr ||
        !located.place.path.empty() || rowOf(*call).entry != nullptr ||
        call->getDirectCallee() == nullptr || definitionOf(*call) != nullptr)
      return std::nullopt;
    if (const auto *next = llvm::dyn_cast_or_null<clang::CallExpr>(
            parents.getParentIgnoreParenCasts(at)))
      for (unsigned i = 0; i < next->getNumArgs(); ++i)
        if (next->getArg(i)->IgnoreParenCasts() == at->IgnoreParenCasts() &&
            effectOf(*next, i) != Effect::Borrow)
          return std::nullopt;
    const clang::FunctionDecl &callee = *call->getDirectCallee();
    const auto parameters = callee.parameters();
    for (unsigned i = 0; i < call->getNumArgs() && i < parameters.size(); ++i) {
      const clang::ParmVarDecl *parameter = parameters[i];
      if (variableOf(call->getArg(i)->IgnoreParenCasts()) !=
              located.place.root ||
          !isOwnerType(parameter->getType()) ||
          keptBelow(parameter->getType()) ||
          // (Only what is taken with every result is kept.)
          ownedIf(parameter->getType(), ast) ||
          llvm::none_of(parameters, [&](const clang::ParmVarDecl *other) {
            return other != parameter && mayKeep(other->getType());
          }))
        continue;
      Want wanted;
      wanted.kind = Want::Kind::Escapes;
      wanted.declaration = parameter;
      wanted.rests = {fixes->factOf("kept", *parameter)};
      wanted.description = cat(" if '", callee.getName().str(),
                               "' always keeps it below another argument");
      return wanted;
    }
    return std::nullopt;
  }

  /// What a local borrows once `call` has stored its block, the argument `i`,
  /// below another argument, as the body of the function shows; none if it
  /// does not.
  std::optional<BorrowState>
  keptBelowOthers(Flow &flow, const clang::CallExpr &call, unsigned i) {
    const OwnerSummary &callee = summaryOf(call);
    unsigned with = 0;
    std::set<const clang::VarDecl *> roots;
    for (const auto &[k, outcome] : llvm::enumerate(callee.outcomes)) {
      const auto kept = outcome.kept.find(i);
      if (outcome.seen && kept == outcome.kept.end())
        continue;
      with |= 1U << k;
      if (outcome.seen)
        roots.insert(kept->second.begin(), kept->second.end());
    }
    if (with == 0 || roots.empty())
      return std::nullopt;
    std::optional<BorrowState> borrow = borrowBelow(flow, call, roots);
    if (borrow && with != ResultAny) {
      borrow->gone = true;
      borrow->keptBy = &call;
      borrow->keptWith = with;
    }
    return borrow;
  }

  /// The borrow of a block that is somewhere below `roots`, parameters of the
  /// function that `call` calls, or globals.
  std::optional<BorrowState>
  borrowBelow(Flow &flow, const clang::CallExpr &call,
              const std::set<const clang::VarDecl *> &roots) {
    BorrowState borrow;
    bool empty = false;
    for (const clang::VarDecl *root : roots) {
      const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(root);
      if (parameter == nullptr) {
        addUnique(borrow.anchors,
                  Anchor{.place = Place{.root = root}, .below = true});
        addUnique(borrow.roots, root);
        continue;
      }
      const clang::Expr *into = call.getArg(parameter->getFunctionScopeIndex());
      const Value given = classify(into);
      // (Amendment 107: below null nothing is kept, and the callee stops
      // there; the first time round a loop, `suffix(last, n)` is given it.
      // Below what a reference leads to, no owner here ends it, as with
      // `last->next = n;`.)
      const BorrowState at = borrowOf(flow, into);
      empty =
          empty || given.kind == Value::Kind::Null ||
          (given.kind == Value::Kind::Load && given.place.place.path.empty() &&
           given.place.place.root != nullptr &&
           !llvm::isa<clang::ParmVarDecl>(given.place.place.root) &&
           borrows(given.place.place.root) && !at.gone && !at.ended &&
           at.anchors.empty() && at.roots.empty());
      for (Anchor anchor : reachOf(flow, given)) {
        anchor.below = true;
        addUnique(borrow.anchors, anchor);
      }
      // (`move(n, to)` ended `to` with the results with which it released `n`,
      // and stored `n` below it with the others.)
      const bool byThis = at.ended && at.endedBy == &call;
      if (byThis)
        for (Anchor anchor : at.anchors) {
          anchor.below = true;
          addUnique(borrow.anchors, anchor);
        }
      for (const clang::VarDecl *each : at.roots)
        addUnique(borrow.roots, each);
      // (As in `lendDeclared`.)
      borrow.loose = borrow.loose || at.loose;
      borrow.ended = borrow.ended || (at.ended && !byThis);
    }
    if (borrow.ended ||
        (borrow.anchors.empty() && borrow.roots.empty() && !empty))
      return std::nullopt;
    return borrow;
  }

  /// Amendment 132: `call` took the block of `local`, its argument `i`, out of
  /// the place that owned it, or not: the local points into where it is with
  /// each result that says so, and to nothing with the others.
  void endTaken(Flow &flow, const clang::CallExpr &call, unsigned i,
                const clang::VarDecl *local) {
    auto answers = std::make_shared<BorrowAnswers>();
    answers->call = &call;
    BorrowAnswers::Answer before{.known = true, .borrow = std::nullopt};
    if (const auto found = flow.borrows.find(local);
        found != flow.borrows.end())
      before.borrow = found->second;
    std::optional<BorrowAnswers::Answer> any;
    for (const auto &[outcome, with] :
         llvm::zip(summaryOf(call).outcomes, answers->with)) {
      if (!outcome.seen)
        continue;
      const auto kept = outcome.kept.find(i);
      const bool stays = outcome.stayed.contains(i);
      if (!outcome.lost.contains(i)) {
        const bool loose = outcome.loose.contains(i);
        if (kept != outcome.kept.end() && (loose || !kept->second.empty())) {
          with.borrow = borrowBelow(flow, call, kept->second);
          if (loose && !with.borrow)
            with.borrow.emplace();
          if (loose)
            with.borrow->loose = true;
          with.known = with.borrow.has_value();
          if (stays)
            with = BorrowAnswers::either(with, before);
        } else if (stays) {
          with = before;
        }
      }
      any = any ? BorrowAnswers::either(*any, with) : with;
    }
    if (any && any->known) {
      if (!any->borrow) {
        flow.borrows.erase(local);
        return;
      }
      any->borrow->answers = std::move(answers);
      flow.borrows[local] = std::move(*any->borrow);
      return;
    }
    const auto first = [&](const clang::VarDecl *variable) {
      const auto found = flow.names.find(variable);
      return found == flow.names.end() ? variable : found->second;
    };
    llvm::SmallVector<const clang::VarDecl *, 2> same{local};
    for (const auto &[variable, from] : flow.names)
      for (const clang::VarDecl *each : {variable, from})
        if (first(each) == first(local) && !isOwnerVariable(*each))
          addUnique(same, each);
    for (const clang::VarDecl *each : same)
      endBorrow(flow.borrows[each], How::Released, &call, Place{.root = local});
    flow.borrows[local].answers = std::move(answers);
  }

  /// Amendment 50: `push(l, n);`, where the body of `push` shows that it
  /// stores the block of `n` below `*l`: the local that gave it points into
  /// what `l` points to from then on, as after `l->head = n;`; if it does so
  /// only with some results, once a test has shown one of them.
  void lendKept(Flow &flow, const clang::CallExpr &call) {
    const OwnerSummary &callee = summaryOf(call);
    const clang::FunctionDecl *definition = definitionOf(call);
    const bool shown = callee.settled && definition != nullptr;
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      const bool declared = keptBelow(parameterType(call, i));
      if (!declared && (!shown || i >= definition->getNumParams()))
        continue;
      const Value value = classify(call.getArg(i));
      if (value.kind != Value::Kind::Load || !value.place.place.path.empty() ||
          effectOf(call, i) != Effect::Consume)
        continue;
      const clang::VarDecl *local = value.place.place.root;
      if (local == nullptr || !local->hasLocalStorage() ||
          addressed.contains(local) ||
          stateOf(flow, value.place.place).cause != &call)
        continue;
      if (declared) {
        lendDeclared(flow, call, i, *local);
        continue;
      }
      if (std::optional<BorrowState> kept = keptBelowOthers(flow, call, i))
        flow.borrows[local] = std::move(*kept);
    }
  }

  /// `"ok"`, `&l->first`, an array: a pointer that is not null.
  [[nodiscard]] static bool isObject(const clang::Expr &value) {
    const clang::Expr *e = value.IgnoreParenCasts();
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(e))
      return address->getOpcode() == clang::UO_AddrOf;
    return e->getType()->isArrayType() || e->getType()->isFunctionType();
  }

  /// The results that `value`, which the function returns, may be, each with
  /// the flow in which it is.
  void eachOutcome(const Flow &flow, const clang::Expr *value,
                   llvm::function_ref<void(unsigned, const Flow &)> then) {
    const clang::Expr *e = value == nullptr ? nullptr : value->IgnoreParens();
    while (const auto *cast =
               llvm::dyn_cast_or_null<clang::ImplicitCastExpr>(e)) {
      if (cast->getCastKind() != clang::CK_IntegralCast &&
          cast->getCastKind() != clang::CK_IntegralToBoolean &&
          cast->getCastKind() != clang::CK_NoOp)
        break;
      e = cast->getSubExpr()->IgnoreParens();
    }
    if (const auto *conditional =
            llvm::dyn_cast_or_null<clang::ConditionalOperator>(e);
        conditional != nullptr && !conditional->HasSideEffects(ast)) {
      for (const bool truth : {true, false}) {
        Flow taken = flow;
        infeasible = false;
        refine(taken, conditional->getCond(), truth);
        if (!infeasible)
          eachOutcome(taken,
                      truth ? conditional->getTrueExpr()
                            : conditional->getFalseExpr(),
                      then);
      }
      infeasible = false;
      here = &flow;
      return;
    }
    unsigned possible = ResultAny;
    clang::Expr::EvalResult constant;
    if (value != nullptr && !value->isValueDependent()) {
      if (value->getType()->isIntegralOrEnumerationType() &&
          value->EvaluateAsInt(constant, ast))
        possible = resultsWhere(clang::BO_EQ, constant.Val.getInt());
      else if (value->getType()->isPointerType() &&
               classify(value).kind == Value::Kind::Null)
        possible = ResultZero;
      else if (value->getType()->isPointerType())
        possible =
            isObject(*value) ? ResultPositive : ResultZero | ResultPositive;
      else if (const std::optional<std::int64_t> number =
                   paths == nullptr ? std::nullopt
                                    : paths->valueOf(flow.facts, value))
        possible = resultsWhere(clang::BO_EQ, llvm::APSInt::get(*number));
      else if (value->getType()->isUnsignedIntegerOrEnumerationType() ||
               counts(value))
        possible = ResultZero | ResultPositive;
    }
    const bool tested = possible != ResultNegative && possible != ResultZero &&
                        possible != ResultPositive && value != nullptr &&
                        value->getType()->isScalarType();
    for (unsigned i = 0; i < 3; ++i) {
      if ((possible & (1U << i)) == 0)
        continue;
      Flow taken = flow;
      if (tested) {
        infeasible = false;
        if (const clang::CallExpr *call = resultOf(taken, value))
          refineResult(taken, *call, 1U << i);
        // (A pointer that a call returned may have been tested since.)
        if (value->getType()->isPointerType() ||
            resultOf(flow, value) == nullptr)
          refine(taken, value, (1U << i) != ResultZero);
        if (infeasible)
          continue;
        here = &taken;
      }
      then(i, taken);
    }
    infeasible = false;
    here = &flow;
  }

  /// Records what the function leaves in the owners below its parameters
  /// where it returns `value`.
  void summarizeOutcome(const Flow &flow, const clang::Expr *value) {
    eachOutcome(flow, value, [&](unsigned i, const Flow &taken) {
      OwnerSummary::Outcome &outcome = summary->outcomes.at(i);
      for (const clang::ParmVarDecl *parameter : function.parameters()) {
        if (!parameter->getType()->isPointerType() ||
            isOwnerType(parameter->getType()))
          continue;
        const unsigned index = parameter->getFunctionScopeIndex();
        std::set<std::vector<std::uintptr_t>> nulls;
        std::set<std::vector<std::uintptr_t>> untouched;
        // (One that is given another value does not lead to the caller's.)
        if (!reassigned.contains(parameter) && !addressed.contains(parameter)) {
          llvm::SmallVector<Place, 8> fields;
          pointedOwners(parameter->getType()->getPointeeType(),
                        Place{.root = parameter}.with(StepDeref), fields);
          for (const Place &field : fields) {
            std::vector<std::uintptr_t> path(std::next(field.path.begin()),
                                             field.path.end());
            // (What is null here is so whatever it was before.)
            const bool null = nowhere(taken, field) ||
                              stateOf(taken, field).bits == StateNull;
            const auto known = taken.owners.find(field);
            if (null ||
                (followed.contains(parameter) &&
                 (known == taken.owners.end() ||
                  (known->second.untold &&
                   (known->second.bits & (StateMoved | StatePending)) == 0))) ||
                startedElsewhere(*parameter, known, taken))
              untouched.insert(path);
            if (null)
              nulls.insert(std::move(path));
          }
        }
        const auto keep = [&](auto &all, auto &found) {
          if (!outcome.seen)
            all[index] = std::move(found);
          else
            std::erase_if(all[index], [&](const auto &path) {
              return !found.contains(path);
            });
        };
        keep(outcome.nulls, nulls);
        keep(outcome.untouched, untouched);
      }
      for (const clang::ParmVarDecl *parameter : function.parameters())
        if (!isOwnerType(parameter->getType())) {
          if (unlinked.contains(parameter))
            summarizeKept(taken, *parameter, outcome);
        } else {
          summarizeKept(taken, *parameter, outcome);
          const bool gone = value != nullptr && reads(value, *parameter);
          const unsigned index = parameter->getFunctionScopeIndex();
          const Place place{.root = parameter};
          outcome.owned[index] |=
              gone ? StateMoved : stateOf(taken, place).bits;
          llvm::SmallVector<Place, 8> fields;
          partsOf(place, fields);
          for (const Place &field : fields) {
            const auto known = taken.owners.find(field);
            if (stateOf(taken, field).bits == StateNull)
              continue;
            outcome.filled.insert(index);
            if (!followed.contains(parameter) ||
                (known != taken.owners.end() && !known->second.untold))
              outcome.changed.insert(index);
          }
        }
      outcome.seen = true;
    });
  }

  /// RFC 0063: whether a parameter's declaration says with which results the
  /// function takes, or leaves, a block.
  [[nodiscard]] bool hasConditions() const {
    return llvm::any_of(
        function.parameters(), [&](const clang::ParmVarDecl *parameter) {
          const clang::QualType type = parameter->getType();
          return ownedIf(type, ast) || (type->isPointerType() &&
                                        ownedIf(type->getPointeeType(), ast));
        });
  }

  /// RFC 0063 §2: that `ret`, which `flow` reaches, does as the declarations
  /// of the parameters say.
  void checkConditions(const Flow &flow, const clang::ReturnStmt &ret) {
    const clang::Expr *value = ret.getRetValue();
    if (value == nullptr)
      return;
    const clang::SourceLocation at = ret.getBeginLoc();
    // (One error for a place, whichever of its results are wrong.)
    std::set<Place> said;
    eachOutcome(flow, value, [&](unsigned i, const Flow &taken) {
      const unsigned result = 1U << i;
      const char *returned = "a positive number";
      if (value->getType()->isPointerType())
        returned = result == ResultZero ? "null" : "a pointer";
      else if (result == ResultZero)
        returned = value->getType()->isBooleanType() ? "false" : "0";
      else if (value->getType()->isBooleanType())
        returned = "true";
      else if (result == ResultNegative)
        returned = "a negative number";
      for (const clang::ParmVarDecl *parameter : function.parameters()) {
        const clang::QualType type = parameter->getType();
        const Place place{.root = parameter};
        const std::string name = text(place);
        if (const std::optional<unsigned> takes = ownedIf(type, ast)) {
          const OwnerState state = stateOf(taken, place);
          const bool gone = reads(value, *parameter);
          if ((*takes & result) != 0) {
            if (!gone && state.mayLeak() && said.insert(place).second)
              error(at, rule::OwnerLeak,
                    cat("returning ", returned, " while '", name,
                        "' may still own its block, which '",
                        ownedCondition(type, ast),
                        "' says that the function took"),
                    {},
                    cat("release '", name,
                        "' or store it in an owner before this, or return "
                        "what says that it was not taken"));
            continue;
          }
          if (gone || (state.bits & (StateMoved | StatePending)) != 0) {
            if (!said.insert(place).second)
              continue;
            error(at, rule::OwnerMoved,
                  cat("returning ", returned, " after '", name, "' ",
                      (state.bits & (StateHolds | StateNull)) != 0
                          ? "may have been "
                          : "was ",
                      gone ? "returned" : described(state.how, state.cause),
                      ", and '", ownedCondition(type, ast),
                      "' leaves it to the caller then"),
                  locationOf(state.cause),
                  cat("give '", name,
                      "' up only where the function returns what says so"));
            continue;
          }
          llvm::SmallVector<Place, 8> fields;
          partsOf(place, fields);
          for (const Place &field : fields)
            if (!said.contains(field) &&
                putThere(taken, field, *parameter, type, returned, at))
              said.insert(field);
          continue;
        }
        if (!type->isPointerType())
          continue;
        const std::optional<unsigned> leaves =
            ownedIf(type->getPointeeType(), ast);
        if (leaves && (*leaves & result) == 0 && !said.contains(place) &&
            putThere(taken, place.with(StepDeref), *parameter,
                     type->getPointeeType(), returned, at))
          said.insert(place);
      }
    });
  }

  /// `owner-leak`: `place`, below `parameter`, may hold a block that the
  /// function put there, where its declaration says that it leaves none.
  bool putThere(const Flow &flow, const Place &place,
                const clang::ParmVarDecl &parameter, clang::QualType stated,
                const char *returned, clang::SourceLocation at) {
    const auto known = flow.owners.find(place);
    if (nowhere(flow, place) || !stateOf(flow, place).mayLeak() ||
        (followed.contains(&parameter) &&
         (known == flow.owners.end() || known->second.untold)))
      return false;
    const std::string name = text(place);
    error(
        at, rule::OwnerLeak,
        cat("returning ", returned, " while '", name,
            "' may own a block, and with '", ownedCondition(stated, ast),
            "' the caller does not look for one then"),
        locationOf(known == flow.owners.end() ? nullptr : known->second.since),
        cat("release it and assign null ('",
            freeing(place, name, stateOf(flow, place)), " ", name,
            " = NULL;'), or store it only where the function succeeds"));
    return true;
  }

  [[nodiscard]] bool isDrops(clang::QualType type) const {
    return !type.isNull() && type->isPointerType() &&
           hasAnnotation(annotationsOf(type, ast), DropsAnnotation);
  }

  /// The local a call's result is assigned to (`d = realloc(p, n)`).
  [[nodiscard]] const clang::VarDecl *
  resultLocal(const clang::CallExpr &call) const {
    const clang::Stmt *parent = parents.getParentIgnoreParenCasts(&call);
    if (const auto *assign =
            llvm::dyn_cast_or_null<clang::BinaryOperator>(parent);
        assign != nullptr && assign->getOpcode() == clang::BO_Assign) {
      const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(
          assign->getLHS()->IgnoreParenImpCasts());
      return reference != nullptr
                 ? llvm::dyn_cast<clang::VarDecl>(reference->getDecl())
                 : nullptr;
    }
    if (const auto *declaration =
            llvm::dyn_cast_or_null<clang::DeclStmt>(parent);
        declaration != nullptr && declaration->isSingleDecl())
      return llvm::dyn_cast<clang::VarDecl>(declaration->getSingleDecl());
    return nullptr;
  }

  /// The arm of a `?:` for a test that is true or false.
  using Arm = std::pair<const clang::AbstractConditionalOperator *, bool>;

  /// The arm of a `?:` that `block` ends, if it ends one.
  [[nodiscard]] std::optional<Arm> armOf(const clang::CFGBlock &block) const {
    if (block.succ_size() != 1 || block.empty())
      return std::nullopt;
    const auto last = block.back().getAs<clang::CFGStmt>();
    const clang::Stmt *child = last ? last->getStmt() : nullptr;
    const clang::Stmt *parent =
        child == nullptr ? nullptr : parents.getParent(child);
    while (llvm::isa_and_nonnull<clang::ParenExpr, clang::CastExpr>(parent)) {
      child = parent;
      parent = parents.getParent(child);
    }
    const auto *either =
        llvm::dyn_cast_or_null<clang::ConditionalOperator>(parent);
    if (either == nullptr || either->getCond() == child)
      return std::nullopt;
    return Arm{either, either->getTrueExpr() == child};
  }

  /// Amendment 114: `x = c ? p : q;` is `if (c) x = p; else x = q;`: `take`
  /// is given each arm that may run and the flow there, and `flow` is what
  /// both leave. False for what is no such value, which it leaves alone.
  bool eachChoice(Flow &flow, const clang::Expr *source,
                  llvm::function_ref<void(Flow &, const clang::Expr *)> take) {
    const auto *either =
        llvm::dyn_cast<clang::AbstractConditionalOperator>(stripCasts(source));
    if (either == nullptr || classify(source).kind != Value::Kind::Conditional)
      return false;
    const auto *elvis =
        llvm::dyn_cast<clang::BinaryConditionalOperator>(either);
    const clang::Expr *test =
        elvis != nullptr ? elvis->getCommon() : either->getCond();
    const clang::Expr *whole =
        elvis != nullptr ? elvis->getCommon() : either->getTrueExpr();
    const bool was = infeasible;
    // (A test that changes something says nothing any more.)
    const bool says = !test->HasSideEffects(ast);
    Flow other = flow;
    const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(
        parents.getParentIgnoreParenCasts(either));
    const bool since =
        assign != nullptr && assign->getLHS()->HasSideEffects(ast);
    const auto runs = [&](Flow &at, const PathFacts &facts, bool truth) {
      // (What an arm did is known at its end: `c ? pair(a, b) : b`.)
      if (const Arm arm{either, truth}; !since && armEnds.contains(arm)) {
        const Flow &end = armFlow(arm, facts);
        if (!end.reached)
          return false;
        at = end;
        return true;
      }
      infeasible = false;
      if (says)
        refine(at, test, truth);
      return !std::exchange(infeasible, false);
    };
    const PathFacts facts = flow.facts;
    const bool one = runs(flow, facts, true);
    const bool two = runs(other, facts, false) || !one;
    const auto at = [&](Flow &each, const clang::Expr *arm) {
      here = &each;
      if (!eachChoice(each, arm, take))
        take(each, arm);
    };
    if (one)
      at(flow, whole);
    if (two)
      at(other, either->getFalseExpr());
    if (one && two)
      join(flow, other, absentOf(flow), absentOf(other),
           [&](const OwnerState &mine, const OwnerState &theirs) {
             alsoLeft[mine.cause][theirs.cause] = wholly(theirs);
           });
    else if (two)
      flow = std::move(other);
    here = &flow;
    infeasible = was;
    return true;
  }

  /// What `arm` leaves on the path that `facts` tells apart.
  Flow &armFlow(const Arm &arm, const PathFacts &facts) {
    std::vector<Flow> &ends = armFlows[arm];
    const auto found = llvm::find_if(
        ends, [&](const Flow &end) { return end.facts == facts; });
    if (found != ends.end())
      return *found;
    ends.emplace_back();
    ends.back().facts = facts;
    return ends.back();
  }

  /// `storeOwner`, of what each arm of `source` gives.
  void storeChoice(Flow &flow, const Located &destination,
                   const clang::Expr *target, const clang::Expr *source,
                   const clang::Stmt *by, bool drop) {
    if (!eachChoice(flow, source, [&](Flow &each, const clang::Expr *arm) {
          storeOwner(each, destination, target, arm, by, drop);
        }))
      storeOwner(flow, destination, target, source, by, drop);
  }

  /// Amendment 127: `call` returns a pointer that a member of what it points to
  /// is assigned through at once: `record(e)->text = t;`.
  [[nodiscard]] bool assignedThrough(const clang::CallExpr &call) const {
    if (!call.getType()->isPointerType() || returnsOwner(call) ||
        !call.getType()->getPointeeType()->isRecordType())
      return false;
    const clang::Stmt *at = &call;
    const clang::Stmt *parent = parents.getParent(at);
    bool member = false;
    while (llvm::isa_and_nonnull<clang::ParenExpr, clang::CastExpr,
                                 clang::MemberExpr>(parent)) {
      member = member || llvm::isa<clang::MemberExpr>(parent);
      at = parent;
      parent = parents.getParent(at);
    }
    const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(parent);
    return member && assign != nullptr &&
           assign->getOpcode() == clang::BO_Assign && assign->getLHS() == at;
  }

  /// The local that `call`'s result is taken to be given to, as `struct edit
  /// *n = record(e); n->text = t;` does.
  const clang::VarDecl *heldResult(const clang::CallExpr &call) {
    const auto [found, added] = resultLocals.try_emplace(&call, nullptr);
    if (added) {
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
      auto *context = const_cast<clang::FunctionDecl *>(&function);
      const clang::VarDecl *local = clang::VarDecl::Create(
          ast, context, call.getBeginLoc(), call.getBeginLoc(),
          &ast.Idents.get(cat(calleeName(call), "()")), call.getType(), nullptr,
          clang::SC_Auto);
      borrowLocals.insert(local);
      if (onPathExpr(&call))
        pathLocals.insert(local);
      resultLocals[&call] = local;
      return local;
    }
    return found->second;
  }

  /// `target` with such a call named as that local, or null.
  const clang::Expr *throughResult(const clang::Expr *target) {
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(target->IgnoreParens());
    if (member == nullptr)
      return nullptr;
    const clang::Expr *base = nullptr;
    if (!member->isArrow()) {
      base = throughResult(member->getBase());
    } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(
                   member->getBase()->IgnoreParenImpCasts());
               call != nullptr && assignedThrough(*call)) {
      base = loadOf(nameOf(*heldResult(*call)));
    }
    if (base == nullptr)
      return nullptr;
    const clang::Expr *&named = throughResults[member];
    if (named == nullptr) {
      named = clang::MemberExpr::CreateImplicit(
          // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
          ast, const_cast<clang::Expr *>(base), member->isArrow(),
          member->getMemberDecl(), member->getType(), member->getValueKind(),
          member->getObjectKind());
      spelledAs[llvm::cast<clang::MemberExpr>(named)] = member;
    }
    return named;
  }

  void handleAssign(Flow &flow, const clang::Expr *target,
                    const clang::Expr *source, const clang::Stmt *by) {
    if (const clang::Expr *named = throughResult(target)) {
      useBorrow(flow, placeOf(named).place.root, target);
      target = named;
    }
    Located destination = placeOf(target);
    if (destination.known && destination.place.path.empty())
      destination.owner = isOwnerVariable(*destination.place.root);
    // (`a[i] = a[i];` changes nothing: who borrows the block still does.)
    if (elementOf(target) != nullptr &&
        sameSlot(target, source->IgnoreParenCasts()))
      return;
    storeViews(flow, destination, source);
    if (destination.known && destination.place.path.empty()) {
      // (`head = head->next;` gives the block of `head` to who borrows it.)
      forgetFrom(flow, destination.place.root, /*below=*/destination.owner);
      startAgain(flow, destination.place.root);
      notePrior(flow, destination.place.root, source);
    }
    if (target->getType()->isRecordType()) {
      if (holdsOwners(target->getType()))
        assignRecord(flow, destination, target, source, by);
      return;
    }
    if (!destination.known) {
      if (const auto *member =
              llvm::dyn_cast<clang::MemberExpr>(target->IgnoreParens());
          isOwnerType(member != nullptr ? member->getMemberDecl()->getType()
                                        : target->getType()) &&
          classify(source).kind != Value::Kind::Null) {
        unknownStore(target);
        // (Whether the block is lost, or `free` is to come, is that error's.)
        if (const clang::VarDecl *local =
                variableOf(source->IgnoreParenCasts());
            local != nullptr && emit)
          explained.insert(local);
      }
      return;
    }
    if (destination.owner) {
      // (RFC 0058 amendment 23: the store is a link's.)
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(by);
          emit && summary == nullptr && assign != nullptr &&
          !destination.place.path.empty())
        unit.gives.push_back(assign);
      storeChoice(flow, destination, target, source, by, /*drop=*/true);
      if (destination.place.path.empty())
        loosen(flow, destination.place);
      return;
    }
    clearTagged(flow, destination, target);
    if (destination.place.path.empty() &&
        borrowLocals.contains(destination.place.root)) {
      if (const Value value = classify(source);
          value.kind == Value::Kind::OwnedCall) {
        error(value.call->getExprLoc(), rule::OwnerLeak,
              "'" + calleeName(*value.call) + "' returns an owner and '" +
                  text(target) +
                  "' is a borrow (it started as one): the block would have "
                  "no owner",
              {},
              "keep the block in an owner local of its own and point '" +
                  text(target) + "' at it");
        if (emit)
          lostBlocks.insert(destination.place.root);
      }
      BorrowState next = borrowOf(flow, source, *destination.place.root);
      // What was known of the owners below it was of what it pointed to.
      eraseBelow(flow, destination.place);
      flow.borrows[destination.place.root] = std::move(next);
      return;
    }
    const Value value = classify(source);
    if (value.kind == Value::Kind::OwnedCall)
      noOwner(*value.call, target);
    if (value.kind == Value::Kind::Load && value.place.owner &&
        value.place.named) {
      OwnerState &state = flow.owners[value.place.place];
      if (state.bits == 0)
        state = absent(flow, value.place.place);
      state.copied = by;
    }
  }

  /// RFC 0054 §3.4: a store of a tagged union's tag clears the union, a
  /// store of null into each of its owners: one that still owns its block
  /// would leak.
  /// (`changing`: the bits of the tag that the store may change.)
  void clearTagged(Flow &flow, const Located &destination,
                   const clang::Expr *target,
                   std::uint64_t changing = ~std::uint64_t{0}) {
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(target->IgnoreParenImpCasts());
    const auto *tag =
        member != nullptr
            ? llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl())
            : nullptr;
    if (tag == nullptr || !destination.named || destination.place.path.empty())
      return;
    Place base = destination.place;
    base.path.pop_back();
    llvm::SmallVector<Place, 8> places;
    for (const TaggedUnion &tagged : taggedBy(*tag))
      if ((tagged.mask & changing) != 0)
        ownerFields(tagged.field->getType(), base.with(stepOf(tagged.field)),
                    places, Members::Any);
    for (const Place &place : places) {
      // (Only an owner that the function stored: the flow does not follow the
      // tag, and one that a path released is the member of another tag on the
      // others.)
      if (const auto state = flow.owners.find(place);
          state != flow.owners.end() &&
          (state->second.since != nullptr || state->second.took != nullptr) &&
          (state->second.bits & ~StateNull) == StateHolds)
        dropCheck(flow, place, target,
                  "is cleared by the store of '" + tag->getNameAsString() +
                      "'");
      flow.owners[place] = OwnerState{.bits = StateNull};
      eraseBelow(flow, place);
    }
  }

  /// RFC 0054 amendment 26: the same for `v->kind |= FLAG;` and
  /// `v->kind &= ~FLAG;`, which change the bits of FLAG alone.
  void clearTagged(Flow &flow, const clang::BinaryOperator &assign) {
    const Located destination = placeOf(assign.getLHS());
    clang::Expr::EvalResult result;
    std::uint64_t changing = ~std::uint64_t{0};
    if ((assign.getOpcode() == clang::BO_OrAssign ||
         assign.getOpcode() == clang::BO_XorAssign ||
         assign.getOpcode() == clang::BO_AndAssign) &&
        assign.getRHS()->EvaluateAsInt(result, ast)) {
      changing = static_cast<std::uint64_t>(wordOf(result.Val.getInt()));
      if (assign.getOpcode() == clang::BO_AndAssign)
        changing = ~changing;
    }
    if (destination.known)
      clearTagged(flow, destination, assign.getLHS(), changing);
  }

  void noOwner(const clang::CallExpr &call, const clang::Expr *target) {
    const std::string name = text(target);
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(target->IgnoreParenImpCasts());
    error(call.getExprLoc(), rule::OwnerLeak,
          "'" + calleeName(call) + "' returns an owner and '" + name +
              "' is not one: the block would have no owner",
          {},
          (member != nullptr
               ? "declare the field '" +
                     member->getMemberDecl()->getName().str() +
                     "' WEAVEC_OWNED, or keep the result in a local owner and "
                     "store a reference to it"
               : std::string("keep the result in an owner, and store a "
                             "reference to it")) +
              "; if the block lives until the program ends, store "
              "'weavec_leak()' of it",
          ownedWant(target));
  }

  /// A struct that holds owners, assigned as a whole: the owners of its
  /// value move into it.
  void assignRecord(Flow &flow, const Located &destination,
                    const clang::Expr *target, const clang::Expr *source,
                    const clang::Stmt *by) {
    if (!destination.known) {
      unknownStore(target);
      return;
    }
    Taken taken;
    takeRecord(flow, source, Place{}, How::Stored, by, taken);
    if (!checkPath(destination, target, How::Replaced))
      return;
    if (!destination.named) {
      unsigned stored = StateNull;
      for (const auto &[path, state] : taken)
        stored |= state.bits & StateHolds;
      forget(flow, nullptr, regionOf(flow, destination), stored);
      return;
    }
    llvm::SmallVector<Place, 8> fields;
    ownerFields(target->getType(), destination.place, fields);
    for (const Place &field : fields)
      dropCheck(flow, field, target, "is assigned over");
    storeRecord(flow, destination, taken, by);
    if (destination.place.path.empty())
      flow.owners[destination.place].fresh = false;
  }

  /// An owner stored in a place the function cannot follow.
  void unknownStore(const clang::Expr *target) {
    error(target->getExprLoc(), rule::OwnerPath,
          "'" + text(target) +
              "' takes an owner, and this function does not know what owns it",
          {},
          "reach it from a parameter or a local through owners; a function "
          "that returns a pointer into its argument marks that parameter "
          "'WEAVEC_LIFETIMEBOUND'");
  }

  void handleDecl(Flow &flow, const clang::VarDecl &variable,
                  const clang::DeclStmt *by) {
    if (!variable.hasLocalStorage())
      return;
    Located located;
    located.known = true;
    located.named = true;
    located.place.root = &variable;
    located.type = variable.getType();
    located.owner = isOwnerVariable(variable);
    const clang::Expr *init = variable.getInit();
    startAgain(flow, &variable);
    notePrior(flow, &variable, init);
    if (viewLocals.contains(&variable)) {
      dropViews(flow, located.place);
      storeViews(flow, located, init);
    }
    if (located.owner) {
      flow.owners[located.place] = OwnerState{.bits = StateNull};
      flow.borrows.erase(&variable);
      eraseBelow(flow, located.place);
      if (init != nullptr) {
        storeChoice(flow, located, nameOf(variable), init, by, /*drop=*/false);
      }
      return;
    }
    if (borrowLocals.contains(&variable)) {
      flow.borrows[&variable] =
          init != nullptr ? borrowOf(flow, init, variable) : BorrowState{};
      return;
    }
    if (!holdsOwners(variable.getType()))
      return;
    eraseBelow(flow, located.place);
    if (searchKeys.contains(&variable)) {
      flow.owners[located.place] = OwnerState{.fresh = true};
      return;
    }
    if (!variable.getType()->isRecordType()) {
      // An array of owners, or of structs that hold them.
      if (const auto *list = llvm::dyn_cast_or_null<clang::InitListExpr>(
              init != nullptr ? init->IgnoreParens() : nullptr)) {
        Taken unused;
        takeList(flow, *list, Place{}, How::Stored, by, unused);
      }
      return;
    }
    OwnerState record;
    record.fresh =
        init == nullptr || llvm::isa<clang::InitListExpr>(init->IgnoreParens());
    flow.owners[located.place] = record;
    if (init == nullptr)
      return;
    Taken taken;
    takeRecord(flow, init, Place{}, How::Stored, by, taken);
    storeRecord(flow, located, taken, by);
  }

  /// The function's result, an owner, takes `value`.
  void returnOwner(Flow &flow, const clang::Expr *value,
                   const clang::ReturnStmt &ret) {
    if (takeShare(flow, value, &ret) != nullptr)
      return;
    const Value classified = classify(value);
    if (classified.kind == Value::Kind::Null ||
        classified.kind == Value::Kind::OwnedCall)
      return;
    if (classified.kind == Value::Kind::Load && classified.place.owner) {
      moveOut(flow, classified.place, stripCasts(value), How::Returned, &ret);
      return;
    }
    ownerSource(classified, value,
                "the result of '" + function.getName().str() + "'",
                {&function});
  }

  void handleReturn(Flow &flow, const clang::ReturnStmt &ret) {
    const clang::Expr *value = ret.getRetValue();
    if (value == nullptr)
      return;
    if (const clang::VarDecl *local = variableOf(value->IgnoreParenCasts());
        summary == nullptr ? conditions
                           : local != nullptr && isOwnerVariable(*local))
      beforeReturn.insert_or_assign(&ret, flow);
    summarizeReturn(flow, value);
    if (isOwnerType(function.getReturnType())) {
      if (!eachChoice(flow, value, [&](Flow &each, const clang::Expr *arm) {
            returnOwner(each, arm, ret);
          }))
        returnOwner(flow, value, ret);
      return;
    }
    // An owner returned where the result is not one: say so here, not
    // where the local's scope ends.
    if (const Value classified = classify(value);
        classified.kind == Value::Kind::Load && classified.place.owner &&
        classified.place.named && classified.place.place.path.empty() &&
        (stateOf(flow, classified.place.place).bits &
         (StateHolds | StatePending)) != 0) {
      error(value->getExprLoc(), rule::OwnerLeak,
            "'" + text(value) + "' owns a block and '" +
                function.getName().str() + "' does not return an owner",
            {},
            "declare the result 'WEAVEC_OWNED' (after its '*') if the caller "
            "releases it, or return a reference to something an owner keeps",
            returnWant(stateOf(flow, classified.place.place),
                       classified.place.place));
      OwnerState &state = flow.owners[classified.place.place];
      state.bits = StateNull;
      return;
    }
    if (value->getType()->isRecordType() && holdsOwners(value->getType())) {
      Taken unused;
      takeRecord(flow, value, Place{}, How::Returned, &ret, unused);
    }
  }

  /// A local's lifetime ends: what it owns must be gone.
  void endLifetime(Flow &flow, const clang::VarDecl &variable,
                   const clang::Stmt *trigger) {
    const bool returning = llvm::isa_and_nonnull<clang::ReturnStmt>(trigger);
    std::erase_if(flow.counted, [&](const auto &each) {
      const bool gone = mentions(each.second.object, variable);
      if (gone)
        nobodyTook(
            each.second,
            cat("before '", variable.getName().str(), "' goes out of scope"),
            nullptr);
      return gone;
    });
    clang::SourceLocation at;
    if (const auto *compound =
            llvm::dyn_cast_or_null<clang::CompoundStmt>(trigger))
      at = compound->getRBracLoc();
    else
      at = locationOf(trigger);
    if (at.isInvalid())
      at = variable.getLocation();
    const Place root{.root = &variable};
    llvm::SmallVector<Place, 8> places;
    const bool said = explained.contains(&variable);
    if (!said && isOwnerVariable(variable))
      places.push_back(root);
    else if (!said && variable.getType()->isRecordType())
      ownerFields(variable.getType(), root, places);
    for (const Place &place : places) {
      const OwnerState state = stateOf(flow, place);
      if (!state.mayLeak())
        continue;
      if (untested(state, place, at))
        continue;
      const std::string name = text(place);
      // (Amendment 75: a release would be of a block that may be taken.)
      if (state.givenTo != nullptr) {
        error(at, rule::OwnerLeak,
              cat(returning ? "returning while '" : "'", name,
                  returning ? "' may still own its block, which '"
                            : "' goes out of scope while it may still own its "
                              "block, which '",
                  calleeName(*state.givenTo), "' takes only with some results"),
              locationOf(state.givenTo),
              cat("test what '", calleeName(*state.givenTo),
                  "' returned, and release '", name,
                  "' where it says that the block was not taken"),
              Want{.kind = Want::Kind::Subject,
                   .declaration = &variable,
                   .subjects = {}});
        continue;
      }
      error(at, rule::OwnerLeak,
            cat(returning ? "returning while '" : "'", name,
                returning ? "' may still own its block"
                          : "' goes out of scope while it may still own its "
                            "block",
                heldWhen(place)),
            state.copied != nullptr ? locationOf(state.copied)
                                    : locationOf(state.since),
            state.copied != nullptr
                ? "'" + name +
                      "' was stored here where it is only a reference: declare "
                      "that place 'WEAVEC_OWNED' to move the block there"
                : "'" + name +
                      "' owns a block since here; release it, return it as a "
                      "'WEAVEC_OWNED' result, or store it in an owner before "
                      "this",
            lostWant(state, place, trigger));
    }
    for (auto it = flow.owners.begin(); it != flow.owners.end();)
      if (it->first.root == &variable)
        it = flow.owners.erase(it);
      else
        ++it;
    flow.borrows.erase(&variable);
    dropViews(flow, Place{.root = &variable});
    forgetFrom(flow, &variable);
    if (priors.contains(&variable))
      flow.nulls.erase(&variable);
    std::erase_if(flow.walks, [&](const auto &each) {
      return each.first.first == &variable ||
             each.second.head.root == &variable ||
             (each.first.second == &variable && !each.second.ended);
    });
    for (auto &[other, borrow] : flow.borrows)
      if (borrow.target && borrow.target->place.root == &variable)
        borrow.target.reset();
  }

  /// Amendment 70: what the function did with the block of `parameter`, which
  /// it took out of the place that owned it, where it returns.
  void summarizeUnlink(const Flow &flow, const clang::ParmVarDecl &parameter,
                       const OwnerState &state) {
    using Unlink = OwnerSummary::Unlink;
    // (`if (!n) return;`)
    if (state.bits == StateNull || flow.nulls.contains(&parameter))
      return;
    Unlink::End end = Unlink::End::Left;
    if ((state.bits & (StateMoved | StatePending)) != 0) {
      const bool lentOn = state.how == How::Lent;
      end = state.how == How::Returned || lentOn ? Unlink::End::Returned
                                                 : Unlink::End::Gone;
      if (lentOn && (state.bits & StateHolds) != 0)
        summary->unlinks[parameter.getFunctionScopeIndex()].stays = true;
    }
    const auto [found, added] = summary->unlinks.try_emplace(
        parameter.getFunctionScopeIndex(), Unlink{.end = end, .owners = {}});
    Unlink &mine = found->second;
    mine.end = std::max(mine.end, end);
    if (end != Unlink::End::Left)
      return;
    const Place whole{.root = &parameter};
    llvm::SmallVector<Place, 8> fields;
    ownerFields(parameter.getType()->getPointeeType(), whole.with(StepDeref),
                fields);
    for (const Place &field : fields)
      mine.owners[{field.path.begin(), field.path.end()}] |=
          stateOf(flow, field).bits;
  }

  /// At an edge into the exit: the parameters (§3, `owner-leak` and
  /// `owner-moved`).
  void exitChecks(const Flow &flow, clang::SourceLocation at,
                  const clang::ReturnStmt *ret, bool summarized) {
    const clang::Expr *value = ret == nullptr ? nullptr : ret->getRetValue();
    exitCounted(flow, at);
    // (An owner that is returned is gone at the edge, and says nothing of
    // which result it was.)
    if (summary != nullptr && !summarized) {
      const auto before = beforeReturn.find(ret);
      summarizeOutcome(before == beforeReturn.end() ? flow : before->second,
                       value);
    }
    if (summary != nullptr)
      for (const clang::ParmVarDecl *parameter : function.parameters()) {
        llvm::SmallVector<Place, 8> fields;
        if (parameter->getType()->isPointerType())
          ownerFields(parameter->getType()->getPointeeType(),
                      Place{.root = parameter}.with(StepDeref), fields,
                      Members::Any);
        if (!llvm::all_of(fields, [&](const Place &field) {
              return nowhere(flow, field) || (stateOf(flow, field).bits &
                                              (StateHolds | StatePending)) == 0;
            }))
          summary->keeps.insert(parameter->getFunctionScopeIndex());
      }
    for (const clang::ParmVarDecl *parameter : function.parameters()) {
      const Place root{.root = parameter};
      if (const auto found = flow.owners.find(root);
          summary != nullptr && unlinked.contains(parameter) &&
          found != flow.owners.end()) {
        summarizeUnlink(flow, *parameter, found->second);
      } else if (summary != nullptr && unlinked.contains(parameter) &&
                 !flow.nulls.contains(parameter)) {
        summary->unlinks[parameter->getFunctionScopeIndex()].stays = true;
      }
      const bool leaves =
          summary == nullptr && unlinked.contains(parameter) &&
          leavesToCaller(&function, parameter->getFunctionScopeIndex());
      llvm::SmallVector<Place, 8> places;
      if (isOwnerType(parameter->getType()) ||
          (unlinked.contains(parameter) && flow.owners.contains(root) &&
           !leaves))
        places.push_back(root);
      else if (parameter->getType()->isRecordType() &&
               !lentRecords.contains(parameter))
        ownerFields(parameter->getType(), root, places);
      const unsigned index = parameter->getFunctionScopeIndex();
      for (const Place &place : places) {
        const OwnerState state = stateOf(flow, place);
        if (!state.mayLeak() ||
            (place == root && ownedIf(parameter->getType(), ast)) ||
            (summary == nullptr && place == root &&
             leavesWith(&function, index) != 0) ||
            untested(state, place, at))
          continue;
        const std::string name = text(place);
        const char *left = "";
        std::optional<Want> given;
        if (unlinked.contains(parameter)) {
          left = "; if every path takes it out, a 'static' function may leave "
                 "it to its callers";
        } else if (summary == nullptr && place == root &&
                   leavesWith(summaryOf(&function), index) != 0) {
          left = "; or say with 'WEAVEC_OWNED_IF' with which results the "
                 "function takes it";
          given = conditionWant(
              *parameter,
              lostWant(state, place,
                       ret != nullptr ? static_cast<const clang::Stmt *>(ret)
                                      : function.getBody()));
        }
        if (!given && onlyLent(parameter))
          given = lentWant(parameter);
        if (!given)
          given =
              lostWant(state, place,
                       ret != nullptr ? static_cast<const clang::Stmt *>(ret)
                                      : function.getBody());
        error(at, rule::OwnerLeak,
              cat("returning while '", name, "' may still own its block",
                  heldWhen(place)),
              {},
              "release '" + name +
                  "', return it as a 'WEAVEC_OWNED' result, or store it in an "
                  "owner before this" +
                  left,
              std::move(given));
      }
      // A WEAVEC_DROPS parameter's owners are all null when it returns.
      if (!isDrops(parameter->getType()))
        continue;
      llvm::SmallVector<Place, 8> dropped;
      ownerFields(parameter->getType()->getPointeeType(), root.with(StepDeref),
                  dropped);
      for (const Place &place : dropped) {
        // (`if (!v) return;`: a null pointer has nothing to leave.)
        if (nowhere(flow, place))
          continue;
        const OwnerState state = stateOf(flow, place);
        if (!state.mayLeak())
          continue;
        const std::string name = text(place);
        error(at, rule::OwnerLeak,
              cat("returning while '", name, "' may still own its block, and '",
                  parameter->getName().str(), "' is WEAVEC_DROPS"),
              {},
              cat("release '", name, "' and assign it null ('",
                  freeing(place, name, state), " ", name,
                  " = NULL;') before this"),
              leakWant(state, place));
      }
    }
    for (const auto &[place, state] : flow.owners) {
      // (What a struct passed by value holds goes with the parameter.)
      if (!llvm::is_contained(place.path, StepDeref) ||
          (state.bits & StateMoved) == 0 ||
          !llvm::isa<clang::ParmVarDecl>(place.root))
        continue;
      if (const auto found = flow.owners.find(Place{.root = place.root});
          found != flow.owners.end() &&
          ((found->second.bits & StateMoved) != 0 ||
           unlinked.contains(place.root)))
        continue;
      if (releasedAbove(flow, place, Place{.root = place.root}))
        continue;
      const std::string name = text(place);
      error(at, rule::OwnerMoved,
            "'" + name + "' is left moved when '" + function.getName().str() +
                "' returns",
            locationOf(state.cause),
            "it was " + described(state.how, state.cause) +
                " here; assign it before returning: '" +
                assignmentAfter(place, state.cause),
            leftWant(place, state));
    }
  }

  //===--------------------------------------------------------------------===//
  // Branches
  //===--------------------------------------------------------------------===//

  void refine(Flow &flow, const clang::Expr *condition, bool truth) {
    here = &flow;
    if (const auto removed = removedTests.find(condition);
        removed != removedTests.end() && removed->second.first == truth) {
      const Place local{.root = removed->second.second};
      if (local.root->getType()->isRecordType()) {
        llvm::SmallVector<Place, 8> fields;
        ownerFields(local.root->getType(), local, fields, Members::Any);
        for (const Place &field : fields)
          flow.owners[field] = OwnerState{.bits = StateNull};
      } else {
        flow.owners[local] = OwnerState{.bits = StateNull};
        flow.borrows.erase(local.root);
      }
    }
    refineOutcome(flow, condition, truth);
    const clang::Expr *e = condition->IgnoreParens();
    while (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e)) {
      if (cast->getCastKind() == clang::CK_LValueToRValue)
        break;
      e = cast->getSubExpr()->IgnoreParens();
    }
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
        unary != nullptr && unary->getOpcode() == clang::UO_LNot) {
      refine(flow, unary->getSubExpr(), !truth);
      return;
    }
    refineTag(flow, *e, truth);
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      if (const auto same = equalities.find(binary);
          same != equalities.end() &&
          (binary->getOpcode() == clang::BO_EQ) == truth)
        refineSame(flow, *binary, same->second);
      if (binary->getOpcode() == clang::BO_Assign) {
        refinePlace(flow, binary->getLHS(), truth);
        return;
      }
      if (binary->getOpcode() != clang::BO_EQ &&
          binary->getOpcode() != clang::BO_NE)
        return;
      const auto isNull = [&](const clang::Expr *side) {
        return side->isNullPointerConstant(
                   ast, clang::Expr::NPC_ValueDependentIsNotNull) !=
               clang::Expr::NPCK_NotNull;
      };
      // Amendment 54: `p == MAP_FAILED`, a number made a pointer: no block is
      // there. (It is not null, and one that is another may be.)
      const auto isNumber = [&](const clang::Expr *side) {
        const auto *cast =
            llvm::dyn_cast<clang::CastExpr>(side->IgnoreParenImpCasts());
        return cast != nullptr &&
               cast->getCastKind() == clang::CK_IntegralToPointer &&
               cast->getSubExpr()->isIntegerConstantExpr(ast);
      };
      if (const bool right = isNumber(binary->getRHS());
          (right || isNumber(binary->getLHS())) && !isNull(binary->getRHS()) &&
          !isNull(binary->getLHS())) {
        if ((binary->getOpcode() == clang::BO_EQ) == truth)
          holdsNone(flow, right ? binary->getLHS() : binary->getRHS());
        return;
      }
      // Amendment 92: `p != small`.
      for (const auto &[side, against] :
           {std::pair{binary->getLHS(), binary->getRHS()},
            std::pair{binary->getRHS(), binary->getLHS()}}) {
        const clang::VarDecl *local = variableOf(side->IgnoreParenCasts());
        const auto inside = insideLocals.find(local);
        if (local == nullptr || inside == insideLocals.end() ||
            arrayAt(against) != inside->second)
          continue;
        OwnerState &state = flow.owners[Place{.root = local}];
        const bool same = (binary->getOpcode() == clang::BO_EQ) == truth;
        state.bits &= same ? StateInside : ~StateInside;
        infeasible = infeasible || state.bits == 0;
        return;
      }
      const bool equal = (binary->getOpcode() == clang::BO_EQ) == truth;
      refineFirst(flow, binary->getLHS(), binary->getRHS(), equal);
      refineFirst(flow, binary->getRHS(), binary->getLHS(), equal);
      const clang::Expr *other = nullptr;
      if (isNull(binary->getRHS()))
        other = binary->getLHS();
      else if (isNull(binary->getLHS()))
        other = binary->getRHS();
      if (other == nullptr || !other->getType()->isPointerType())
        return;
      const bool nonNull = (binary->getOpcode() == clang::BO_NE) == truth;
      refine(flow, other, nonNull);
      return;
    }
    if (!e->getType()->isPointerType())
      return;
    if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e))
      refinePlace(flow, cast->getSubExpr(), truth);
  }

  /// Amendment 130: `children[i] == n` holds: `n` borrows the block of that
  /// place from here on, as after `n = children[i];`.
  void refineSame(Flow &flow, const clang::BinaryOperator &by,
                  const Compared &same) {
    const auto state = flow.owners.find(Place{.root = same.node});
    if (state != flow.owners.end() && !lent(same.node))
      return;
    Located node = placeOf(same.named->IgnoreParenImpCasts());
    if (!node.named)
      return;
    lendLocal(flow, node, classify(same.slot), same.named, same.slot, &by,
              /*drop=*/false);
  }

  /// RFC 0054 amendment 27: `v->kind == TEXT`, `v->type & REFERENCE`: a member
  /// of a union that is for none of the values that the tag may have here holds
  /// no block.
  void refineTag(Flow &flow, const clang::Expr &condition, bool truth) {
    if (const std::optional<TagTest> test = tagTest(condition, ast))
      refineTag(flow, *test, [&](std::uint64_t value, std::uint64_t mask) {
        return test->allows(value, mask, truth);
      });
  }
  /// The same along the edge of a `switch` to `label`, a `case`, or with null
  /// to its `default`, or past it.
  void refineSwitch(Flow &flow, const clang::SwitchStmt &on,
                    const clang::CaseStmt *label) {
    const std::optional<TagTest> test = tagTest(*on.getCond(), ast);
    if (!test)
      return;
    const auto known = [&](const clang::Expr *e) {
      clang::Expr::EvalResult result;
      return e->EvaluateAsInt(result, ast) &&
                     result.Val.getInt().getSignificantBits() <= 63
                 ? std::optional(wordOf(result.Val.getInt()))
                 : std::nullopt;
    };
    // Whether one of the values of `each` may be, or is always, the tag.
    const auto matches = [&](const clang::CaseStmt &each, std::uint64_t value,
                             std::uint64_t mask, bool always) {
      const std::optional<std::int64_t> from = known(each.getLHS());
      const std::optional<std::int64_t> to =
          each.getRHS() == nullptr ? from : known(each.getRHS());
      if (!from || !to || *to < *from || *to - *from > 256)
        return !always;
      const std::uint64_t width = ast.getTypeSize(test->member->getType());
      const std::uint64_t full =
          width >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << width) - 1;
      TagTest equal = *test;
      equal.equal = true;
      for (std::int64_t at = *from; at <= *to; ++at) {
        equal.value = static_cast<std::uint64_t>(at) & full;
        if (always ? !equal.allows(value, mask, false)
                   : equal.allows(value, mask, true))
          return true;
      }
      return false;
    };
    refineTag(flow, *test, [&](std::uint64_t value, std::uint64_t mask) {
      if (label != nullptr)
        return matches(*label, value, mask, false);
      for (const clang::SwitchCase *each = on.getSwitchCaseList();
           each != nullptr; each = each->getNextSwitchCase())
        if (const auto *one = llvm::dyn_cast<clang::CaseStmt>(each);
            one != nullptr && matches(*one, value, mask, true))
          return false;
      return true;
    });
  }
  void
  refineTag(Flow &flow, const TagTest &test,
            llvm::function_ref<bool(std::uint64_t, std::uint64_t)> allows) {
    const Located tag = placeOf(test.member);
    if (!tag.known || !tag.named || tag.place.path.empty())
      return;
    Place base = tag.place;
    base.path.pop_back();
    for (const TaggedUnion &tagged :
         taggedBy(*llvm::cast<clang::FieldDecl>(test.member->getMemberDecl())))
      for (const auto &[member, values] : tagged.when) {
        if (llvm::any_of(values, [&](std::uint64_t value) {
              return allows(value, tagged.mask);
            }))
          continue;
        const Place at = base.with(stepOf(tagged.field)).with(stepOf(member));
        llvm::SmallVector<Place, 4> owners;
        if (isOwnerType(member->getType()))
          owners.push_back(at);
        else
          ownerFields(member->getType(), at, owners, Members::Any);
        for (const Place &owner : owners) {
          noneCounted(flow, owner);
          const OwnerState state = stateOf(flow, owner);
          if ((state.bits & (StateMoved | StatePending)) != 0)
            continue;
          flow.owners[owner] = OwnerState{.bits = StateNull};
          eraseBelow(flow, owner);
        }
      }
  }

  /// The owner that `value` loads holds what is no block's address.
  void holdsNone(Flow &flow, const clang::Expr *value) const {
    const Value loaded = classify(value);
    if (loaded.kind != Value::Kind::Load || !loaded.place.named ||
        !loaded.place.owner)
      return;
    OwnerState state = stateOf(flow, loaded.place.place);
    if ((state.bits & (StateMoved | StatePending)) != 0)
      return;
    state.bits = 0;
    flow.owners[loaded.place.place] = state;
    eraseBelow(flow, loaded.place.place);
  }

  /// Amendment 115: `local` owns a block: the locals that do not beside it
  /// have none.
  void ownsAlone(Flow &flow, const clang::VarDecl *local) const {
    for (const auto &[one, other] : flow.either) {
      if (one != local && other != local)
        continue;
      const Place place{.root = one == local ? other : one};
      OwnerState state = stateOf(flow, place);
      if ((state.bits & StateHolds) == 0)
        continue;
      state.bits &= ~unsigned{StateHolds};
      if (state.bits == 0)
        state.bits = StateNull;
      flow.owners[place] = state;
      if (state.bits == StateNull)
        eraseBelow(flow, place);
    }
  }

  /// `local` is given another value.
  static void forgetEither(Flow &flow, const clang::VarDecl *local) {
    std::erase_if(flow.either, [&](const auto &pair) {
      return pair.first == local || pair.second == local;
    });
  }

  /// Something that may give each local whose address is known, and each
  /// global, another value.
  void forgetKnown(Flow &flow) const {
    const auto known = [&](const clang::VarDecl *local) {
      return !local->hasLocalStorage() || addressed.contains(local);
    };
    std::erase_if(flow.either, [&](const auto &pair) {
      return known(pair.first) || known(pair.second);
    });
  }

  /// Amendment 123: whether `call`, of a library function, changes no member of
  /// a struct: `strlen(p->name)`, `free(p)`.
  [[nodiscard]] bool leavesMembers(const clang::CallExpr &call) const {
    return rowOf(call).entry != nullptr &&
           llvm::all_of(llvm::seq(call.getNumArgs()), [&](unsigned i) {
             const clang::QualType type =
                 call.getArg(i)->IgnoreParenCasts()->getType();
             return !type->isFunctionPointerType() && !type->isFunctionType() &&
                    (!type->isPointerType() ||
                     type->getPointeeType().isConstQualified() ||
                     effectOf(call, i) == Effect::Release);
           });
  }

  /// Whether `call` is of a library function that is given nothing that leads
  /// to an owner, and no function: `calloc(1, sizeof *n)`, `strlen(n->name)`.
  [[nodiscard]] bool sparesOwners(const clang::CallExpr &call) const {
    return rowOf(call).entry != nullptr &&
           llvm::none_of(call.arguments(), [&](const clang::Expr *argument) {
             const clang::QualType type =
                 argument->IgnoreParenCasts()->getType();
             return type->isFunctionPointerType() || type->isFunctionType() ||
                    type->isVoidPointerType() ||
                    (type->isPointerType() && owns(type->getPointeeType())) ||
                    (type->isArrayType() && owns(type));
           });
  }

  /// Whether `assign`, to memory, stores no block in an owner.
  [[nodiscard]] bool givesNoBlock(const clang::BinaryOperator &assign) const {
    const clang::Expr *to = assign.getLHS()->IgnoreParens();
    const clang::QualType type = to->getType();
    return !type->isRecordType() &&
           (!type->isPointerType() ||
            (llvm::isa<clang::MemberExpr>(to) && !isOwnerType(type)) ||
            classify(assign.getRHS()).kind == Value::Kind::Null);
  }

  /// Amendment 116: `local` was given another value.
  static void forgetHolder(Flow &flow, const clang::VarDecl *local) {
    std::erase_if(flow.holders, [&](const auto &each) {
      return each.first == local || each.second == local;
    });
  }

  /// The local `t` of `target`, `t->next` or `*t`, to whose object the block
  /// of `giver` is given, where it points to nothing of that block.
  [[nodiscard]] const clang::VarDecl *
  holderOf(const Flow &flow, const clang::Expr *target,
           const clang::VarDecl *giver,
           llvm::ArrayRef<Anchored> followers) const {
    const clang::Expr *e = target->IgnoreParens();
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(e);
    while (member != nullptr && !member->isArrow()) {
      e = member->getBase()->IgnoreParens();
      member = llvm::dyn_cast<clang::MemberExpr>(e);
    }
    const auto *deref = llvm::dyn_cast<clang::UnaryOperator>(e);
    const clang::Expr *pointer = nullptr;
    if (member != nullptr)
      pointer = member->getBase();
    else if (deref != nullptr && deref->getOpcode() == clang::UO_Deref)
      pointer = deref->getSubExpr();
    if (pointer == nullptr)
      return nullptr;
    const clang::VarDecl *holder = variableOf(pointer->IgnoreParenImpCasts());
    if (holder == nullptr)
      return nullptr;
    const auto borrow = flow.borrows.find(holder);
    if (borrow == flow.borrows.end() || holder == giver ||
        !holder->hasLocalStorage() || addressed.contains(holder) ||
        addressed.contains(giver) || borrow->second.ended ||
        llvm::is_contained(borrow->second.roots, giver) ||
        llvm::any_of(
            borrow->second.anchors,
            [&](const Anchor &anchor) { return anchor.place.root == giver; }) ||
        llvm::any_of(followers, [&](const Anchored &follower) {
          return follower.variable == holder;
        }))
      return nullptr;
    return holder;
  }

  void refinePlace(Flow &flow, const clang::Expr *lvalue, bool nonNull) {
    refineCounted(flow, lvalue, nonNull);
    const Located located = placeOf(lvalue);
    if (!located.known || !located.named)
      return;
    if (located.place.path.empty() && priors.contains(located.place.root) &&
        !addressed.contains(located.place.root)) {
      if (nonNull && flow.nulls.contains(located.place.root))
        infeasible = true;
      if (!nonNull) {
        flow.nulls.insert(located.place.root);
        refineWalks(flow);
      }
    }
    // Amendment 34: one that borrows, and is null, owns nothing; nor does the
    // place it was read from, if that still holds what was read there.
    if (!nonNull && located.place.path.empty() &&
        ownerLocals.contains(located.place.root) && lent(located.place.root)) {
      const BorrowState &borrow = flow.borrows[located.place.root];
      if (borrow.slot && !borrow.given && !borrow.partly &&
          borrow.slot->place.root != nullptr &&
          !llvm::is_contained(borrow.slot->place.path, StepIndex)) {
        const Place from = borrow.slot->place;
        OwnerState state = stateOf(flow, from);
        if ((state.bits & (StateMoved | StatePending)) == 0) {
          state.bits = StateNull;
          flow.owners[from] = state;
          eraseBelow(flow, from);
        }
      }
      flow.owners[located.place].bits = StateNull;
    }
    // Amendment 121: nor does one that it is a copy of.
    if (const auto copy = flow.copies.find(located.place.root);
        located.place.path.empty() && copy != flow.copies.end()) {
      const Place from = copy->second;
      OwnerState state = stateOf(flow, from);
      if ((state.bits & (StateMoved | StatePending | StateInside)) == 0) {
        if ((nonNull && state.bits == StateNull) ||
            (!nonNull && state.bits == StateHolds))
          infeasible = true;
        state.bits = nonNull ? StateHolds : StateNull;
        flow.owners[from] = state;
        if (!nonNull)
          eraseBelow(flow, from);
      }
    }
    // Amendment 126: nor does an owner that is a copy of it: `node = p` gave
    // `node` the block of `p`.
    if (!nonNull && located.place.path.empty() &&
        isOwnerVariable(*located.place.root))
      for (const auto &[copy, from] : flow.copies)
        if (from == located.place && isOwnerVariable(*copy)) {
          OwnerState &state = flow.owners[Place{.root = copy}];
          if ((state.bits & (StateMoved | StatePending)) == 0) {
            state.bits = StateNull;
            eraseBelow(flow, Place{.root = copy});
          }
        }
    // (One that is not null is lent what the paths that gave it a value did.)
    if (nonNull && located.place.path.empty())
      if (const auto borrow = flow.borrows.find(located.place.root);
          borrow != flow.borrows.end())
        borrow->second.partly = false;
    // A parameter the body never assigns stays as the test found it.
    if (!located.owner && located.place.path.empty() &&
        llvm::isa<clang::ParmVarDecl>(located.place.root) &&
        !reassigned.contains(located.place.root) &&
        !addressed.contains(located.place.root)) {
      if (nonNull && flow.nulls.contains(located.place.root))
        infeasible = true;
      if (!nonNull) {
        flow.nulls.insert(located.place.root);
        eraseBelow(flow, located.place);
      }
    }
    if (located.owner) {
      OwnerState state = stateOf(flow, located.place);
      if ((state.bits & (StateMoved | StatePending)) == 0) {
        // A test the state already decides the other way: the edge is
        // never taken.
        const unsigned inside = state.bits & StateInside;
        if ((nonNull && state.bits == StateNull) ||
            (!nonNull && state.bits != 0 && (state.bits & StateNull) == 0))
          infeasible = true;
        if (!nonNull)
          state.bits = StateNull;
        else if (state.bits != inside || inside == 0)
          state.bits = StateHolds | inside;
        flow.owners[located.place] = state;
        if (nonNull && inside == 0 && located.place.path.empty())
          ownsAlone(flow, located.place.root);
        if (!nonNull)
          eraseBelow(flow, located.place);
        // What it was moved from held null too.
        if (!nonNull && state.from)
          if (const auto found = flow.owners.find(*state.from);
              found != flow.owners.end() && found->second.cause == state.took &&
              (found->second.bits & StateMoved) != 0)
            found->second.bits =
                (found->second.bits & ~unsigned{StateMoved}) | StateNull;
      }
    }
    if (!located.place.path.empty())
      return;
    // `realloc`'s result tested: its argument was released or not.
    for (auto &[place, state] : flow.owners)
      if ((state.bits & StatePending) != 0 &&
          state.pending == located.place.root) {
        state.bits = nonNull ? StateMoved : StateHolds;
        state.pending = nullptr;
        // (Amendment 74: as it was, if it failed.)
        state.untold = state.untold && !nonNull;
        if (nonNull)
          state.how = How::Realloc;
      }
  }

  //===--------------------------------------------------------------------===//
  // The dataflow
  //===--------------------------------------------------------------------===//

  /// The state of a place that `flow`, at the end of a path, has not
  /// recorded.
  [[nodiscard]] std::function<OwnerState(const Place &)>
  absentOf(const Flow &flow) const {
    return [this, &flow](const Place &place) {
      // Memory a path does not have says nothing of its state.
      return nowhere(flow, place) ? OwnerState{.fresh = true}
                                  : absent(flow, place);
    };
  }

  void transferBlock(const clang::CFGBlock &block, Flow &flow) {
    for (const clang::CFGElement &element : block) {
      if (const auto statement = element.getAs<clang::CFGStmt>()) {
        transfer(flow, statement->getStmt());
        if (paths != nullptr)
          paths->change(flow.facts, *statement->getStmt());
        continue;
      }
      if (const auto lifetime = element.getAs<clang::CFGLifetimeEnds>()) {
        endLifetime(flow, *lifetime->getVarDecl(), lifetime->getTriggerStmt());
        if (paths != nullptr)
          paths->forget(flow.facts, lifetime->getVarDecl());
      }
    }
  }

  [[nodiscard]] Flow entryFlow() const {
    Flow flow;
    flow.reached = true;
    for (const clang::ParmVarDecl *parameter : function.parameters())
      if (isOwnerType(parameter->getType()))
        flow.owners[Place{.root = parameter}] =
            OwnerState{.bits = StateHolds | StateNull};
      else if (lentRecords.contains(parameter))
        flow.owners[Place{.root = parameter}] = OwnerState{.fresh = true};
    // A reassigned parameter starts as the caller's pointer.
    for (const clang::VarDecl *parameter : reassigned)
      flow.borrows[parameter].roots.push_back(parameter);
    return flow;
  }

  /// The flow along an edge: the branch's condition refines it.
  [[nodiscard]] Flow along(const clang::CFGBlock &block, const Flow &out,
                           unsigned successor) {
    Flow flow = out;
    const clang::Stmt *terminator = block.getTerminatorStmt();
    if (const auto *on =
            llvm::dyn_cast_or_null<clang::SwitchStmt>(terminator)) {
      // (The last is the `default`'s, or what follows the switch.)
      const auto *next =
          std::next(block.succ_begin(), successor)->getReachableBlock();
      const auto *label =
          successor + 1 == block.succ_size() || next == nullptr
              ? nullptr
              : llvm::dyn_cast_or_null<clang::CaseStmt>(next->getLabel());
      if (label != nullptr || successor + 1 == block.succ_size())
        refineSwitch(flow, *on, label);
      return flow;
    }
    if (block.succ_size() != 2 || terminator == nullptr)
      return flow;
    infeasible = false;
    if (const clang::Expr *condition = block.getLastCondition()) {
      refine(flow, condition, successor == 0);
      if (paths != nullptr &&
          !paths->decide(flow.facts, *condition, successor == 0))
        infeasible = true;
    }
    here = nullptr;
    if (infeasible)
      flow.reached = false;
    return flow;
  }

  /// Amendment 107: an edge of the graph, and the flow along it.
  struct Edge {
    const clang::CFGBlock *from = nullptr;
    unsigned successor = 0;
    Flow flow;
  };
  [[nodiscard]] std::vector<Edge> edgesInto(const clang::CFGBlock &block) {
    std::vector<Edge> edges;
    llvm::SmallPtrSet<const clang::CFGBlock *, 4> seen;
    for (const clang::CFGBlock::AdjacentBlock &adjacent : block.preds()) {
      const clang::CFGBlock *from = adjacent.getReachableBlock();
      if (from == nullptr || !seen.insert(from).second ||
          !(*solved)[from->getBlockID()].reached)
        continue;
      Flow out = (*solved)[from->getBlockID()];
      transferBlock(*from, out);
      for (const auto &[index, next] : llvm::enumerate(from->succs()))
        if (next.getReachableBlock() == &block)
          if (Flow edge = along(*from, out, static_cast<unsigned>(index));
              edge.reached)
            edges.push_back({.from = from,
                             .successor = static_cast<unsigned>(index),
                             .flow = std::move(edge)});
    }
    return edges;
  }

  /// Amendment 107: `, when 'p' is null`: the last test on the way to here
  /// that decides whether `place` still owns its block, which it does on some
  /// path and not on another. Empty if none does.
  [[nodiscard]] std::string heldWhen(const Place &place) {
    if (!emit || summary != nullptr || solved == nullptr || atBlock == nullptr)
      return {};
    // (The blocks before are gone through again, as `solve` did.)
    const llvm::SaveAndRestore<bool> quiet(emit, false);
    const llvm::SaveAndRestore restoredHere(here, here);
    const llvm::SaveAndRestore restoredReturns(beforeReturn, beforeReturn);
    const auto holds = [&](const Flow &flow) {
      return (stateOf(flow, place).bits & StateHolds) != 0;
    };
    const auto moved = [&](const Flow &flow) {
      return (stateOf(flow, place).bits & (StateMoved | StatePending)) != 0;
    };
    const clang::CFGBlock *block = atBlock;
    llvm::SmallPtrSet<const clang::CFGBlock *, 8> seen;
    bool apart = false;
    while (seen.insert(block).second) {
      const std::vector<Edge> edges = edgesInto(*block);
      const Edge *next = nullptr;
      for (const Edge &edge : edges)
        if (holds(edge.flow) && (next == nullptr || !moved(edge.flow)))
          next = &edge;
      if (next == nullptr)
        return {};
      apart = apart ||
              (!moved(next->flow) && llvm::any_of(edges, [&](const Edge &edge) {
                return moved(edge.flow);
              }));
      const clang::Expr *condition = next->from->succ_size() == 2
                                         ? next->from->getLastCondition()
                                         : nullptr;
      if (apart && condition != nullptr &&
          !llvm::isa_and_nonnull<clang::SwitchStmt>(
              next->from->getTerminatorStmt()))
        return whether(*condition, next->successor == 0);
      block = next->from;
    }
    return {};
  }
  /// `, when 'p' is null`.
  [[nodiscard]] std::string whether(const clang::Expr &condition,
                                    bool truth) const {
    const clang::Expr *tested = condition.IgnoreParenImpCasts();
    while (const auto *negated = llvm::dyn_cast<clang::UnaryOperator>(tested)) {
      if (negated->getOpcode() != clang::UO_LNot)
        break;
      tested = negated->getSubExpr()->IgnoreParenImpCasts();
      truth = !truth;
    }
    if (tested->getBeginLoc().isMacroID() || tested->getEndLoc().isMacroID())
      return {};
    const std::string name = text(tested);
    if (name.empty() || name.size() > 60 ||
        name.find('\n') != std::string::npos)
      return {};
    const char *is = truth ? "' is true" : "' is false";
    if (tested->getType()->isPointerType())
      is = truth ? "' is not null" : "' is null";
    else if (tested->getType()->isIntegerType() &&
             !tested->isKnownToHaveBooleanValue())
      is = truth ? "' is not 0" : "' is 0";
    return cat(", when '", name, is);
  }

  /// Reports what is wrong in `block`, which `flow` reaches.
  void reportBlock(const clang::CFGBlock &block, Flow flow,
                   const std::vector<Flow> &in) {
    const clang::CFGBlock &exit = graph->getExit();
    atBlock = &block;
    transferBlock(block, flow);
    unsigned toExit = 0;
    bool exits = false;
    for (const clang::CFGBlock::AdjacentBlock &adjacent : block.succs()) {
      if (adjacent.getReachableBlock() == &exit) {
        exits = true;
        break;
      }
      ++toExit;
    }
    if (!exits || block.hasNoReturnElement() || &block == &exit)
      return;
    // A loop's test that leaves the function refines what it tested.
    flow = along(block, flow, toExit);
    if (!flow.reached)
      return;
    clang::SourceLocation at;
    const clang::ReturnStmt *last = nullptr;
    for (const clang::CFGElement &element : block)
      if (const auto statement = element.getAs<clang::CFGStmt>())
        if (const auto *ret =
                llvm::dyn_cast<clang::ReturnStmt>(statement->getStmt())) {
          at = ret->getBeginLoc();
          last = ret;
        }
    if (at.isInvalid())
      if (const auto *compound =
              llvm::dyn_cast<clang::CompoundStmt>(function.getBody()))
        at = compound->getRBracLoc();
    const bool apart = summary != nullptr && last != nullptr &&
                       outcomesApart(block, last, in, [&](const Flow &way) {
                         summarizeOutcome(way, last->getRetValue());
                       });
    if (summary == nullptr && last != nullptr && conditions) {
      const auto check = [&](const Flow &way) { checkConditions(way, *last); };
      const auto whole = beforeReturn.find(last);
      const Flow joined = whole == beforeReturn.end() ? flow : whole->second;
      // (Where the paths are kept apart, this is one of them.)
      if (paths != nullptr || !outcomesApart(block, last, in, check))
        check(joined);
      here = nullptr;
    }
    exitChecks(flow, at, last, apart);
  }

  /// Amendment 123: `solve`, with the paths that `paths` tells apart joined
  /// only where they are over.
  bool solveApart() {
    const unsigned count = graph->getNumBlockIDs();
    std::vector<std::vector<Flow>> in(count);
    std::vector<const clang::CFGBlock *> order;
    std::vector<unsigned> rank(count, 0);
    for (const clang::CFGBlock *block :
         llvm::ReversePostOrderTraversal<const clang::CFG *>(graph)) {
      rank[block->getBlockID()] = static_cast<unsigned>(order.size());
      order.push_back(block);
      if (const std::optional<Arm> arm = armOf(*block))
        armEnds.insert(*arm);
    }
    const auto meet = [&](Flow &target, const Flow &edge) {
      return join(target, edge, absentOf(target), absentOf(edge),
                  [&](const OwnerState &mine, const OwnerState &theirs) {
                    alsoLeft[mine.cause][theirs.cause] = wholly(theirs);
                  });
    };
    const clang::CFGBlock &entry = graph->getEntry();
    in[entry.getBlockID()].push_back(entryFlow());
    // (By the block, and by which of its flows.)
    std::set<std::pair<unsigned, std::size_t>> work;
    work.emplace(rank[entry.getBlockID()], 0);
    unsigned steps = 0;
    const unsigned limit = 256 * (count + 4);
    // More ways into one block than this are not looked at one by one.
    constexpr std::size_t Ways = 24;
    while (!work.empty()) {
      const auto [at, way] = *work.begin();
      work.erase(work.begin());
      const clang::CFGBlock *block = order[at];
      Flow out = in[block->getBlockID()][way];
      if (++steps > limit) {
        differs = true;
        return false;
      }
      transferBlock(*block, out);
      for (const auto &[successor, adjacent] :
           llvm::enumerate(block->succs())) {
        const clang::CFGBlock *next = adjacent.getReachableBlock();
        if (next == nullptr)
          continue;
        const Flow edge = along(*block, out, static_cast<unsigned>(successor));
        if (!edge.reached)
          continue;
        std::vector<Flow> &ways = in[next->getBlockID()];
        if (const std::optional<Arm> arm = armOf(*block))
          if (meet(armFlow(*arm, edge.facts), edge))
            for (const std::size_t each : llvm::seq(ways.size()))
              work.emplace(rank[next->getBlockID()], each);
        auto target = llvm::find_if(
            ways, [&](const Flow &flow) { return flow.facts == edge.facts; });
        if (target == ways.end()) {
          if (ways.size() == Ways) {
            differs = true;
            return false;
          }
          target = ways.insert(ways.end(), Flow());
        }
        if (meet(*target, edge))
          work.emplace(rank[next->getBlockID()], target - ways.begin());
      }
    }
    emit = true;
    std::vector<Flow> joined(count);
    for (const auto &[whole, ways] : llvm::zip(joined, in)) {
      for (const Flow &way : ways)
        meet(whole, way);
      whole.facts = {};
    }
    solved = &joined;
    const llvm::scope_exit over([this] {
      solved = nullptr;
      atBlock = nullptr;
    });
    for (const clang::CFGBlock *block : order) {
      // What the compiler adds to a statement is there on every path.
      std::optional<Added> first;
      for (const Flow &way : in[block->getBlockID()]) {
        const Added before = added();
        reportBlock(*block, way, joined);
        Added own = takeAdded(before);
        if (!first)
          first = std::move(own);
        else
          differs = differs || !(*first == own);
      }
      if (first) {
        llvm::append_range(unit.starts, first->starts);
        llvm::append_range(unit.unlinks, first->unlinks);
        llvm::append_range(unit.gives, first->gives);
        llvm::append_range(unit.dropped, first->dropped);
        llvm::append_range(unit.closes, first->closes);
        llvm::append_range(unit.takes, first->takes);
      }
    }
    return true;
  }

  /// The checks that the rules asked for so far.
  struct Added {
    std::vector<const clang::MemberExpr *> starts;
    std::vector<const clang::BinaryOperator *> unlinks;
    std::vector<const clang::BinaryOperator *> gives;
    std::vector<std::pair<const clang::CallExpr *, const clang::FieldDecl *>>
        dropped;
    std::vector<const clang::CallExpr *> closes;
    std::vector<SafeUnit::Takes> takes;
    bool operator==(const Added &) const = default;
  };
  [[nodiscard]] Added added() const {
    return {.starts = unit.starts,
            .unlinks = unit.unlinks,
            .gives = unit.gives,
            .dropped = unit.dropped,
            .closes = unit.closes,
            .takes = unit.takes};
  }
  /// Those since `before`, which the unit no longer has.
  [[nodiscard]] Added takeAdded(const Added &before) const {
    const auto since = [](auto &all, const auto &old) {
      auto tail = std::remove_reference_t<decltype(all)>(
          all.begin() + static_cast<std::ptrdiff_t>(old.size()), all.end());
      all.resize(old.size());
      return tail;
    };
    return {.starts = since(unit.starts, before.starts),
            .unlinks = since(unit.unlinks, before.unlinks),
            .gives = since(unit.gives, before.gives),
            .dropped = since(unit.dropped, before.dropped),
            .closes = since(unit.closes, before.closes),
            .takes = since(unit.takes, before.takes)};
  }

  /// Whether the dataflow settled (and its errors were reported).
  bool solve() {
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
    for (const clang::CFGBlock *block : order)
      if (const std::optional<Arm> arm = armOf(*block))
        armEnds.insert(*arm);
    while (!work.empty()) {
      if (++steps > limit)
        return false;
      const clang::CFGBlock *block = order[*work.begin()];
      work.erase(work.begin());
      Flow out = in[block->getBlockID()];
      transferBlock(*block, out);
      unsigned index = 0;
      for (const clang::CFGBlock::AdjacentBlock &adjacent : block->succs()) {
        const unsigned successor = index++;
        const clang::CFGBlock *next = adjacent.getReachableBlock();
        if (next == nullptr)
          continue;
        const Flow edge = along(*block, out, successor);
        // (What the arm of a `?:` leaves, for the statement that takes it.)
        if (const std::optional<Arm> arm = armOf(*block))
          if (Flow &kept = armFlow(*arm, edge.facts);
              join(kept, edge, absentOf(kept), absentOf(edge),
                   [](const OwnerState &, const OwnerState &) {}))
            work.insert(rank[next->getBlockID()]);
        Flow &target = in[next->getBlockID()];
        if (join(target, edge, absentOf(target), absentOf(edge),
                 [&](const OwnerState &mine, const OwnerState &theirs) {
                   alsoLeft[mine.cause][theirs.cause] = wholly(theirs);
                 }))
          work.insert(rank[next->getBlockID()]);
      }
    }
    // Report from the converged states.
    emit = true;
    solved = &in;
    const llvm::scope_exit over([this] {
      solved = nullptr;
      atBlock = nullptr;
    });
    for (const clang::CFGBlock *block : order) {
      Flow flow = in[block->getBlockID()];
      if (!flow.reached)
        continue;
      reportBlock(*block, std::move(flow), in);
    }
    return true;
  }

  /// Amendment 51: the outcomes of `ret`, which ends `block`, for each way
  /// into the block by itself: `if (n) l->head = n->next; return n;` leaves the
  /// list empty where it returns null. False if there is only one way.
  bool outcomesApart(const clang::CFGBlock &block, const clang::ReturnStmt *ret,
                     const std::vector<Flow> &in,
                     llvm::function_ref<void(const Flow &)> then) {
    if (block.pred_size() < 2 || ret->getRetValue() == nullptr)
      return false;
    const auto whole = beforeReturn.find(ret);
    const std::optional<Flow> joined = whole == beforeReturn.end()
                                           ? std::nullopt
                                           : std::optional(whole->second);
    for (const clang::CFGBlock::AdjacentBlock &adjacent : block.preds()) {
      const clang::CFGBlock *from = adjacent.getReachableBlock();
      if (from == nullptr || !in[from->getBlockID()].reached)
        continue;
      Flow before = in[from->getBlockID()];
      transferBlock(*from, before);
      unsigned index = 0;
      for (const clang::CFGBlock::AdjacentBlock &next : from->succs()) {
        const unsigned successor = index++;
        if (next.getReachableBlock() != &block)
          continue;
        Flow edge = along(*from, before, successor);
        if (!edge.reached)
          continue;
        transferBlock(block, edge);
        const auto own = beforeReturn.find(ret);
        then(own == beforeReturn.end() ? edge : own->second);
      }
    }
    if (joined)
      beforeReturn.insert_or_assign(ret, *joined);
    return true;
  }
};

} // namespace

void checkOwnership(clang::ASTContext &ast, const clang::FunctionDecl &function,
                    SafeUnit &unit, const RuleReport &report,
                    OwnerSummaries &summaries, FixPlanner *fixes) {
  if (!ownershipRules)
    return;
  Ownership(ast, function, unit, report, summaries, fixes).run();
}

void reportObjects(clang::ASTContext &ast, FixPlanner &fixes) {
  const auto report = [&](clang::QualType type, bool zeroed) {
    std::vector<clang::QualType> left = {type};
    std::set<const clang::RecordDecl *> seen;
    while (!left.empty()) {
      clang::QualType each = left.back();
      left.pop_back();
      if (each.isNull())
        continue;
      if (const auto *array = ast.getAsArrayType(each)) {
        left.push_back(array->getElementType());
        continue;
      }
      const clang::RecordDecl *record = each->getAsRecordDecl();
      record = record == nullptr ? nullptr : record->getDefinition();
      if (record == nullptr || !seen.insert(record).second)
        continue;
      fixes.report(fixes.factOf(zeroed ? "zeroed" : "raw", namedAs(*record)));
      for (const clang::FieldDecl *field : record->fields())
        left.push_back(field->getType());
    }
  };
  // Whether `next` is `memset(x, 0, …)`, `*x = …` or `x = …` of all of what
  // `variable` is or points to.
  const auto filled = [&](const clang::Stmt *next,
                          const clang::ValueDecl *variable) {
    const auto named = [&](const clang::Expr *e) {
      e = e->IgnoreParenCasts();
      if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e))
        e = unary->getSubExpr()->IgnoreParenCasts();
      const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(e);
      return variable != nullptr && reference != nullptr &&
             reference->getDecl() == variable;
    };
    if (const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(next)) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      return callee != nullptr &&
             callee->getMemoryFunctionKind() == clang::Builtin::BImemset &&
             call->getNumArgs() >= 3 && named(call->getArg(0)) &&
             call->getArg(1)->isIntegerConstantExpr(ast);
    }
    const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(next);
    return assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
           assign->getType()->isRecordType() && named(assign->getLHS());
  };
  // Whether a value is a new block of the C library's, and is zeroed.
  const auto made = [&](const clang::Expr *value) -> std::optional<bool> {
    const auto *call =
        value == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::CallExpr>(value->IgnoreParenCasts());
    const clang::FunctionDecl *callee =
        call == nullptr ? nullptr : call->getDirectCallee();
    if (callee == nullptr)
      return std::nullopt;
    switch (callee->getMemoryFunctionKind() != 0
                ? 0
                : callee->getBuiltinID(/*ConsiderWrapperFunctions=*/true)) {
    case clang::Builtin::BIcalloc:
      return true;
    case clang::Builtin::BImalloc:
    case clang::Builtin::BIrealloc:
      return false;
    default:
      return std::nullopt;
    }
  };
  for (const clang::Decl *each : ast.getTranslationUnitDecl()->decls()) {
    const auto *function = llvm::dyn_cast<clang::FunctionDecl>(each);
    if (function == nullptr || !function->isThisDeclarationADefinition() ||
        ast.getSourceManager().isInSystemHeader(function->getLocation()))
      continue;
    forEachStatement(function->getBody(), [&](const clang::Stmt *statement) {
      const auto *block = llvm::dyn_cast<clang::CompoundStmt>(statement);
      if (block != nullptr) {
        // What a statement makes, and what the next does with it.
        for (const auto *it = block->body_begin(); it != block->body_end();
             ++it) {
          const clang::Stmt *next =
              std::next(it) == block->body_end() ? nullptr : *std::next(it);
          // (`if (!x) return NULL;` stands between.)
          if (llvm::isa_and_nonnull<clang::IfStmt>(next) &&
              std::next(it, 2) != block->body_end())
            next = *std::next(it, 2);
          if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(*it)) {
            for (const clang::Decl *one : declared->decls()) {
              const auto *variable = llvm::dyn_cast<clang::VarDecl>(one);
              if (variable == nullptr || !variable->hasLocalStorage())
                continue;
              if (const std::optional<bool> zeroed = made(variable->getInit()))
                report(variable->getType()->getPointeeType(),
                       *zeroed || filled(next, variable));
              else if (!variable->getType()->isPointerType())
                report(variable->getType(),
                       variable->hasInit() || filled(next, variable));
            }
          } else if (const auto *assign =
                         llvm::dyn_cast<clang::BinaryOperator>(*it);
                     assign != nullptr &&
                     assign->getOpcode() == clang::BO_Assign) {
            const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(
                assign->getLHS()->IgnoreParenCasts());
            if (const std::optional<bool> zeroed = made(assign->getRHS()))
              report(assign->getLHS()->getType()->getPointeeType(),
                     *zeroed || (reference != nullptr &&
                                 filled(next, reference->getDecl())));
          }
        }
        return;
      }
      if (const auto *ret = llvm::dyn_cast<clang::ReturnStmt>(statement))
        if (const std::optional<bool> zeroed = made(ret->getRetValue()))
          report(function->getReturnType()->getPointeeType(), *zeroed);
    });
  }
}

void checkGlobalOwners(clang::ASTContext &ast, const clang::VarDecl &global,
                       const RuleReport &report, FixPlanner *fixes) {
  if (!ownershipRules)
    return;
  const std::function<void(clang::QualType, const clang::Expr *,
                           const clang::Decl *)>
      visit = [&](clang::QualType type, const clang::Expr *value,
                  const clang::Decl *declared) {
        if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(value)) {
          if (const auto *form = list->getSemanticForm())
            list = form;
          unsigned index = 0;
          if (const auto *array = type->getAsArrayTypeUnsafe()) {
            for (const clang::Expr *each : list->inits())
              visit(array->getElementType(), each, declared);
          } else if (const clang::FieldDecl *member =
                         list->getInitializedFieldInUnion()) {
            if (list->getNumInits() != 0)
              visit(member->getType(), list->getInit(0), member);
          } else if (const clang::RecordDecl *record =
                         type->getAsRecordDecl()) {
            for (const clang::FieldDecl *field : record->fields())
              if (!field->isUnnamedBitField() && index < list->getNumInits())
                visit(field->getType(), list->getInit(index++), field);
          }
          return;
        }
        if (type->isFunctionPointerType())
          checkFunctionPointer(
              type, value, declared, ast,
              [&](clang::SourceLocation at, const std::string &message,
                  const std::string &note, Want wanted) {
                if (fixes != nullptr)
                  fixes->want(at, std::move(wanted));
                report(at, rule::OwnerSource, message, {}, note);
              });
      };
  if (const clang::Expr *value = global.getInit())
    visit(global.getType(), value, &global);
}

} // namespace weavec::frontend

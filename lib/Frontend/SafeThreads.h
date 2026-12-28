//===- SafeThreads.h - Locks and threads in safe C --------------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0067: the rules of locks and threads over one safe C function.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_LIB_FRONTEND_SAFETHREADS_H
#define WEAVEC_LIB_FRONTEND_SAFETHREADS_H

#include "SafeCheckImpl.h"

#include "clang/AST/Type.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace clang {
class NamedDecl;
class CallExpr;
class DeclRefExpr;
class FunctionDecl;
class ParentMap;
class VarDecl;
class MemberExpr;
class ParmVarDecl;
} // namespace clang

namespace weavec::frontend {

/// RFC 0067 §2: what a type says of threads.
class ThreadKinds {
public:
  explicit ThreadKinds(const clang::ASTContext &ast) : ast(ast) {}

  /// The handle of a thread, an array of them, or an owner of one.
  [[nodiscard]] bool handle(clang::QualType type) const;
  /// The one lock among the members of a struct; null: it has none, or two.
  [[nodiscard]] const clang::FieldDecl *lockOf(const clang::RecordDecl &record);
  [[nodiscard]] const clang::FieldDecl *lockOf(clang::QualType type);
  /// The struct has a member that is a thread's handle (§6).
  [[nodiscard]] bool hasThreads(clang::QualType type, unsigned depth = 0) const;
  /// A member of `type` that is not changed once other threads have its
  /// object can be read without the lock: nothing changes behind it either.
  [[nodiscard]] bool settles(clang::QualType type, unsigned depth = 0);
  /// The struct, or one in it, has a lock.
  [[nodiscard]] bool guards(clang::QualType type, unsigned depth = 0);
  /// A struct with no lock that several threads share all the same: some of
  /// its members are atomic, and each other one is checked where it is used.
  [[nodiscard]] bool isLoose(const clang::RecordDecl &record) const {
    return loose.contains(record.getCanonicalDecl());
  }
  /// Whether a struct may be such a one; it is from here on.
  bool loosen(clang::QualType type);
  [[nodiscard]] bool mayLoosen(clang::QualType type);
  /// `field` is safe to use from any thread by its type alone.
  [[nodiscard]] bool unchanging(const clang::FieldDecl &field) {
    return synchronized(field, 0);
  }
  [[nodiscard]] std::size_t looseCount() const {
    return loose.size() + assumed.size();
  }
  /// The struct that `type` is, which the file only names (`struct queue;`);
  /// null for another type.
  [[nodiscard]] const clang::RecordDecl *hidden(clang::QualType type) const;
  /// Amendment 28: such a one is safe to share from here on, which the link
  /// compares with the file that defines it. Whether it was not before.
  bool assume(clang::QualType type);
  [[nodiscard]] bool shareable(clang::QualType type, unsigned depth = 0);
  [[nodiscard]] bool frozen(clang::QualType type, unsigned depth = 0);
  /// Amendment 31: threads may read an object of `type`, and what its members
  /// lead to, as long as no thread changes an object of the types that a plain
  /// pointer below it could change. The link compares those (`read`) with what
  /// the threads run (`note`: this is something that they are given, at
  /// `givenAt`).
  bool readable(clang::QualType type, bool note = true);
  /// What threads read (`changes`: through a pointer that may change it) in an
  /// object of `type`, for the files that only name it.
  [[nodiscard]] std::set<std::string> readIn(clang::QualType type,
                                             bool changes);
  std::map<std::string, clang::SourceLocation> read;
  clang::SourceLocation givenAt;
  /// `field` is used only under the lock of its struct.
  [[nodiscard]] bool locked(const clang::FieldDecl &field);

  /// Why a value of a type stays with the thread that has it: the member (null
  /// for the type itself) and its type.
  struct Stays {
    const clang::FieldDecl *field = nullptr;
    clang::QualType type;
  };
  /// Nothing, if the type is sendable.
  [[nodiscard]] std::optional<Stays> stays(clang::QualType type);
  /// Each member of the struct `type` that stays, by itself; or `type`.
  [[nodiscard]] std::vector<Stays> staying(clang::QualType type);
  /// The same beside something that owns `types` (§7: a table of the file, and
  /// a pointer into it that the same lock guards).
  using Types = llvm::SmallPtrSet<const clang::Type *, 16>;
  [[nodiscard]] std::optional<Stays> stays(clang::QualType type, Types types);
  /// Something of the type `type` may keep a pointer to a `kept`, as the types
  /// of its members show; to a `const` one, if that is `const`.
  [[nodiscard]] bool mayKeep(clang::QualType type, clang::QualType kept) const;
  /// Adds the types that `type` owns.
  void owns(clang::QualType type,
            llvm::SmallPtrSetImpl<const clang::Type *> &types) const;

private:
  const clang::ASTContext &ast;
  llvm::DenseMap<const clang::RecordDecl *, const clang::FieldDecl *> locks;
  llvm::DenseSet<const clang::TagDecl *> loose;
  llvm::DenseSet<const clang::TagDecl *> assumed;
  llvm::DenseMap<const clang::RecordDecl *, bool> mayBeLoose;

  bool readable(clang::QualType type, bool changes,
                std::set<std::pair<const clang::Type *, bool>> &seen,
                std::set<std::string> &types);
  [[nodiscard]] bool synchronized(const clang::FieldDecl &field,
                                  unsigned depth);
  [[nodiscard]] std::optional<Stays>
  stays(clang::QualType type,
        const llvm::SmallPtrSetImpl<const clang::Type *> &own,
        llvm::SmallPtrSetImpl<const clang::RecordDecl *> &seen);
};

/// §5: the parameter of the function that `call` starts a thread with; null for
/// another call, or a function that the call does not name.
[[nodiscard]] const clang::ParmVarDecl *
startedWith(const clang::CallExpr &call);
/// Argument `index` of `call` gives the thread it starts a block, where it does
/// start it.
[[nodiscard]] bool givesThread(const clang::CallExpr &call, unsigned index);
/// `void *WEAVEC_OWNED_IF(return == 0)`: what that argument's parameter is.
[[nodiscard]] clang::QualType startedType(clang::ASTContext &ast);
/// The lock, a member of a struct, that `call` gives back, for good or until
/// what it waits for has happened; null for another call.
[[nodiscard]] const clang::MemberExpr *
lockGivenBack(const clang::CallExpr &call);

/// What the table says of a type that the C library names by a typedef, such as
/// `pthread_mutex_t`; it may be a pointer (`pthread_t`, on Darwin).
[[nodiscard]] std::optional<llvm::StringRef>
libraryType(clang::QualType type, const clang::ASTContext &ast);

/// §7: what a function does with a global where it names it.
enum class PlaceUse : std::uint8_t {
  Reads,
  Changes,
  /// It gives a call a pointer that the callee may change it through.
  Passed,
  /// Such a pointer to it is stored, or returned.
  Keeps,
};
[[nodiscard]] PlaceUse placeUse(const clang::Expr &named,
                                const clang::ParentMap &parents,
                                const clang::ASTContext &ast);
/// What the program reads with the member `field`, that its code does not name:
/// the members that the bound of a pointer is made of, and the tag of a union.
[[nodiscard]] llvm::SmallVector<const clang::FieldDecl *, 2>
readWith(const clang::FieldDecl &field, const clang::ASTContext &ast);
/// Whether any thread may use `variable` as it is.
[[nodiscard]] bool sharedByAll(const clang::VarDecl &variable,
                               ThreadKinds &kinds,
                               const clang::ASTContext &ast);
/// `lock` of `&lock`, a global or a static local; null for anything else.
[[nodiscard]] const clang::VarDecl *fileObject(const clang::Expr *pointer);
/// Whether `started`, which a thread runs, only reads what it is given.
[[nodiscard]] bool onlyReads(const clang::FunctionDecl &started,
                             const clang::ASTContext &ast);
/// The function that argument `function` of a call names.
[[nodiscard]] const clang::FunctionDecl *
functionNamed(const clang::Expr *argument);

/// §5: the parameters, members and variables that `functions` index or step,
/// or pass on or copy to one that is.
[[nodiscard]] llvm::DenseMap<const clang::ValueDecl *, const clang::Expr *>
findIndexed(const std::vector<const clang::FunctionDecl *> &functions,
            const clang::ASTContext &ast);

/// §7: a global that is not safe to share, its uses in the file, and why they
/// never meet all the same.
struct GlobalFacts {
  struct Use {
    const clang::DeclRefExpr *at = nullptr;
    const clang::FunctionDecl *in = nullptr;
    PlaceUse how = PlaceUse::Reads;
    /// The locks of the file that are held there (`reading`: shared), and the
    /// flags that `pthread_once` was called with.
    std::set<const clang::VarDecl *> held;
    std::set<const clang::VarDecl *> reading;
    std::set<const clang::VarDecl *> after;
    /// No thread that the function knows of runs: `main`, before the first
    /// one and after the last.
    bool alone = false;
  };
  std::vector<Use> uses;
  /// Where an initializer of the file has its address.
  clang::SourceLocation kept;

  enum class How : std::uint8_t {
    /// Only the first thread uses it.
    Own,
    /// Threads only read it; it is changed while none runs.
    Settled,
    /// `lock` is held at each use, or was forgotten where it is not.
    Locked,
    /// The function that `pthread_once` calls with `lock` sets it.
    Once,
    Open,
  };
  How how = How::Own;
  const clang::VarDecl *lock = nullptr;
  /// The program asks that it is alone where it changes the global.
  bool checked = false;
  /// Open: what stands against `Settled`. Locked: a use under the lock. Once:
  /// where it is set.
  struct Obstacle {
    enum class What : std::uint8_t { None, Address, Type, Behind };
    clang::SourceLocation at;
    What what = What::None;
  };
  Obstacle obstacle;
};

/// A lock that a function holds.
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
  /// A lock of the file, no member of a struct.
  const clang::VarDecl *file = nullptr;
  /// Each caller in the file holds it.
  bool inferred = false;
  bool operator==(const Hold &other) const {
    return at == other.at && by == other.by && shared == other.shared &&
           given == other.given && asked == other.asked &&
           inferred == other.inferred;
  }
};

/// What the functions of the file show one another.
struct ThreadFacts {
  /// How the calls of a function give a parameter the object it points to.
  struct Given {
    const clang::CallExpr *held = nullptr;
    const clang::CallExpr *alone = nullptr;
    const clang::CallExpr *neither = nullptr;
  };
  std::map<const clang::ParmVarDecl *, Given> given;
  /// §5: the calls that join a thread whose function returns a block, which
  /// they give whoever joins it.
  llvm::DenseSet<const clang::CallExpr *> giving;
  /// §5: the pointers that the file goes on from, to more than one object: each
  /// with a use of one of its elements.
  llvm::DenseMap<const clang::ValueDecl *, const clang::Expr *> indexed;
  /// The parameters whose lock the function makes or destroys, and those whose
  /// locked members it changes, in what they point to.
  std::set<const clang::ParmVarDecl *> makes;
  std::set<const clang::ParmVarDecl *> writes;
  /// Amendment 28: the functions that give back a lock their caller holds.
  std::set<const clang::FunctionDecl *> givesUp;
  /// Those that the function releases: an owner's block is its alone.
  std::set<const clang::ParmVarDecl *> releases;
  /// Those that are `WEAVEC_ESCAPES`: whether the function keeps the address
  /// anywhere but in the object itself (`q->tail = &q->head;`).
  std::map<const clang::ParmVarDecl *, bool> keeps;
  std::size_t kept = 0;
  /// Those whose threads (their handles are in what they point to) it joins.
  std::set<const clang::ParmVarDecl *> joins;
  /// The locked members that a function of the file changes while other threads
  /// may have the object.
  std::map<const clang::FieldDecl *, clang::SourceLocation> changed;
  /// Amendment 23, of structs in a header: the members that are read without
  /// the lock, and the structs whose objects are shared though they have none.
  std::map<const clang::FieldDecl *, clang::SourceLocation> unlocked;
  std::map<const clang::RecordDecl *, clang::SourceLocation> loosened;
  /// Amendment 28: those that the file only names, and shares.
  std::map<const clang::RecordDecl *, clang::SourceLocation> assumed;
  /// §7: what a function calls, and the globals (or functions of the library
  /// with a state of their own) that it uses and that are not safe to share.
  /// `through`: the types of the pointers it calls through.
  struct Reach {
    std::set<const clang::FunctionDecl *> calls;
    /// Those that `pthread_once` calls.
    std::set<const clang::FunctionDecl *> firsts;
    std::set<std::string> through;
    std::map<const clang::NamedDecl *, clang::SourceLocation> uses;
    /// The members it names, and the structs it uses as a whole.
    std::set<const clang::Decl *> parts;
    /// Amendment 31: the types whose objects it changes through a pointer (by
    /// the names the link knows them by).
    std::map<std::string, clang::SourceLocation> changes;
    bool safe = false;
  };
  std::map<const clang::FunctionDecl *, Reach> reach;
  /// The functions that threads run, each with where one is started.
  std::map<const clang::FunctionDecl *, clang::SourceLocation> started;
  /// The functions given to `pthread_once`, by its flag.
  std::map<const clang::VarDecl *, std::set<const clang::FunctionDecl *>> onces;
  /// Those, and the functions that only they call.
  std::set<const clang::FunctionDecl *> setsOnce;
  std::map<const clang::VarDecl *, GlobalFacts> globals;
  /// The locks that guard one of them.
  std::set<const clang::VarDecl *> guarding;

  /// What holds at every call of a `static` function that is only called: the
  /// locks of the file, and that no thread runs.
  struct Entry {
    std::set<const clang::VarDecl *> held;
    bool alone = false;
    bool operator==(const Entry &) const = default;
  };
  std::map<const clang::FunctionDecl *, Entry> entries;
  std::map<const clang::FunctionDecl *, std::vector<Entry>> calledWith;
  /// The locks that such a function takes and leaves to its caller, by their
  /// keys, or gives back that its caller took (`static void lock_all(void)`).
  struct Leaves {
    std::map<std::string, Hold> takes;
    /// (With their names, for an error where the caller has not.)
    std::map<std::string, Hold> gives;
    /// Amendment 28: the locks that its caller holds and that it gives back and
    /// takes again before it returns (a wait does): by their keys.
    std::map<std::string, Hold> relocks;
    bool operator==(const Leaves &) const = default;
  };
  /// The functions that make or destroy a lock of the file, or the one in a
  /// global, with that global.
  std::set<std::pair<const clang::FunctionDecl *, const clang::VarDecl *>>
      fileMakes;
  /// The functions that use one of `globals`, and those that call them.
  std::set<const clang::FunctionDecl *> wanted;
  std::map<const clang::FunctionDecl *, Leaves> leaves;
  std::map<const clang::FunctionDecl *, Leaves> left;
  /// After each function was looked at: whether what they show of one another
  /// has changed, and they are to be looked at again.
  bool advance();

  /// The functions whose address is taken, by their type.
  std::map<std::string, std::set<const clang::FunctionDecl *>> taken;
  /// The functions that a thread may run, each with the one it starts with.
  std::map<const clang::FunctionDecl *, const clang::FunctionDecl *> run;
  /// Their `parts`.
  std::set<const clang::Decl *> threadParts;
  /// The structs whose lock guards something that stays with one thread, as
  /// they were reported.
  std::set<const clang::RecordDecl *> checked;
  /// Those that a thread was given when it started.
  std::set<const clang::RecordDecl *> sent;
};

/// `function` is `static`, and only called where the file shows it.
[[nodiscard]] bool isOnlyCalled(const clang::FunctionDecl &function,
                                const ThreadFacts &facts);
/// Amendment 30: `type` is `void *WEAVEC_OWNED`; what the link calls a member
/// of such a type; and what it puts together of the blocks that go to threads
/// so.
[[nodiscard]] bool ownsErased(clang::QualType type,
                              const clang::ASTContext &ast);
[[nodiscard]] std::string recordKey(const clang::RecordDecl &record,
                                    const clang::ASTContext &ast);
/// Amendment 31: `type` leads to numbers that may be changed, by pointers alone
/// (or to what no type says: `void *`); and what the link calls those that a
/// member of such a type leads to.
[[nodiscard]] bool pointsToNumbers(clang::QualType type,
                                   const clang::ASTContext &ast);
[[nodiscard]] std::string numbersKey(const clang::FieldDecl &field,
                                     const clang::ASTContext &ast);
[[nodiscard]] std::string erasedMember(const clang::FieldDecl &field,
                                       const clang::ASTContext &ast);
void recordErased(const clang::ASTContext &ast, ThreadKinds &kinds,
                  const ThreadFacts &facts,
                  llvm::ArrayRef<const clang::FunctionDecl *> safe,
                  SafeUnit &unit);
/// Amendment 23: what the link compares of the structs in headers.
void recordThreadMembers(const clang::ASTContext &ast, ThreadKinds &kinds,
                         const ThreadFacts &facts, SafeUnit &unit);
/// §7: finds what each function of the file reaches, and which of them threads
/// may run.
void findThreadReach(const clang::ASTContext &ast,
                     const std::vector<const clang::FunctionDecl *> &safe,
                     ThreadKinds &kinds, ThreadFacts &facts, SafeUnit &unit);
/// §5: which functions that threads start with take or return a number in the
/// place of a pointer.
void findThreadNumbers(clang::ASTContext &ast, const ThreadFacts &facts,
                       SafeUnit &unit);
/// Whether `cast` makes a pointer of a number in `function` that only passes to
/// a thread, or from one.
[[nodiscard]] bool passesNumber(const clang::CastExpr &cast,
                                const clang::FunctionDecl &function,
                                clang::ASTContext &ast, const SafeUnit &unit);
/// Once each function was looked at: how each global is used.
void settleGlobals(const clang::ASTContext &ast, ThreadKinds &kinds,
                   ThreadFacts &facts, SafeUnit &unit);
/// What other files need to know of it.
void recordThreadReach(const clang::ASTContext &ast, ThreadFacts &facts,
                       SafeUnit &unit);
/// Reports the globals that `function` uses, if a thread may run it.
void checkThreadGlobals(const clang::FunctionDecl &function,
                        const ThreadFacts &facts, const RuleReport &report,
                        FixPlanner *fixes);

/// RFC 0067 §3 to §6 for `function`; with no `report`, only its facts.
void checkThreads(clang::ASTContext &ast, const clang::FunctionDecl &function,
                  ThreadKinds &kinds, ThreadFacts &facts,
                  const RuleReport *report, FixPlanner *fixes,
                  SafeUnit *unit = nullptr);

} // namespace weavec::frontend

#endif // WEAVEC_LIB_FRONTEND_SAFETHREADS_H

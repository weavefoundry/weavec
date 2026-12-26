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
#include "llvm/ADT/SmallPtrSet.h"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace clang {
class NamedDecl;
class CallExpr;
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
  [[nodiscard]] std::size_t looseCount() const { return loose.size(); }
  [[nodiscard]] bool shareable(clang::QualType type, unsigned depth = 0);
  [[nodiscard]] bool frozen(clang::QualType type, unsigned depth = 0);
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

private:
  const clang::ASTContext &ast;
  llvm::DenseMap<const clang::RecordDecl *, const clang::FieldDecl *> locks;
  llvm::DenseSet<const clang::TagDecl *> loose;

  [[nodiscard]] bool synchronized(const clang::FieldDecl &field,
                                  unsigned depth);
  void owns(clang::QualType type,
            llvm::SmallPtrSetImpl<const clang::Type *> &types) const;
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

/// What the functions of the file show one another.
struct ThreadFacts {
  /// How the calls of a function give a parameter the object it points to.
  struct Given {
    const clang::CallExpr *held = nullptr;
    const clang::CallExpr *alone = nullptr;
    const clang::CallExpr *neither = nullptr;
  };
  std::map<const clang::ParmVarDecl *, Given> given;
  /// The parameters whose lock the function makes or destroys, and those whose
  /// locked members it changes, in what they point to.
  std::set<const clang::ParmVarDecl *> makes;
  std::set<const clang::ParmVarDecl *> writes;
  /// Those that the function releases: an owner's block is its alone.
  std::set<const clang::ParmVarDecl *> releases;
  /// Those whose threads (their handles are in what they point to) it joins.
  std::set<const clang::ParmVarDecl *> joins;
  /// The locked members that a function of the file changes while other threads
  /// may have the object.
  std::set<const clang::FieldDecl *> changed;
  /// §7: what a function calls, and the globals (or functions of the library
  /// with a state of their own) that it uses and that are not safe to share.
  /// `through`: the types of the pointers it calls through.
  struct Reach {
    std::set<const clang::FunctionDecl *> calls;
    std::set<std::string> through;
    std::map<const clang::NamedDecl *, clang::SourceLocation> uses;
    /// The members it names, and the structs it uses as a whole.
    std::set<const clang::Decl *> parts;
    bool safe = false;
  };
  std::map<const clang::FunctionDecl *, Reach> reach;
  /// The functions that threads run, each with where one is started.
  std::map<const clang::FunctionDecl *, clang::SourceLocation> started;
  /// The functions whose address is taken, by their type.
  std::map<std::string, std::set<const clang::FunctionDecl *>> taken;
  /// The functions that a thread may run, each with the one it starts with.
  std::map<const clang::FunctionDecl *, const clang::FunctionDecl *> run;
  /// Their `parts`.
  std::set<const clang::Decl *> threadParts;
  /// The structs whose lock guards something that stays with one thread, as
  /// they were reported.
  std::set<const clang::RecordDecl *> checked;
};

/// §7: finds what each function of the file reaches, and which of them threads
/// may run; what other files need to know of it goes to `unit`.
void findThreadReach(const clang::ASTContext &ast,
                     const std::vector<const clang::FunctionDecl *> &safe,
                     ThreadKinds &kinds, ThreadFacts &facts, SafeUnit &unit);
/// Reports the globals that `function` uses, if a thread may run it.
void checkThreadGlobals(const clang::FunctionDecl &function,
                        const ThreadFacts &facts, const RuleReport &report,
                        FixPlanner *fixes);

/// RFC 0067 §3 to §6 for `function`; with no `report`, only its facts.
void checkThreads(clang::ASTContext &ast, const clang::FunctionDecl &function,
                  ThreadKinds &kinds, ThreadFacts &facts,
                  const RuleReport *report, FixPlanner *fixes);

} // namespace weavec::frontend

#endif // WEAVEC_LIB_FRONTEND_SAFETHREADS_H

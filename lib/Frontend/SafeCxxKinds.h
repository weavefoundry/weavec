//===- SafeCxxKinds.h - Kinds of C++ types for Safe C++ ---------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0044 §2. What Safe C++'s rules need to know of a type: whether its
// objects hold owners (a destructor to run), whether they hold a borrow (a
// view), whether the library table says the type erases what it holds, and
// whether a member function only gives access (§6: a non-const member
// function with a const overload of the same parameters). RFC 0046 §2:
// whether a value of it may be sent to another thread, whether one object
// of it may be shared by two, whether a `const` path to it can write
// nothing, and which members of a class its lock guards. Each is
// structural, or read from an attribute Clang attaches (`gsl::Pointer`,
// `gsl::Owner`) or from the library table; no type or function is known by
// its name here.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_LIB_FRONTEND_SAFECXXKINDS_H
#define WEAVEC_LIB_FRONTEND_SAFECXXKINDS_H

#include "CodeVisitor.h"
#include "DeclOrder.h"
#include "SafeCheckImpl.h"
#include "weavec/Core/LibrarySpec.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Attr.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Lex/Lexer.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/SaveAndRestore.h"

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>

namespace weavec::frontend {

/// Whether `declaration` is a system header's (the standard library, the
/// SDK, anything behind -isystem): code Safe C++ trusts and does not check.
[[nodiscard]] inline bool isLibrary(const clang::Decl &declaration) {
  const clang::SourceManager &sources =
      declaration.getASTContext().getSourceManager();
  return sources.isInSystemHeader(
      sources.getExpansionLoc(declaration.getLocation()));
}

/// Whether `declaration` is the C++ standard library's, whose functions do
/// what the standard says of them; another library behind -isystem may not.
[[nodiscard]] inline bool isStandard(const clang::Decl &declaration) {
  const clang::DeclContext *outermost = nullptr;
  for (const clang::DeclContext *context = declaration.getDeclContext();
       context != nullptr && !context->isTranslationUnit();
       context = context->getParent())
    outermost = context;
  return outermost != nullptr && outermost->isStdNamespace() &&
         isLibrary(declaration);
}

[[nodiscard]] inline bool hasAnnotate(const clang::Decl &declaration,
                                      llvm::StringRef name) {
  return llvm::any_of(declaration.specific_attrs<clang::AnnotateAttr>(),
                      [&](const clang::AnnotateAttr *attribute) {
                        return attribute->getAnnotation() == name;
                      });
}

/// RFC 0046 §6: a class with exactly one lock member, and the members that
/// lock guards.
struct LockedClass {
  const clang::FieldDecl *lock = nullptr;
  llvm::SmallPtrSet<const clang::FieldDecl *, 4> locked;
  /// §7: members that are, or hold, a thread object.
  llvm::SmallPtrSet<const clang::FieldDecl *, 2> threads;
  /// More than one member is a lock: the class is not a locked class.
  bool severalLocks = false;
};

/// RFC 0046 §6: the object that a lock is a member of: `this`, a local or a
/// parameter, or what is reached from one of them by members that own it or
/// that it is a part of (`core_->mutex`, `state_.mutex`; amendment 55).
struct LockedObject {
  /// Null for `this`.
  const clang::VarDecl *variable = nullptr;
  llvm::SmallVector<const clang::FieldDecl *, 2> path;
  [[nodiscard]] bool isThis() const {
    return variable == nullptr && path.empty();
  }
  bool operator==(const LockedObject &) const = default;
};

/// RFC 0046 §6: a guard the flow knows is held: on the lock member `lock` of
/// `object`, by the guard local `guard`; `shared` to read.
struct HeldGuard {
  const clang::VarDecl *guard = nullptr;
  LockedObject object;
  const clang::FieldDecl *lock = nullptr;
  bool shared = false;
  bool operator==(const HeldGuard &) const = default;
};

/// How a question about types takes an object: a private part of an owner
/// (`owned`), of just its type (`exact`), and what a shared pointer points to
/// as no part of what holds the pointer (`alone`).
struct Taken {
  bool owned = false;
  bool exact = false;
  bool alone = false;
  /// And what a pointer that stands `apart` owns, which is not moved with it.
  bool near = false;
  /// For `pointees`: everything an object may lead to (what a shared pointer
  /// points to, which has other owners; a derived class's members).
  bool all = false;
  /// For `pointees`: of a callable, what its calls return, not what it may
  /// have captured.
  bool calls = false;
};

/// What calls of the unit's member functions do, read from their bodies
/// (`SafeCxxFlow.cpp`).
struct CalleeFacts;

class CxxKinds {
public:
  explicit CxxKinds(const clang::ASTContext &ast) : ast(ast) {}

  /// RFC 0046 §6: the guards held where a lambda is written as an argument
  /// for a parameter that does not keep it, which its body holds too; the
  /// flow of the function that writes it records them.
  llvm::DenseMap<const clang::LambdaExpr *, llvm::SmallVector<HeldGuard, 2>>
      lambdaGuards;
  /// RFC 0046, amendment 70: and the locals with a lock that it captured and
  /// that no thread has there.
  llvm::DenseMap<const clang::LambdaExpr *,
                 llvm::SmallVector<const clang::VarDecl *, 2>>
      lambdaAlone;
  /// The same for a lambda a local names: the uses of the local, of which
  /// each must be such an argument or a call of it, and those that are.
  struct NamedLambda {
    unsigned uses = 0;
    llvm::SmallPtrSet<const clang::DeclRefExpr *, 4> run;
  };
  llvm::DenseMap<const clang::LambdaExpr *, NamedLambda> namedLambdas;
  /// RFC 0053, amendment 249: the classes of which a `thread_local` of the
  /// unit is, or holds, an object with storage that changes type in place.
  /// What refers to one may refer to that.
  llvm::DenseSet<const clang::CXXRecordDecl *> threads;
  void addThreads(clang::QualType type) {
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition() ||
        !switchesInPlace(type) ||
        !threads.insert(record->getCanonicalDecl()).second)
      return;
    record = record->getDefinition();
    if (const auto *specialization =
            llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
        specialization != nullptr && isLibrary(*record)) {
      for (const clang::QualType argument : typeArguments(*specialization))
        if (argument->isRecordType())
          addThreads(argument);
      return;
    }
    for (const clang::CXXBaseSpecifier &base : record->bases())
      addThreads(base.getType());
    for (const clang::FieldDecl *field : record->fields())
      if (field->getType()->isRecordType() || field->getType()->isArrayType())
        addThreads(field->getType());
  }

  /// `-mllvm -weavec-thread-rules=0`: RFC 0046's rules are off.
  bool threadRules = true;
  /// RFC 0053, amendment 51: whether the rules check a function of the
  /// program, and what they read from the bodies of member functions.
  std::function<bool(const clang::FunctionDecl &)> checked;
  std::shared_ptr<CalleeFacts> callees;

  /// RFC 0053, amendment 99: a declaration for a parameter of a function that
  /// is called through a pointer, which has none.
  [[nodiscard]] const clang::ParmVarDecl *
  parameterOf(clang::ASTContext &context, const clang::FunctionProtoType &type,
              std::size_t index) {
    if (index >= type.getNumParams())
      return nullptr;
    llvm::SmallVector<const clang::ParmVarDecl *, 4> &made = parameters[&type];
    while (made.size() <= index) {
      const clang::QualType of =
          type.getParamType(static_cast<unsigned>(made.size()));
      auto *parameter = clang::ParmVarDecl::Create(
          context, context.getTranslationUnitDecl(), {}, {}, nullptr, of,
          context.getTrivialTypeSourceInfo(of), clang::SC_None, nullptr);
      parameter->setScopeInfo(0, static_cast<unsigned>(made.size()));
      made.push_back(parameter);
    }
    return made[index];
  }

  /// §8: the lambdas called with, or passed beside, what a lock guards that
  /// hides what it holds, whose reference parameters may name it.
  llvm::DenseSet<const clang::CXXRecordDecl *> givenHidden;
  /// RFC 0046, amendment 62: the lambda that each closure type of the unit is
  /// of, once one was asked for (`CxxFlow::closureGiven`).
  std::optional<
      llvm::DenseMap<const clang::CXXRecordDecl *, const clang::LambdaExpr *>>
      closures;
  /// Amendment 62: two parameters of `callee`, by their indexes: a lambda that
  /// only reads, and an object that a thread of `callee` may change while
  /// another calls it; or two lambdas that run at the same time.
  struct ClosureUse {
    const clang::FunctionDecl *callee = nullptr;
    unsigned closure = 0;
    unsigned other = 0;
    bool operator==(const ClosureUse &) const = default;
  };
  /// The two have to be apart; `thread`, where one is given to a thread. If
  /// `reads`, nothing of `callee` changes the other, and only what the lambda
  /// changes matters.
  struct ClosureNeed {
    ClosureUse use;
    clang::SourceLocation thread;
    bool reads = false;
  };
  /// A call in `caller` gives a lambda that refers to `name`, captured at `at`,
  /// which is, or is a part of, the other, or has that in it.
  struct ClosureMeet {
    ClosureUse use;
    const clang::FunctionDecl *caller = nullptr;
    clang::SourceLocation at;
    std::string name;
    /// The other is a lambda too, and one of the two may change that.
    bool both = false;
    /// The lambda may change it.
    bool changes = false;
  };
  /// A call that passes on two parameters of its own function.
  struct ClosurePass {
    ClosureUse use;
    ClosureUse from;
  };
  std::vector<ClosureNeed> closureNeeds;
  std::vector<ClosureMeet> closureMeets;
  std::vector<ClosurePass> closurePasses;
  /// RFC 0049 §3: the unit's fix planner, which a rule tells what it wants
  /// before it reports.
  FixPlanner *fixes = nullptr;
  void want(clang::SourceLocation at, Want wanted) const {
    if (fixes != nullptr)
      fixes->want(at, std::move(wanted));
  }

  /// The library table's row for the class of `type` has `trait`.
  [[nodiscard]] static bool classIs(const clang::CXXRecordDecl &record,
                                    llvm::StringRef trait) {
    return isLibrary(record) && core::LibrarySpec::shipped().classIs(
                                    qualifiedName(record), trait.str());
  }
  [[nodiscard]] static bool tableIs(clang::QualType type,
                                    llvm::StringRef trait) {
    const clang::CXXRecordDecl *record =
        type.isNull() ? nullptr
                      : type.getNonReferenceType()->getAsCXXRecordDecl();
    return record != nullptr && classIs(*record, trait);
  }
  [[nodiscard]] static bool threadClass(clang::QualType type) {
    return tableIs(type, "thread");
  }
  [[nodiscard]] static bool lockClass(clang::QualType type) {
    return tableIs(type, "lock");
  }
  [[nodiscard]] static bool guardClass(clang::QualType type) {
    return tableIs(type, "guard");
  }

  /// An object of `type` waits for a result that another thread makes
  /// (`std::future`).
  [[nodiscard]] static bool future(clang::QualType type) {
    const clang::CXXRecordDecl *record =
        type.getNonReferenceType()->getAsCXXRecordDecl();
    return record != nullptr && core::LibrarySpec::shipped().classMember(
                                    qualifiedName(*record), "joins", "get");
  }

  /// RFC 0046, amendment 68: an object of `type` (a class derived from it
  /// too), and all that it owns, could be sent to another thread: what its
  /// pointers name is safe to share, and it changes with nothing else.
  [[nodiscard]] bool couldBeSent(clang::QualType type) {
    type = type.getNonReferenceType();
    return type->getAsCXXRecordDecl() != nullptr &&
           behind(Fact::Sendable, type);
  }

  /// RFC 0046, amendment 56: an object of `type`, or one that it owns, has a
  /// way to what others may have a way to: a pointer, a reference, a shared
  /// pointer, or something that does not say what it holds.
  [[nodiscard]] bool leadsOut(clang::QualType type, unsigned depth = 0) {
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    if (pointerLike(type) || depth > 8)
      return true;
    if (type->isScalarType() || type->isDependentType())
      return type->isDependentType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition())
      return true;
    record = record->getDefinition();
    if (shared(record) || erased(type) || view(type) ||
        (record->isPolymorphic() && !record->isEffectivelyFinal()))
      return true;
    const auto [found, isNew] = leading.try_emplace(record, false);
    if (!isNew)
      return found->second;
    const auto out = [&](clang::QualType part) {
      return leadsOut(part, depth + 1);
    };
    bool leads = false;
    if (isLibrary(*record)) {
      const auto *made =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      leads = made != nullptr && llvm::any_of(typeArguments(*made), out);
    } else {
      leads =
          record->isLambda() ||
          llvm::any_of(record->bases(),
                       [&](const clang::CXXBaseSpecifier &base) {
                         return out(base.getType());
                       }) ||
          llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
            return out(field->getType());
          });
    }
    return leading[record] = leads;
  }

  /// Amendment 56: an object of `type`, or one that it owns, holds a shared
  /// pointer whose object two threads could change at once, or may hold one
  /// that its type does not show (a callable's captures, a derived class's
  /// members): to lend the holder does not lend what others share.
  [[nodiscard]] bool sharesUnsent(clang::QualType type, unsigned depth = 0) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition() || depth > 8)
      return false;
    record = record->getDefinition();
    if (shared(record))
      return !sendable(type);
    // (One that is shareable is asked about where it is made.)
    if (lockedClass(*record).lock != nullptr)
      return !shareable(type);
    if (fact(Fact::Sendable, type))
      return record->isPolymorphic() && !behind(Fact::Sendable, type);
    if (erased(type))
      return true;
    const auto [found, isNew] = unsent.try_emplace(record, false);
    if (!isNew)
      return found->second;
    const auto part = [&](clang::QualType of) {
      return sharesUnsent(of, depth + 1);
    };
    bool shares = false;
    if (isLibrary(*record)) {
      const auto *made =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      shares = made != nullptr && llvm::any_of(typeArguments(*made), part);
    } else {
      shares =
          llvm::any_of(record->bases(),
                       [&](const clang::CXXBaseSpecifier &base) {
                         return part(base.getType());
                       }) ||
          llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
            return !pointerLike(field->getType()) && part(field->getType());
          });
    }
    return unsent[record] = shares;
  }

  /// What `sharesUnsent` says it of: `type`, or what a container or an owner of
  /// the library holds.
  [[nodiscard]] clang::QualType sharesIn(clang::QualType type) {
    for (unsigned depth = 0; depth < 8; ++depth) {
      type = type.getNonReferenceType();
      const auto *made =
          llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
              type->getAsCXXRecordDecl());
      if (made == nullptr || !isLibrary(*made) || shared(made) || erased(type))
        break;
      const llvm::SmallVector<clang::QualType, 4> arguments =
          typeArguments(*made);
      const auto *const inner =
          llvm::find_if(arguments, [&](clang::QualType argument) {
            return sharesUnsent(argument);
          });
      if (inner == arguments.end())
        break;
      type = *inner;
    }
    return type;
  }

  /// Amendment 56: an object of `type` is, or holds as an element, a thread
  /// object or the result of one that a `spawns` function started.
  [[nodiscard]] bool holdsRun(clang::QualType type) {
    return holdsThread(type, 0, /*results=*/true);
  }

  /// §7: an object of `type` is, or holds as an element, a thread object
  /// (`results`: or a `std::future`).
  [[nodiscard]] bool holdsThread(clang::QualType type, unsigned depth = 0,
                                 bool results = false) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    if (threadClass(type) || (results && future(type)))
      return true;
    // (An iterator over some holds none.)
    if (pointerClass(type))
      return false;
    const auto *specialization =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type->getAsCXXRecordDecl());
    return depth < 8 && specialization != nullptr &&
           isLibrary(*specialization) &&
           llvm::any_of(
               typeArguments(*specialization),
               [&](clang::QualType argument) {
                 return holdsThread(argument, depth + 1, results);
               });
  }

  /// An object of `type`, which holds a thread, is made from a callable and no
  /// thread.
  template <typename Arguments>
  [[nodiscard]] bool makesThread(clang::QualType type,
                                 const Arguments &arguments) {
    return holdsThread(type) &&
           llvm::none_of(arguments,
                         [&](const clang::Expr *argument) {
                           return holdsThread(argument->getType());
                         }) &&
           llvm::any_of(arguments, [](const clang::Expr *argument) {
             const clang::QualType given = argument->getType();
             return anyCallable(given) || given->isFunctionType() ||
                    given->isFunctionPointerType() ||
                    given->isMemberFunctionPointerType();
           });
  }

  /// §3: the thread start `expression` is, with what it gives the thread:
  /// a thread object made from a callable, a `spawns` function, or a
  /// `makes` member of a container of thread objects (`emplace_back`).
  [[nodiscard]] std::optional<llvm::SmallVector<const clang::Expr *, 4>>
  startOf(const clang::Expr &expression) {
    llvm::SmallVector<const clang::Expr *, 4> crossing;
    if (const auto *construct =
            llvm::dyn_cast<clang::CXXConstructExpr>(&expression)) {
      if (construct->getNumArgs() == 0)
        return std::nullopt;
      // (Amendment 58: `std::optional<std::thread> t(std::in_place, work);`)
      const bool made =
          threadClass(construct->getType())
              ? !threadClass(construct->getArg(0)->getType())
              : isLibrary(*construct->getConstructor()) &&
                    makesThread(construct->getType(), construct->arguments());
      if (!made)
        return std::nullopt;
      crossing.append(construct->arg_begin(), construct->arg_end());
      return crossing;
    }
    const auto *call = llvm::dyn_cast<clang::CallExpr>(&expression);
    const clang::FunctionDecl *callee =
        call == nullptr ? nullptr : call->getDirectCallee();
    if (callee == nullptr || !isLibrary(*callee))
      return std::nullopt;
    const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(call);
    const clang::CXXMethodDecl *method =
        member == nullptr ? nullptr : member->getMethodDecl();
    if (method == nullptr && core::LibrarySpec::shipped().functionIs(
                                 qualifiedName(*callee), "spawns")) {
      for (const clang::Expr *argument : call->arguments())
        if (!argument->getType()->isEnumeralType())
          crossing.push_back(argument);
      return crossing;
    }
    // Amendment 58: `std::make_unique<std::thread>(work)`.
    if (method == nullptr && core::LibrarySpec::shipped().functionIs(
                                 qualifiedName(*callee), "makes")) {
      if (!makesThread(call->getType(), call->arguments()))
        return std::nullopt;
      crossing.append(call->arg_begin(), call->arg_end());
      return crossing;
    }
    if (method == nullptr || method->isConst() || call->getNumArgs() == 0 ||
        !core::LibrarySpec::shipped().classMember(
            qualifiedName(*method->getParent()), "makes",
            method->getNameAsString()) ||
        !holdsThread(member->getObjectType()) ||
        holdsThread(call->getArg(0)->getType()))
      return std::nullopt;
    crossing.append(call->arg_begin(), call->arg_end());
    return crossing;
  }

  /// §2: a value of `type` may be handed to another thread.
  [[nodiscard]] bool sendable(clang::QualType type) {
    return fact(Fact::Sendable, type);
  }
  /// §8: the same, for a locked member, where an erased value comes only
  /// from what may be sent.
  [[nodiscard]] bool sendableMember(clang::QualType type) {
    return fact(Fact::SendableMember, type);
  }
  /// §8: a type that holds a callable, or another erased value, which does
  /// not say what it captured, and nothing else that keeps an object of it
  /// from being sent.
  [[nodiscard]] bool hides(clang::QualType type) {
    type = type.getNonReferenceType();
    // (That it hides nothing lets nothing cross.)
    const bool outer = std::exchange(relying, false);
    const bool hidden =
        !sendable(type) && sendableMember(type) && !anyLambda(type);
    relying = outer;
    return hidden;
  }
  [[nodiscard]] static bool anyLambda(clang::QualType type) {
    const clang::CXXRecordDecl *record =
        type.getNonReferenceType()->getAsCXXRecordDecl();
    return record != nullptr && record->isLambda();
  }
  /// What the pointers and references in a view of `type` name, in `named`;
  /// false when it holds one its type does not say.
  [[nodiscard]] bool pointsTo(clang::QualType type,
                              llvm::SmallVectorImpl<clang::QualType> &named) {
    Seen seen;
    return pointees(type, named, seen, 0);
  }
  enum class Fact : std::uint8_t {
    Sendable,
    SendableMember,
    Shareable,
    Frozen,
    FrozenViews,
    FrozenCalls
  };
  static constexpr std::array<Fact, 6> AllFacts{
      Fact::Sendable, Fact::SendableMember, Fact::Shareable,
      Fact::Frozen,   Fact::FrozenViews,    Fact::FrozenCalls};
  /// Whether `type` has `which`.
  [[nodiscard]] bool has(Fact which, clang::QualType type) {
    return fact(which, type);
  }
  /// Amendment 73: gives `each` the classes of the program that the unit
  /// defines and that another may only name.
  void
  forEachDefined(llvm::function_ref<void(const clang::CXXRecordDecl &)> each) {
    DeclSet<const clang::CXXRecordDecl *> all;
    Defined(all).TraverseDecl(ast.getTranslationUnitDecl());
    for (const clang::CXXRecordDecl *record : all)
      each(*record);
  }
  /// RFC 0046, amendment 49: a class with virtual functions, of which the
  /// rules took every derived class to have `which`: the unit's do, and the
  /// link asks it of the others. Or (amendment 73) one that the unit only
  /// names.
  struct Leaned {
    Fact which = Fact::Shareable;
    const clang::CXXRecordDecl *record = nullptr;
    bool operator==(const Leaned &) const = default;
  };
  struct Relied {
    Leaned on;
    clang::SourceLocation at;
  };
  std::vector<Relied> relied;
  /// What a local that hides what it holds was found to be sendable by.
  llvm::DenseMap<const clang::VarDecl *, llvm::SmallVector<Leaned, 2>> sentBy;
  /// While one is there, an answer that lets something cross to a thread, or
  /// be stored where one takes it from (`into`: in a local), notes what it
  /// leaned on.
  class Relying {
  public:
    Relying(CxxKinds &kinds, clang::SourceLocation at, bool on = true,
            const clang::VarDecl *into = nullptr)
        : kinds(kinds), was(kinds.relying), wasAt(kinds.relyingAt),
          wasInto(kinds.relyingInto) {
      if (!on)
        return;
      kinds.relying = true;
      kinds.relyingAt = at;
      kinds.relyingInto = into;
    }
    ~Relying() {
      kinds.relying = was;
      kinds.relyingAt = wasAt;
      kinds.relyingInto = wasInto;
    }
    Relying(const Relying &) = delete;
    Relying &operator=(const Relying &) = delete;

  private:
    CxxKinds &kinds;
    bool was;
    clang::SourceLocation wasAt;
    const clang::VarDecl *wasInto;
  };
  /// The local's contents cross, or are kept in another.
  void reliesOnSent(const clang::VarDecl &local) {
    if (!relying)
      return;
    if (const auto found = sentBy.find(&local); found != sentBy.end())
      noteRelied(llvm::SmallVector<Leaned, 2>(found->second));
  }
  /// §2: two threads may use one object of `type` at once.
  [[nodiscard]] bool shareable(clang::QualType type) {
    // (RFC 0067 amendment 26: what a signal handler sets is read and written
    // as one, by every thread.)
    return volatileFlag(type) || fact(Fact::Shareable, type);
  }
  /// §2: an object of `type` reached only through `const` access is never
  /// written.
  [[nodiscard]] bool frozen(clang::QualType type) {
    return fact(Fact::Frozen, type);
  }

  /// `type` is a number, or a struct of the program made of nothing else: a
  /// copy says nothing of where it was read.
  [[nodiscard]] static bool onlyNumbers(clang::QualType type,
                                        unsigned depth = 0) {
    if (type->isArithmeticType() || type->isEnumeralType())
      return true;
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    return record != nullptr && depth < 8 && !isLibrary(*record) &&
           !record->isUnion() && !record->isLambda() &&
           !record->isPolymorphic() &&
           llvm::all_of(
               record->bases(),
               [&](const clang::CXXBaseSpecifier &base) {
                 return onlyNumbers(base.getType(), depth + 1);
               }) &&
           llvm::all_of(
               record->fields(),
               [&](const clang::FieldDecl *field) {
                 return onlyNumbers(field->getType(), depth + 1);
               });
  }

  /// RFC 0046 amendment 27: `shareable` of what a pointer or a reference
  /// names, whose class may be derived from the one it says.
  [[nodiscard]] bool shareableBehind(clang::QualType type) {
    return behind(Fact::Shareable, type);
  }
  [[nodiscard]] bool frozenBehind(clang::QualType type) {
    return behind(Fact::Frozen, type);
  }
  /// The class derived from that of `type` in this unit that keeps what a
  /// pointer to one names from being frozen, or shareable; null when the
  /// class itself does, or none.
  [[nodiscard]] const clang::CXXRecordDecl *derivedBlocker(clang::QualType type,
                                                           bool toShare) {
    const Fact which = toShare ? Fact::Shareable : Fact::Frozen;
    return fact(which, type) ? failing(which, type) : nullptr;
  }

  /// §4: as `frozen`, of a `const` global whose views name only literals and
  /// other globals: a view that only reads is no way to a write, and what it
  /// reads never changes.
  [[nodiscard]] bool frozenViews(clang::QualType type) {
    return fact(Fact::FrozenViews, type);
  }
  /// Whether a library object of `type` made from a lambda of type `given`
  /// can only copy it: it erases callables (a `std::function`, a pair with
  /// one), and none of its arguments names the lambda's own type, or is a view
  /// of a callable.
  [[nodiscard]] bool copiesLambda(clang::QualType type, clang::QualType given) {
    const clang::CXXRecordDecl *lambda =
        given.getNonReferenceType()->getAsCXXRecordDecl();
    const auto *specialization =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type.getNonReferenceType()->getAsCXXRecordDecl());
    if (lambda == nullptr || !lambda->isLambda() || specialization == nullptr ||
        !erased(type))
      return false;
    return llvm::none_of(
        typeArguments(*specialization), [&](clang::QualType argument) {
          argument = argument.getNonReferenceType();
          if (argument->isPointerType())
            argument = argument->getPointeeType();
          const clang::CXXRecordDecl *record = argument->getAsCXXRecordDecl();
          const auto *inner =
              llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
                  record);
          return record != nullptr &&
                 (record->getCanonicalDecl() == lambda->getCanonicalDecl() ||
                  (inner != nullptr && viewClass(inner) &&
                   llvm::any_of(typeArguments(*inner), [](clang::QualType of) {
                     return of->isFunctionType();
                   })));
        });
  }
  /// Whether a library object of `type` that owns what it holds is made from an
  /// object of `given` by a copy of it: one of its template's arguments (the
  /// deleter of a `std::unique_ptr`, a half of a pair).
  [[nodiscard]] static bool holdsCopy(clang::QualType type,
                                      clang::QualType given) {
    const auto *specialization =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type.getNonReferenceType()->getAsCXXRecordDecl());
    return specialization != nullptr && given->isRecordType() &&
           libraryOwner(specialization) &&
           llvm::any_of(typeArguments(*specialization),
                        [&](clang::QualType argument) {
                          return clang::ASTContext::hasSameUnqualifiedType(
                              argument, given);
                        });
  }
  /// As `frozenViews`, of one that holds callables (`std::function`) made from
  /// lambdas that keep nothing a call could change.
  [[nodiscard]] bool frozenCalls(clang::QualType type) {
    return fact(Fact::FrozenCalls, type);
  }

  /// The member that keeps a `const` object of `type` from being frozen: in
  /// it, in a base, or in what a library template of it holds.
  [[nodiscard]] const clang::FieldDecl *thaws(clang::QualType type,
                                              unsigned depth = 0) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr || depth > 8 || frozen(type))
      return nullptr;
    if (isLibrary(*record)) {
      if (const auto *specialization =
              llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record))
        for (const clang::QualType argument : typeArguments(*specialization))
          if (const clang::FieldDecl *found = thaws(argument, depth + 1))
            return found;
      return nullptr;
    }
    for (const clang::FieldDecl *field : record->fields())
      if (field->isMutable() ? !shareable(field->getType())
                             : !frozen(field->getType())) {
        const clang::FieldDecl *inner = thaws(field->getType(), depth + 1);
        return inner != nullptr && !field->isMutable() ? inner : field;
      }
    for (const clang::CXXBaseSpecifier &base : record->bases())
      if (const clang::FieldDecl *found = thaws(base.getType(), depth + 1))
        return found;
    return nullptr;
  }

  /// The object of `type`, a view of a range, keeps the position its
  /// `begin()` found (the table's `caches`), in the range.
  [[nodiscard]] bool cachesPosition(clang::QualType type, unsigned depth = 0) {
    const clang::CXXRecordDecl *record =
        type.getNonReferenceType()->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr || depth > 16 || !isStandard(*record))
      return false;
    return tableIs(type, "caches") ||
           llvm::any_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return cachesPosition(base.getType(), depth + 1);
                        }) ||
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             return cachesPosition(field->getType(), depth + 1);
           });
  }

  /// How many ranges deeper than those a view of a range is of its elements
  /// are (the table's `flattens`: `v | std::views::join`).
  [[nodiscard]] static unsigned flattens(clang::QualType type,
                                         unsigned depth = 0) {
    type = type.getNonReferenceType();
    const auto *view =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type->getAsCXXRecordDecl());
    if (view == nullptr || depth > 16 || !isStandard(*view))
      return 0;
    unsigned inner = 0;
    for (const clang::QualType argument : typeArguments(*view))
      inner = std::max(inner, flattens(argument, depth + 1));
    return inner + (tableIs(type, "flattens") ? 1 : 0);
  }

  /// An object of `type` has a `mutable` member, which a `const` path can
  /// write.
  [[nodiscard]] bool holdsMutable(clang::QualType type, unsigned depth = 0) {
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || depth > 8)
      return false;
    record = record->getDefinition();
    return record == nullptr ||
           llvm::any_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return holdsMutable(base.getType(), depth + 1);
                        }) ||
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             return field->isMutable() ||
                    holdsMutable(field->getType(), depth + 1);
           });
  }

  /// A `const` path to an object of `type` may store a borrow in it: in a
  /// `mutable` member that can hold one. (The library's classes have some for
  /// themselves, as the counts of a `std::unordered_map` are.)
  [[nodiscard]] bool keepsThroughConst(clang::QualType type,
                                       unsigned depth = 0) {
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || depth > 8)
      return false;
    record = record->getDefinition();
    if (record == nullptr)
      return true;
    if (isLibrary(*record)) {
      const auto *made =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      return made != nullptr &&
             llvm::any_of(typeArguments(*made), [&](clang::QualType argument) {
               return keepsThroughConst(argument, depth + 1);
             });
    }
    return llvm::any_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return keepsThroughConst(base.getType(), depth + 1);
                        }) ||
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             return (field->isMutable() && (tracked(field->getType()) ||
                                            holdsErased(field->getType()))) ||
                    keepsThroughConst(field->getType(), depth + 1);
           });
  }

  /// §6: the lock of `record` and the members it guards.
  [[nodiscard]] const LockedClass &
  lockedClass(const clang::CXXRecordDecl &record) {
    const clang::CXXRecordDecl *definition = record.getDefinition();
    const clang::CXXRecordDecl *key =
        definition != nullptr ? definition : &record;
    if (const auto found = locks.find(key); found != locks.end())
      return found->second;
    LockedClass info;
    if (definition != nullptr && !isLibrary(*definition)) {
      for (const clang::FieldDecl *field : definition->fields()) {
        if (lockClass(field->getType())) {
          info.severalLocks = info.lock != nullptr;
          info.lock = field;
        } else if (holdsThread(field->getType())) {
          info.threads.insert(field);
        }
      }
      if (info.severalLocks)
        info.lock = nullptr;
      if (info.lock != nullptr)
        for (const clang::FieldDecl *field : definition->fields())
          if (field != info.lock && !info.threads.contains(field) &&
              !sharedMember(*field))
            info.locked.insert(field);
    }
    return locks.try_emplace(key, std::move(info)).first->second;
  }

  /// §2: a member that two threads may use with no lock: of shareable
  /// type, a reference to a shareable object, or `const` and frozen.
  [[nodiscard]] bool sharedMember(const clang::FieldDecl &field) {
    const clang::QualType type = field.getType();
    if (type->isReferenceType())
      return shareable(type->getPointeeType());
    return shareable(type) || (type.isConstQualified() && frozen(type));
  }

  /// The member of the class of `type` that keeps it from being sendable
  /// (`Fact::Sendable`) or shareable, for a note; null when it is the type
  /// itself (a library class, a type argument).
  [[nodiscard]] const clang::FieldDecl *blocker(clang::QualType type,
                                                bool toShare) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr)
      return nullptr;
    if (isLibrary(*record)) {
      const auto *specialization =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      if (toShare || specialization == nullptr || shared(record))
        return nullptr;
      for (const clang::QualType argument : typeArguments(*specialization))
        if (!sendable(argument))
          return blocker(argument, false);
      return nullptr;
    }
    const LockedClass &info = lockedClass(*record);
    if (const clang::CXXRecordDecl *kind =
            failing(toShare ? Fact::Shareable : Fact::Sendable, type))
      return blocker(ast.getCanonicalTagType(kind), toShare);
    for (const clang::FieldDecl *field : record->fields()) {
      if (toShare
              ? !(info.threads.contains(field) || sharedMember(*field) ||
                  (info.locked.contains(field) && lockedSends(info, *field)))
              : !sendable(field->getType()))
        return field;
    }
    return nullptr;
  }

  /// `blocker`, down to the member that is the reason: one that has a lock of
  /// its own, or is guarded by one, is no reason, but what is in it may be (a
  /// raw pointer in what the lock guards). `toShare`: whether that member may
  /// not be shared, or not be sent.
  [[nodiscard]] const clang::FieldDecl *innerBlocker(clang::QualType type,
                                                     bool &toShare) {
    const clang::FieldDecl *field = blocker(type, toShare);
    for (unsigned depth = 0; field != nullptr && depth < 8; ++depth) {
      const clang::CXXRecordDecl *record =
          field->getType()->getAsCXXRecordDecl();
      const auto *in = llvm::dyn_cast<clang::CXXRecordDecl>(field->getParent());
      bool share = toShare;
      if (toShare && in != nullptr && lockedClass(*in).locked.contains(field))
        share = false;
      else if (toShare && (record == nullptr || !record->hasDefinition() ||
                           lockedClass(*record).lock == nullptr))
        break;
      const clang::FieldDecl *inner = blocker(field->getType(), share);
      if (inner == nullptr && share == toShare)
        break;
      toShare = share;
      if (inner == nullptr)
        break;
      field = inner;
    }
    return field;
  }

  /// What in an object of a type is not safe to send or to share, for a note:
  /// the member, of `in`, an object of which a `base` that the object leads to
  /// may be (null: `in` is the class it names).
  struct Reason {
    const clang::CXXRecordDecl *base = nullptr;
    const clang::CXXRecordDecl *in = nullptr;
    const clang::FieldDecl *member = nullptr;
    explicit operator bool() const { return member != nullptr; }
  };
  [[nodiscard]] Reason reasonIn(clang::QualType type, Fact which,
                                unsigned depth = 0) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr || depth > 8 || fact(which, type))
      return {};
    if (isLibrary(*record)) {
      const auto *specialization =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      if (specialization == nullptr)
        return {};
      for (const clang::QualType argument : typeArguments(*specialization)) {
        Fact asked = which;
        if (shared(record))
          asked = argument.isConstQualified() ? Fact::Frozen : Fact::Shareable;
        else
          asked = behindAsks(which, argument);
        if (shared(record) || apart(type))
          if (const clang::CXXRecordDecl *unfit =
                  fact(asked, argument) ? failing(asked, argument) : nullptr) {
            Reason found =
                reasonIn(ast.getCanonicalTagType(unfit), asked, depth + 1);
            if (found.base == nullptr)
              found.base = argument->getAsCXXRecordDecl();
            return found;
          }
        if (const Reason found = reasonIn(argument, asked, depth + 1))
          return found;
      }
      return {};
    }
    for (const clang::FieldDecl *field : record->fields()) {
      const bool frozenField = which != Fact::Frozen || !field->isMutable();
      if (frozenField ? fact(which, field->getType())
                      : shareable(field->getType()))
        continue;
      if (const Reason found = reasonIn(field->getType(), which, depth + 1);
          found && found.base != nullptr)
        return found;
      return {.base = nullptr, .in = record, .member = field};
    }
    for (const clang::CXXBaseSpecifier &base : record->bases())
      if (const Reason found = reasonIn(base.getType(), which, depth + 1))
        return found;
    return {};
  }

  /// An object of `type` has a destructor to run: changing it can end a
  /// borrow, and moving it leaves it moved.
  [[nodiscard]] bool holdsOwners(clang::QualType type) const {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr)
      return false;
    record = record->getDefinition();
    // (A lock's destructor does something on some systems, and it owns nothing
    // that a borrow could be into: RFC 0053, amendment 246.)
    if (record != nullptr && synchronizer(*record))
      return false;
    return record == nullptr || !record->hasTrivialDestructor() ||
           namedDerived(*record, [&](clang::QualType whole) {
             return holdsOwners(whole);
           });
  }

  /// An object of `type` owns something that a borrow could be into. (A
  /// `std::ostream` has a destructor, and gives out nothing it owns.)
  [[nodiscard]] bool lendsParts(clang::QualType type) const {
    if (!holdsOwners(type))
      return false;
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record =
        type.getNonReferenceType()->getAsCXXRecordDecl();
    record = record == nullptr ? nullptr : record->getDefinition();
    return record == nullptr || !isLibrary(*record) || libraryOwner(record) ||
           !record->isPolymorphic();
  }

  /// A member function of `record`, a library class, returns a view
  /// (`std::ostringstream::view`).
  [[nodiscard]] bool givesViews(const clang::CXXRecordDecl &record) {
    const clang::CXXRecordDecl *defined = record.getDefinition();
    return defined == nullptr ||
           llvm::any_of(defined->methods(),
                        [&](const clang::CXXMethodDecl *method) {
                          return viewClass(method->getReturnType()
                                               .getNonReferenceType()
                                               ->getAsCXXRecordDecl());
                        }) ||
           llvm::any_of(defined->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          const auto *of = base.getType()->getAsCXXRecordDecl();
                          return of != nullptr && givesViews(*of);
                        });
  }

  /// The member that makes an object of `type` hold a borrow: in it, in a
  /// base, or in what a library template of it holds.
  [[nodiscard]] const clang::FieldDecl *borrowingMember(clang::QualType type,
                                                        unsigned depth = 0) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr || depth > 8 || !tracked(type))
      return nullptr;
    if (isLibrary(*record)) {
      if (const auto *specialization =
              llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record))
        for (const clang::QualType argument : typeArguments(*specialization))
          if (const clang::FieldDecl *found =
                  borrowingMember(argument, depth + 1))
            return found;
      return nullptr;
    }
    for (const clang::FieldDecl *field : record->fields())
      if (pointerLike(field->getType()) || tracked(field->getType())) {
        const clang::FieldDecl *inner =
            borrowingMember(field->getType(), depth + 1);
        return inner != nullptr ? inner : field;
      }
    for (const clang::CXXBaseSpecifier &base : record->bases())
      if (const clang::FieldDecl *found =
              borrowingMember(base.getType(), depth + 1))
        return found;
    return nullptr;
  }

  /// The member through which an object of `type` may refer to what one of type
  /// `owner` owns, wherever it is in what the first holds or shares: the name,
  /// a `std::string_view`, of a scope that the values of a program share. Or
  /// else one with callables, which may have captured it.
  [[nodiscard]] const clang::FieldDecl *memberInto(clang::QualType type,
                                                   clang::QualType owner) {
    for (const bool callables : {false, true}) {
      llvm::SmallPtrSet<const clang::CXXRecordDecl *, 8> visited;
      if (const clang::FieldDecl *found =
              memberInto(type, owner, visited, callables))
        return found;
    }
    return nullptr;
  }
  [[nodiscard]] const clang::FieldDecl *
  memberInto(clang::QualType type, clang::QualType owner,
             llvm::SmallPtrSetImpl<const clang::CXXRecordDecl *> &visited,
             bool callables) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr || !tracked(type) || !visited.insert(record).second)
      return nullptr;
    if (isLibrary(*record)) {
      if (const auto *specialization =
              llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record))
        for (const clang::QualType argument : typeArguments(*specialization))
          if (const clang::FieldDecl *found =
                  memberInto(argument, owner, visited, callables))
            return found;
      return nullptr;
    }
    for (const clang::FieldDecl *field : record->fields()) {
      const clang::QualType held = field->getType();
      if (!pointerLike(held) && !tracked(held))
        continue;
      if (const clang::FieldDecl *inner =
              memberInto(held, owner, visited, callables))
        return inner;
      if (callables) {
        // (`std::vector<std::function<void()>>`)
        clang::QualType kept = held;
        for (unsigned step = 0; step < 4 && !anyCallable(kept); ++step) {
          const auto *library =
              llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
                  kept->getAsCXXRecordDecl());
          if (library == nullptr || !isLibrary(*library) ||
              typeArguments(*library).empty())
            break;
          kept = typeArguments(*library).front();
        }
        if (anyCallable(kept) && erased(kept))
          return field;
        continue;
      }
      llvm::SmallVector<clang::QualType, 4> named;
      if (pointerLike(held))
        named.push_back(held->getPointeeType());
      else if (!pureView(held) || !pointees(held, named))
        continue;
      if (llvm::any_of(named, [&](clang::QualType target) {
            return reaches(owner, target);
          }))
        return field;
    }
    for (const clang::CXXBaseSpecifier &base : record->bases())
      if (const clang::FieldDecl *found =
              memberInto(base.getType(), owner, visited, callables))
        return found;
    return nullptr;
  }

  /// A class whose objects hold a borrow.
  [[nodiscard]] bool viewClass(const clang::CXXRecordDecl *record) {
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr)
      return false;
    return coroutineClass(record) || held(views, record, [&] {
             return computeView(*record) || declaresBorrows(*record);
           });
  }

  /// RFC 0073 §1: an object of `record` runs a coroutine: the class is one that
  /// a coroutine may return (it has a `promise_type`), or it holds a handle of
  /// one of a known promise (an iterator, an awaiter). What it refers to is
  /// what the coroutine was given, which its members do not show.
  [[nodiscard]] static bool coroutineClass(const clang::CXXRecordDecl *record) {
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr || record->isDependentContext())
      return false;
    if (promiseOf(*record) != nullptr)
      return true;
    return !isStandard(*record) &&
           (llvm::any_of(record->fields(),
                         [](const clang::FieldDecl *field) {
                           return runsPromise(field->getType());
                         }) ||
            llvm::any_of(
                record->bases(), [](const clang::CXXBaseSpecifier &base) {
                  return coroutineClass(base.getType()->getAsCXXRecordDecl());
                }));
  }
  /// §1: an object of `type`, which a coroutine returns, owns the coroutine: it
  /// keeps its handle, and has a destructor.
  [[nodiscard]] static bool ownsCoroutine(clang::QualType type) {
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    return record != nullptr && !record->isDependentContext() &&
           promiseOf(*record) != nullptr && !record->hasTrivialDestructor() &&
           keepsHandle(*record);
  }
  [[nodiscard]] static bool keepsHandle(const clang::CXXRecordDecl &record) {
    const clang::CXXRecordDecl *defined = record.getDefinition();
    return defined != nullptr &&
           (llvm::any_of(defined->fields(),
                         [](const clang::FieldDecl *field) {
                           return runsPromise(field->getType());
                         }) ||
            llvm::any_of(
                defined->bases(), [](const clang::CXXBaseSpecifier &base) {
                  const auto *of = base.getType()->getAsCXXRecordDecl();
                  return of != nullptr && keepsHandle(*of);
                }));
  }
  /// `record`'s own `promise_type`.
  [[nodiscard]] static const clang::CXXRecordDecl *
  promiseOf(const clang::CXXRecordDecl &record) {
    const clang::ASTContext &ast = record.getASTContext();
    for (const clang::NamedDecl *found :
         record.lookup(&ast.Idents.get("promise_type")))
      if (const auto *type = llvm::dyn_cast<clang::TypeDecl>(found))
        if (const clang::CXXRecordDecl *promise =
                ast.getTypeDeclType(type)->getAsCXXRecordDecl())
          return promise->getDefinition();
    return nullptr;
  }
  /// `type` is a `std::coroutine_handle` of a promise's class.
  [[nodiscard]] static bool runsPromise(clang::QualType type) {
    const auto *handle =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type->getAsCXXRecordDecl());
    return handle != nullptr && tableIs(type, "coroutine") &&
           !typeArguments(*handle).empty() &&
           typeArguments(*handle).front()->isRecordType();
  }
  /// RFC 0073 §4: a coroutine that returns `type` gives its caller values as it
  /// goes on (`co_yield`), and what it was given as `const` does not change in
  /// between.
  [[nodiscard]] static bool generates(clang::QualType type) {
    const clang::CXXRecordDecl *record =
        type.getNonReferenceType()->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    const clang::CXXRecordDecl *promise =
        record == nullptr ? nullptr : promiseOf(*record);
    return promise != nullptr && givesValues(*promise);
  }
  [[nodiscard]] static bool givesValues(const clang::CXXRecordDecl &promise) {
    const clang::CXXRecordDecl *defined = promise.getDefinition();
    return defined != nullptr &&
           (!defined->lookup(&promise.getASTContext().Idents.get("yield_value"))
                 .empty() ||
            llvm::any_of(
                defined->bases(), [](const clang::CXXBaseSpecifier &base) {
                  const auto *of = base.getType()->getAsCXXRecordDecl();
                  return of != nullptr && givesValues(*of);
                }));
  }
  /// An object of `type` runs coroutines: it, a part of it, an element.
  [[nodiscard]] bool holdsCoroutine(clang::QualType type, unsigned depth = 0) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr || depth > Deepest)
      return false;
    if (coroutineClass(record))
      return true;
    return held(coroutines, record, [&] {
      if (isStandard(*record)) {
        const auto *made =
            llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
        return made != nullptr && !tableIs(type, "coroutine") &&
               llvm::any_of(typeArguments(*made), [&](clang::QualType each) {
                 return holdsCoroutine(each, depth + 1);
               });
      }
      return llvm::any_of(record->bases(),
                          [&](const clang::CXXBaseSpecifier &base) {
                            return holdsCoroutine(base.getType(), depth + 1);
                          }) ||
             llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
               return !field->getType()->isReferenceType() &&
                      holdsCoroutine(field->getType(), depth + 1);
             });
    });
  }

  /// RFC 0053, amendment 113: whether the borrows that objects of `record` hold
  /// are in a class that a file which includes `record`'s may not see
  /// (`struct Impl;`), and no function of `record` says that it keeps one.
  [[nodiscard]] bool hidesBorrows(const clang::CXXRecordDecl *record) {
    if (record != nullptr)
      record = record->getDefinition();
    return record != nullptr && viewClass(record) && !showsBorrows(*record);
  }
  /// `viewClass`, as a file that includes no more than `record`'s sees it.
  [[nodiscard]] bool showsBorrows(const clang::CXXRecordDecl &record) {
    const auto shows = [&](const auto &self,
                           const clang::CXXRecordDecl *part) -> bool {
      if (part != nullptr)
        part = part->getDefinition();
      if (part == nullptr)
        return false;
      if (coroutineClass(part))
        return true;
      // (Of a `std::unique_ptr<Impl>`, what it is made with.)
      if (isLibrary(*part))
        return computeView(*part, [&](const clang::CXXRecordDecl *inner) {
          return self(self, inner);
        });
      return !hiddenFrom(record, *part) && showsBorrows(*part);
    };
    return coroutineClass(&record) || held(shown, &record, [&] {
             return declaresBorrows(record) ||
                    computeView(record, [&](const clang::CXXRecordDecl *part) {
                      return shows(shows, part);
                    });
           });
  }
  /// Whether `record` has a part that is not defined where it is, and a member
  /// function that keeps a view that it is given (`WEAVEC_ESCAPES`).
  [[nodiscard]] bool declaresBorrows(const clang::CXXRecordDecl &record) {
    const auto keeps = [&](const clang::Decl *declared) {
      const auto *function = llvm::dyn_cast<clang::CXXMethodDecl>(declared);
      if (function == nullptr || function->isStatic())
        return false;
      return llvm::any_of(
          function->parameters(), [&](const clang::ParmVarDecl *parameter) {
            const clang::QualType type = parameter->getType();
            return hasAnnotation(annotationsOf(type, ast), EscapesAnnotation) &&
                   type.getNonReferenceType()->getAsCXXRecordDecl() !=
                       &record &&
                   (pointerLike(type) || viewClass(type->getAsCXXRecordDecl()));
          });
    };
    if (!llvm::any_of(record.decls(), keeps))
      return false;
    bool hides = false;
    const auto look = [&](const auto &self,
                          const clang::CXXRecordDecl *part) -> bool {
      const clang::CXXRecordDecl *defined =
          part == nullptr ? nullptr : part->getDefinition();
      if (defined != nullptr && isLibrary(*defined))
        (void)computeView(*defined, [&](const clang::CXXRecordDecl *inner) {
          return self(self, inner);
        });
      else
        hides = hides || (part != nullptr &&
                          (defined == nullptr || hiddenFrom(record, *defined)));
      return hides;
    };
    (void)computeView(record, [&](const clang::CXXRecordDecl *part) {
      return look(look, part);
    });
    return hides;
  }
  /// Whether a file that includes `record`'s may not see the definition of
  /// `part`: it is in another file, which `record`'s does not include, and
  /// somebody declared it without its definition.
  [[nodiscard]] bool hiddenFrom(const clang::CXXRecordDecl &record,
                                const clang::CXXRecordDecl &part) const {
    const clang::SourceManager &sources = ast.getSourceManager();
    const auto fileOf = [&](const clang::Decl &declared) {
      return sources.getFileID(sources.getExpansionLoc(declared.getLocation()));
    };
    if (isLibrary(part))
      return false;
    const clang::CXXRecordDecl *pattern =
        part.getTemplateInstantiationPattern();
    const clang::CXXRecordDecl &written = pattern != nullptr ? *pattern : part;
    const clang::FileID home = fileOf(record);
    const clang::FileID defined = fileOf(written);
    for (clang::FileID file = defined; file.isValid();
         file = sources.getFileID(sources.getIncludeLoc(file)))
      if (file == home)
        return false;
    return llvm::any_of(written.redecls(), [&](const clang::TagDecl *each) {
      return !each->isThisDeclarationADefinition() && fileOf(*each) != defined;
    });
  }

  /// RFC 0053 §1: a callable type: a lambda, an erased callable, any class
  /// with a call operator (a functor, a binder), a pointer to one, or a
  /// pointer to a member function.
  [[nodiscard]] static bool anyCallable(clang::QualType type) {
    type = type.getNonReferenceType();
    if (type->isPointerType())
      type = type->getPointeeType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr)
      return type->isMemberFunctionPointerType();
    return hasCallOperator(record);
  }
  [[nodiscard]] static bool hasCallOperator(const clang::CXXRecordDecl *record,
                                            unsigned depth = 0) {
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr || depth > 8)
      return false;
    for (const clang::Decl *declared : record->decls()) {
      const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(declared);
      if (const auto *generic =
              llvm::dyn_cast<clang::FunctionTemplateDecl>(declared))
        method =
            llvm::dyn_cast<clang::CXXMethodDecl>(generic->getTemplatedDecl());
      if (method != nullptr &&
          method->getOverloadedOperator() == clang::OO_Call)
        return true;
    }
    return llvm::any_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return hasCallOperator(
                              base.getType()->getAsCXXRecordDecl(), depth + 1);
                        });
  }

  /// A pointer or reference (not to a function), as the type of a local, a
  /// parameter or a result.
  [[nodiscard]] static bool pointerLike(clang::QualType type) {
    if (type->isReferenceType())
      return !type->getPointeeType()->isFunctionType();
    return type->isPointerType() && !type->isFunctionPointerType();
  }

  /// §2: a view, as the type of a local, a parameter or a result.
  [[nodiscard]] bool view(clang::QualType type) {
    return pointerLike(type) || viewClass(type->getAsCXXRecordDecl());
  }

  /// §2: a library class the table marks `erased`, or a library template
  /// with one among its arguments (a vector of callbacks).
  [[nodiscard]] bool erased(clang::QualType type) {
    const clang::CXXRecordDecl *record =
        type.getNonReferenceType()->getAsCXXRecordDecl();
    if (record == nullptr || !isLibrary(*record))
      return false;
    record = record->getCanonicalDecl();
    if (const auto found = erasures.find(record); found != erasures.end())
      return found->second;
    erasures[record] = false;
    bool erases =
        core::LibrarySpec::shipped().classIs(qualifiedName(*record), "erased");
    // (A `std::shared_ptr<void>` destroys what it owns, whatever that is.)
    const bool shares = classIs(*record, "shared");
    if (const auto *specialization =
            llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
        specialization != nullptr && !erases)
      for (const clang::TemplateArgument &argument :
           specialization->getTemplateArgs().asArray())
        erases |= argument.getKind() == clang::TemplateArgument::Type &&
                  (erased(argument.getAsType()) ||
                   (shares && argument.getAsType()->isVoidType()));
    erasures[record] = erases;
    return erases;
  }

  /// An object of `type` is erased, or a class of the program with a base or
  /// a member that is.
  [[nodiscard]] bool holdsErased(clang::QualType type, unsigned depth = 0) {
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    if (erased(type))
      return true;
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || record->getDefinition() == nullptr || depth > 8)
      return false;
    record = record->getDefinition();
    if (isLibrary(*record)) {
      const auto *specialization =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      // (libc++'s iterator of a `std::vector` names its elements only by a
      // pointer; libstdc++'s names the container too.)
      const bool position =
          !record->lookup(&ast.Idents.get("iterator_category")).empty();
      return specialization != nullptr &&
             llvm::any_of(typeArguments(*specialization),
                          [&](clang::QualType argument) {
                            if (position && argument->isPointerType())
                              argument = argument->getPointeeType();
                            return holdsErased(argument, depth + 1);
                          });
    }
    return llvm::any_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return holdsErased(base.getType(), depth + 1);
                        }) ||
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             return !field->getType()->isReferenceType() &&
                    holdsErased(field->getType(), depth + 1);
           });
  }

  /// Whether an object of type `one` can be what a reference or pointer
  /// to `other` names: the same type, or one derived from it or a base.
  [[nodiscard]] static bool related(clang::QualType one,
                                    clang::QualType other) {
    other = other.getNonReferenceType();
    if (other->isPointerType())
      other = other->getPointeeType();
    one = one.getNonReferenceType();
    if (clang::ASTContext::hasSameUnqualifiedType(one, other))
      return true;
    const clang::CXXRecordDecl *derived = one->getAsCXXRecordDecl();
    const clang::CXXRecordDecl *base = other->getAsCXXRecordDecl();
    return derived != nullptr && base != nullptr && derived->hasDefinition() &&
           base->hasDefinition() &&
           (derived->isDerivedFrom(base) || base->isDerivedFrom(derived));
  }

  /// §7, RFC 0052 §6 (D7): whether an object of class `record` can keep a
  /// borrow of an object of type `given` it is made from: one of its
  /// borrowing members (a reference; a pointer of a class that is not an
  /// owner, or one marked WEAVEC_BORROWED; in a member, a base, or a block
  /// an owner keeps) names a type `given` reaches; or it erases what it
  /// holds. The library's classes are read as the program's are.
  [[nodiscard]] bool mayBorrow(const clang::CXXRecordDecl *record,
                               clang::QualType given) {
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr)
      return true;
    given = given.getNonReferenceType().getCanonicalType().getUnqualifiedType();
    const auto key = std::make_pair(record, given.getTypePtr());
    if (const auto found = borrowsOf.find(key); found != borrowsOf.end())
      return found->second;
    if (coroutineClass(record) || declaresBorrows(*record) ||
        madeBorrowing(*record, given))
      return borrowsOf[key] = true;
    Seen seen;
    const bool answer = keepsBorrow(record, given, seen, 0, false);
    borrowsOf[key] = answer;
    return answer;
  }

  /// RFC 0053, amendment 171: `mayBorrow`, as a file that includes no more than
  /// `record`'s sees it: a part that another file defines shows nothing. A
  /// constructor that keeps what it is given where this answers no says so, or
  /// is an error where it is defined; so its callers ask this too.
  [[nodiscard]] bool mayBorrowShown(const clang::CXXRecordDecl &record,
                                    clang::QualType given) {
    given = given.getNonReferenceType().getCanonicalType().getUnqualifiedType();
    if (coroutineClass(&record) || declaresBorrows(record) ||
        madeBorrowing(record, given))
      return true;
    const llvm::SaveAndRestore<const clang::CXXRecordDecl *> from(shownFrom,
                                                                  &record);
    Seen seen;
    return keepsBorrow(&record, given, seen, 0, false);
  }

  /// RFC 0053, amendment 271: the same by the types as they are written: what a
  /// class derived from one of them may hold is none of it.
  [[nodiscard]] bool mayBorrowWritten(const clang::CXXRecordDecl &record,
                                      clang::QualType given) {
    const llvm::SaveAndRestore<bool> as(asWritten, true);
    return mayBorrowShown(record, given);
  }

  /// RFC 0053, amendment 126: a constructor of `record`, a class of the
  /// program, says that the object borrows what an object of type `given` is
  /// passed for (WEAVEC_LIFETIMEBOUND), which its members do not show.
  [[nodiscard]] bool madeBorrowing(const clang::CXXRecordDecl &record,
                                   clang::QualType given) {
    given = given.getNonReferenceType();
    if (isLibrary(record))
      return false;
    const auto borrows = [&](const clang::ParmVarDecl *parameter) {
      if (!parameter->hasAttr<clang::LifetimeBoundAttr>())
        return false;
      const clang::QualType type = parameter->getType();
      if (type->isReferenceType() || type->isPointerType())
        return related(type->getPointeeType(), given);
      const clang::CXXRecordDecl *view = type->getAsCXXRecordDecl();
      return view != nullptr && view != &record && mayBorrow(view, given);
    };
    return llvm::any_of(record.ctors(), [&](const auto *made) {
      return !made->isCopyOrMoveConstructor() &&
             llvm::any_of(made->parameters(), borrows);
    });
  }

  /// RFC 0052 §6: whether an object of class `record` can keep a borrow
  /// of what a view of type `given` points to: of a type one of the view's
  /// borrowing members names. An erased view points anywhere.
  [[nodiscard]] bool mayBorrowThrough(const clang::CXXRecordDecl *record,
                                      clang::QualType given) {
    llvm::SmallVector<clang::QualType, 4> named;
    if (!pointees(given, named))
      return true;
    // RFC 0053 §5: or keep copies of the view's elements, which point
    // where they do (a vector made from a list of pointers or of
    // reference wrappers).
    // (Each type once: the classes of a graph all point to each other.)
    llvm::SmallPtrSet<const clang::Type *, 16> seen;
    llvm::SmallVector<clang::QualType, 4> next;
    for (unsigned depth = 0; depth <= 4 && !named.empty(); ++depth) {
      next.clear();
      for (const clang::QualType pointee : named) {
        if (!seen.insert(pointee.getCanonicalType().getTypePtr()).second)
          continue;
        const clang::CXXRecordDecl *of = pointee->getAsCXXRecordDecl();
        if (mayBorrow(record, pointee) ||
            (pointee->isPointerType() && !pointee->isFunctionPointerType() &&
             mayBorrow(record, pointee->getPointeeType())) ||
            // (By the classes as they are written: what a derived class adds
            // is hidden, as it is for a pointer, and its maker says so.)
            (of != nullptr && borrowing(of) &&
             reachesWritten(ast.getCanonicalTagType(record), pointee)))
          return true;
        // (Or of what the elements hold: a map makes its own pairs from
        // those of a list.)
        if (of != nullptr && depth < 4 && tracked(pointee) &&
            !pointees(pointee, next))
          return true;
      }
      std::swap(named, next);
    }
    return false;
  }

  /// Amendment 89: whether an object of `type`, or one it leads to by a
  /// reference or a pointer that may change it, has a place for a copy of a
  /// view of type `given`. A stream has none, whatever it is derived from; nor
  /// has a callable, which keeps no borrow of a parameter (§5.3), or what the
  /// library makes for a call of the program (amendment 120).
  /// `exact`: the object is of the class itself, as a member function that is
  /// not virtual knows it (amendment 160).
  [[nodiscard]] bool keepsSomewhere(clang::QualType type, clang::QualType given,
                                    bool exact = false) {
    llvm::SmallPtrSet<const clang::CXXRecordDecl *, 8> seen;
    return keepsSomewhere(type, given, seen, 0, exact);
  }
  [[nodiscard]] bool
  keepsSomewhere(clang::QualType type, clang::QualType given,
                 llvm::SmallPtrSetImpl<const clang::CXXRecordDecl *> &seen,
                 unsigned depth, bool exact = false) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    if (type->isPointerType())
      return !type->getPointeeType()->isFunctionType() &&
             !type->getPointeeType()->isArithmeticType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr)
      return !type->isArithmeticType() && !type->isEnumeralType();
    record = record->getDefinition();
    if (record != nullptr && isLibrary(*record) &&
        (tableIs(type, "context") ||
         (anyCallable(type) && !anyCallable(given))))
      return false;
    // (A node of a list leads to another.)
    if (record != nullptr && !seen.insert(record).second)
      return false;
    if (record == nullptr || depth > 24 || erased(type) ||
        (mayDerive(*record) && !exact) || declaresBorrows(*record))
      return true;
    if (isLibrary(*record) && record->isPolymorphic() &&
        !llvm::isa<clang::ClassTemplateSpecializationDecl>(record))
      return true;
    if (isLibrary(*record) && record->isPolymorphic())
      return llvm::any_of(
          typeArguments(
              *llvm::cast<clang::ClassTemplateSpecializationDecl>(record)),
          [&](clang::QualType argument) {
            return (argument->isPointerType() || tracked(argument)) &&
                   keepsSomewhere(argument, given, seen, depth + 1);
          });
    if (hasPlace(*record, given))
      return true;
    llvm::SmallVector<clang::QualType, 4> named;
    return !leadsTo(type, named) ||
           llvm::any_of(named, [&](clang::QualType pointee) {
             return !pointee.isConstQualified() &&
                    keepsSomewhere(pointee, given, seen, depth + 1);
           });
  }

  /// `pointees`, but for the callables that a class of the program has among
  /// its members.
  [[nodiscard]] bool leadsTo(clang::QualType type,
                             llvm::SmallVectorImpl<clang::QualType> &named,
                             unsigned depth = 0) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || record->getDefinition() == nullptr || depth > 6)
      return pointees(type, named);
    if (isLibrary(*record))
      return callables(type) || pointees(type, named);
    const auto member = [&](clang::QualType each) {
      if (!each->isReferenceType())
        return leadsTo(each, named, depth + 1);
      named.push_back(each->getPointeeType());
      return true;
    };
    record = record->getDefinition();
    return llvm::all_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return member(base.getType());
                        }) &&
           llvm::all_of(record->fields(), [&](const clang::FieldDecl *field) {
             return member(field->getType());
           });
  }

  /// A callable of the library, or a container of those alone (amendment 221).
  [[nodiscard]] bool callables(clang::QualType type, unsigned depth = 0) {
    const auto *made =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type->getAsCXXRecordDecl());
    if (made == nullptr || !isLibrary(*made) || depth > 6)
      return false;
    return anyCallable(type) ||
           (holdsErased(type) && !pureView(type) &&
            llvm::all_of(typeArguments(*made), [&](clang::QualType each) {
              return callables(each, depth + 1);
            }));
  }

  /// `mayBorrowThrough`, but for the callables that a class of the program
  /// has among its members.
  [[nodiscard]] bool hasPlace(const clang::CXXRecordDecl &record,
                              clang::QualType given, unsigned depth = 0) {
    if (isLibrary(record) || record.getDefinition() == nullptr || depth > 6)
      return mayBorrowThrough(&record, given);
    const auto member = [&](clang::QualType type) {
      while (const clang::ArrayType *array = ast.getAsArrayType(type))
        type = array->getElementType();
      if (type->isReferenceType() || type->isPointerType()) {
        llvm::SmallVector<clang::QualType, 4> named;
        return !type->getPointeeType()->isFunctionType() &&
               (!pointees(given, named) ||
                llvm::any_of(named, [&](clang::QualType each) {
                  return reachesObject(each, type->getPointeeType());
                }));
      }
      const clang::CXXRecordDecl *of = type->getAsCXXRecordDecl();
      return of != nullptr && !callables(type) &&
             hasPlace(*of, given, depth + 1);
    };
    const clang::CXXRecordDecl &defined = *record.getDefinition();
    return llvm::any_of(defined.bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return member(base.getType());
                        }) ||
           llvm::any_of(defined.fields(), [&](const clang::FieldDecl *field) {
             return member(field->getType());
           });
  }

  /// Amendment 107: a struct of the program that holds borrows only in
  /// references, to objects that keep none: nothing it is given to can store a
  /// view in it.
  [[nodiscard]] bool onlyRefers(clang::QualType type) {
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || record->getDefinition() == nullptr ||
        isLibrary(*record))
      return false;
    record = record->getDefinition();
    return !record->isUnion() && !record->isLambda() &&
           !record->isPolymorphic() && record->getNumBases() == 0 &&
           !declaresBorrows(*record) &&
           llvm::all_of(record->fields(), [&](const clang::FieldDecl *field) {
             const clang::QualType member = field->getType();
             if (!member->isReferenceType())
               return !member->isPointerType() && !tracked(member) &&
                      !holdsErased(member);
             const clang::QualType to = member->getPointeeType();
             return !to->isPointerType() && !holdsErased(to) &&
                    (to.isConstQualified() ? !holdsMutable(to)
                                           : !keepsSomewhere(to, type));
           });
  }

  /// Amendment 91: whether an object of `type` refers to one, by a reference
  /// or a pointer that may change it, that has a place for a copy of a view of
  /// type `given`: `struct Names { std::vector<std::string_view> &all; }`.
  [[nodiscard]] bool leadsToPlace(clang::QualType type, clang::QualType given) {
    llvm::SmallVector<clang::QualType, 4> of;
    llvm::SmallVector<clang::QualType, 4> named;
    if (!pointees(given, of) || !pointees(type, named))
      return false;
    const auto place = [&](clang::QualType kept) {
      return llvm::any_of(of, [&](clang::QualType what) {
        return related(what, kept) || reachesObject(what, kept);
      });
    };
    // (Each class once: those of a graph all point to each other.)
    llvm::SmallPtrSet<const clang::Type *, 16> seen;
    for (std::size_t i = 0; i < named.size(); ++i) {
      const clang::QualType to = named[i];
      if (to.isConstQualified() || to->isPointerType() ||
          to->getAsCXXRecordDecl() == nullptr ||
          !seen.insert(to.getCanonicalType().getTypePtr()).second)
        continue;
      llvm::SmallVector<clang::QualType, 4> kept;
      const bool known = pointees(to, kept);
      if (known && tracked(to) && llvm::any_of(kept, place))
        return true;
      if (known)
        llvm::append_range(named, kept);
    }
    return false;
  }

  /// §5: a member function the table says resets its object. The row
  /// names the class of the object; the library may declare the function
  /// in a base (libc++'s `optional`, libstdc++'s `shared_ptr`).
  [[nodiscard]] static bool resets(const clang::CXXMethodDecl &method,
                                   clang::QualType object) {
    return memberIs(method, object, "resets");
  }

  /// The table's row for the class of `object`, or for the one that declares
  /// `method`, lists it under `clause`.
  [[nodiscard]] static bool memberIs(const clang::CXXMethodDecl &method,
                                     clang::QualType object,
                                     llvm::StringRef clause) {
    if (method.getIdentifier() == nullptr &&
        method.getOverloadedOperator() != clang::OO_Subscript)
      return false;
    const std::string name = method.getNameAsString();
    if (!object.isNull() && object->isPointerType())
      object = object->getPointeeType();
    const clang::CXXRecordDecl *of =
        object.isNull() ? nullptr
                        : object.getNonReferenceType()->getAsCXXRecordDecl();
    const auto listed = [&](const clang::CXXRecordDecl *record) {
      return record != nullptr && isLibrary(*record) &&
             core::LibrarySpec::shipped().classMember(qualifiedName(*record),
                                                      clause.str(), name);
    };
    return listed(of) || listed(method.getParent());
  }

  /// Whether a borrow can point into an object of `type`: it is, or holds,
  /// one of the library's owners, a shared pointer, a view or an erased
  /// object. A `std::mutex` has a destructor and lends nothing.
  [[nodiscard]] bool lends(clang::QualType type, unsigned depth = 0) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr)
      return false;
    record = record->getDefinition();
    if (record == nullptr || depth > 8)
      return true;
    if (isLibrary(*record)) {
      if (record->hasAttr<clang::OwnerAttr>() || shared(record) ||
          viewClass(record) || erased(type))
        return true;
      const auto *specialization =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      return specialization != nullptr &&
             llvm::any_of(specialization->getTemplateArgs().asArray(),
                          [&](const clang::TemplateArgument &argument) {
                            return argument.getKind() ==
                                       clang::TemplateArgument::Type &&
                                   lends(argument.getAsType(), depth + 1);
                          });
    }
    return llvm::any_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return lends(base.getType(), depth + 1);
                        }) ||
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             return lends(field->getType(), depth + 1);
           });
  }

  /// A library class template of a `pointee` whose object says its storage
  /// as bytes: libstdc++'s `std::variant` of a class with a destructor,
  /// before C++20.
  [[nodiscard]] bool saysBytes(clang::QualType type, clang::QualType pointee) {
    const auto *specialization =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type.getNonReferenceType()->getAsCXXRecordDecl());
    return specialization != nullptr && isLibrary(*specialization) &&
           (contains(type, ast.UnsignedCharTy) || contains(type, ast.CharTy)) &&
           llvm::any_of(typeArguments(*specialization),
                        [&](clang::QualType argument) {
                          return contains(argument, pointee);
                        });
  }

  /// RFC 0045 §7: a `pointee` inside an object of `type` may be in storage
  /// that changes type in place: a union, in the object or in what it
  /// holds (a library template's arguments, a container's elements), with
  /// two members that are more than a one-character placeholder, one of
  /// which holds a `pointee` (a variant's alternative; a short string's
  /// characters beside a long one's pointer, or, in libstdc++, its
  /// capacity, which the library's own code believes). Structural; an
  /// optional, whose union holds one type, does not switch.
  [[nodiscard]] bool switchesFor(clang::QualType type,
                                 clang::QualType pointee) {
    const clang::CXXRecordDecl *first = recordIn(type);
    if (first == nullptr)
      return false;
    const auto key = [&](const clang::CXXRecordDecl *record) {
      return std::pair(record->getCanonicalDecl(),
                       pointee.getCanonicalType().getAsOpaquePtr());
    };
    if (const auto known = switching.find(key(first)); known != switching.end())
      return known->second;
    // (Each class once: a tree's nodes own nodes, by several members.)
    llvm::SetVector<const clang::CXXRecordDecl *> all;
    all.insert(first);
    const auto add = [&](clang::QualType part) {
      if (const clang::CXXRecordDecl *record = recordIn(part))
        all.insert(record);
    };
    // (What `add` finds is looked at too.)
    std::size_t next = 0;
    while (next < all.size())
      if (switchesHere(*all[next++], pointee, add))
        return switching[key(first)] = true;
    for (const clang::CXXRecordDecl *record : all)
      switching[key(record)] = false;
    return false;
  }
  /// RFC 0047, amendment 24: the aliased class of an object that `type`, a
  /// library's class, holds in storage that changes type in place (a
  /// `std::variant`'s alternative, or a member of one); null if there is none.
  [[nodiscard]] const clang::CXXRecordDecl *
  aliasedAlternative(clang::QualType type) {
    const auto *specialization =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            recordIn(type));
    if (specialization == nullptr || !isLibrary(*specialization))
      return nullptr;
    for (const clang::QualType argument : typeArguments(*specialization))
      if (const clang::CXXRecordDecl *held = aliasedPart(argument);
          held != nullptr && switchesFor(type, ast.getCanonicalTagType(held)))
        return held;
    return nullptr;
  }
  /// RFC 0068, amendment 5: an object of `type` may own one of an aliased
  /// class, or is one.
  [[nodiscard]] bool ownsAliased(clang::QualType type) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr)
      return false;
    if (const auto found = owningAliased.find(record);
        found != owningAliased.end())
      return found->second;
    // (Of a class that owns itself: what else it owns.)
    owningAliased[record] = false;
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
    const bool owns = aliased(record) || erased(type) ||
                      llvm::any_of(record->bases(),
                                   [&](const clang::CXXBaseSpecifier &base) {
                                     return ownsAliased(base.getType());
                                   }) ||
                      llvm::any_of(record->fields(),
                                   [&](const clang::FieldDecl *field) {
                                     return ownsAliased(field->getType());
                                   }) ||
                      (specialization != nullptr && isLibrary(*record) &&
                       llvm::any_of(typeArguments(*specialization),
                                    [&](clang::QualType argument) {
                                      return !argument->isPointerType() &&
                                             ownsAliased(argument);
                                    }));
    return owningAliased[record] = owns;
  }
  llvm::DenseMap<const clang::CXXRecordDecl *, bool> owningAliased;
  /// Amendment 5: the types of the blocks that wait while the function whose
  /// dataflow ran is running (`ownedTypes`).
  std::uint64_t waiting = 0;

  /// The aliased class of an object of `type`, or of a part of it.
  [[nodiscard]] const clang::CXXRecordDecl *aliasedPart(clang::QualType type,
                                                        unsigned depth = 0) {
    if (type->isReferenceType())
      return nullptr;
    const clang::CXXRecordDecl *record = recordIn(type);
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr || isLibrary(*record) || depth > 8)
      return nullptr;
    if (aliased(record))
      return record;
    for (const clang::CXXBaseSpecifier &base : record->bases())
      if (const auto *held = aliasedPart(base.getType(), depth + 1))
        return held;
    for (const clang::FieldDecl *field : record->fields())
      if (const auto *held = aliasedPart(field->getType(), depth + 1))
        return held;
    return nullptr;
  }
  /// RFC 0068 amendment 9: how many owners deep in an object of `type` the
  /// nearest object of an aliased class can be: 0 in its own bytes, 1 in a
  /// block that it owns. Never more than it is: what is not known counts as
  /// near.
  [[nodiscard]] unsigned nearestAliased(clang::QualType type) {
    llvm::SmallPtrSet<const clang::CXXRecordDecl *, 16> seen;
    llvm::SmallVector<clang::QualType, 8> here{type};
    llvm::SmallVector<clang::QualType, 8> below;
    unsigned level = 0;
    for (; !here.empty(); here = std::exchange(below, {}), ++level)
      while (!here.empty()) {
        clang::QualType each = here.pop_back_val().getNonReferenceType();
        while (const clang::ArrayType *array = ast.getAsArrayType(each))
          each = array->getElementType();
        if (each->isPointerType()) {
          here.push_back(each->getPointeeType());
          continue;
        }
        const clang::CXXRecordDecl *record = each->getAsCXXRecordDecl();
        if (record == nullptr ||
            !seen.insert(record->getCanonicalDecl()).second)
          continue;
        record = record->getDefinition();
        if (record == nullptr || aliased(record) ||
            (!isLibrary(*record) && derivable(*record)))
          return level;
        if (isLibrary(*record)) {
          llvm::SmallVector<clang::QualType, 4> parts;
          if (const auto *specialization =
                  llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(
                      record))
            parts = typeArguments(*specialization);
          // (A `std::function` may hold one; a list of them no nearer.)
          if (erased(each) && llvm::none_of(parts, [&](clang::QualType part) {
                return erased(part);
              }))
            return level;
          for (const clang::QualType argument : parts)
            (!apart(each) && ((tracked(each) && !libraryOwner(record)) ||
                              holdsInside(each, argument))
                 ? here
                 : below)
                .push_back(argument);
          continue;
        }
        for (const clang::CXXBaseSpecifier &base : record->bases())
          here.push_back(base.getType());
        for (const clang::FieldDecl *field : record->fields())
          here.push_back(field->getType());
      }
    return ~0U;
  }

  /// RFC 0068 amendment 3: whether an object of `type` may have one of an
  /// aliased class in its own bytes, which ends with it; not one that it keeps
  /// in a block.
  [[nodiscard]] bool endsWithAliased(clang::QualType type, unsigned depth = 0) {
    if (type->isReferenceType() || type->isPointerType())
      return false;
    const clang::CXXRecordDecl *record = recordIn(type);
    if (record == nullptr)
      return false;
    record = record->getDefinition();
    if (record == nullptr || depth > 8 || aliased(record) || erased(type))
      return true;
    if (isLibrary(*record)) {
      if (!record->lookup(&ast.Idents.get("allocator_type")).empty() ||
          apart(type) || shared(record))
        return false;
      if (const auto *specialization =
              llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
          specialization != nullptr &&
          llvm::any_of(typeArguments(*specialization),
                       [&](clang::QualType each) {
                         return endsWithAliased(each, depth + 1);
                       }))
        return true;
    }
    return llvm::any_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return endsWithAliased(base.getType(), depth + 1);
                        }) ||
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             return endsWithAliased(field->getType(), depth + 1);
           });
  }
  /// The class of a `type`, of its elements if it is an array.
  [[nodiscard]] const clang::CXXRecordDecl *
  recordIn(clang::QualType type) const {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    return type->getAsCXXRecordDecl();
  }
  llvm::DenseMap<std::pair<const clang::CXXRecordDecl *, void *>, bool>
      switching;
  /// `switchesFor`, of `written` itself: `add` is given the types of its parts.
  [[nodiscard]] bool
  switchesHere(const clang::CXXRecordDecl &written, clang::QualType pointee,
               llvm::function_ref<void(clang::QualType part)> add) {
    if (const std::optional<bool> character = holdsCharacter(written, pointee))
      return *character;
    const clang::CXXRecordDecl *record = written.getDefinition();
    if (record == nullptr)
      return false;
    if (record->isUnion()) {
      unsigned members = 0;
      bool holds = false;
      for (const clang::FieldDecl *field : record->fields()) {
        const clang::QualType member = field->getType();
        const clang::CXXRecordDecl *of = member->getAsCXXRecordDecl();
        if (member->isCharType() ||
            (of != nullptr && of->hasDefinition() && of->isEmpty()))
          continue;
        ++members;
        holds |= contains(member, pointee) || saysBytes(member, pointee);
      }
      if (members >= 2 && holds)
        return true;
    }
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
    if (specialization != nullptr && isLibrary(*record))
      for (const clang::TemplateArgument &argument :
           specialization->getTemplateArgs().asArray())
        if (argument.getKind() == clang::TemplateArgument::Type)
          add(argument.getAsType());
    for (const clang::CXXBaseSpecifier &base : record->bases())
      add(base.getType());
    for (const clang::FieldDecl *field : record->fields())
      add(field->getType());
    return false;
  }

  /// RFC 0047 §5.1: objects of the class are changed through pointers
  /// other objects keep: it, or a base, is WEAVEC_ALIASED.
  [[nodiscard]] static bool aliased(const clang::CXXRecordDecl *record,
                                    unsigned depth = 0) {
    if (record == nullptr || depth > 12)
      return false;
    // (`class WEAVEC_ALIASED Window;`, which another file defines: the link
    // compares the two. Amendment 14.)
    if (record->getDefinition() == nullptr)
      return hasAnnotate(*record->getMostRecentDecl(), AliasedAnnotation);
    record = record->getDefinition();
    return (
        hasAnnotate(*record, AliasedAnnotation) ||
        llvm::any_of(record->bases(), [&](const clang::CXXBaseSpecifier &base) {
          return aliased(base.getType()->getAsCXXRecordDecl(), depth + 1);
        }));
  }

  /// RFC 0068 §2: a value of `type` borrows nothing but whole objects of
  /// aliased classes: a pointer or a reference to one, a container of such
  /// pointers, a class whose members are (a handle).
  [[nodiscard]] bool refersToAliased(clang::QualType type) {
    if (type->isPointerType() || type->isLValueReferenceType())
      return aliased(type->getPointeeType()->getAsCXXRecordDecl());
    const auto key = std::make_pair(type.getCanonicalType().getTypePtr(),
                                    asWritten ? 1U : 0U);
    if (const auto found = referring.find(key); found != referring.end())
      return found->second;
    DeclSet<std::pair<const clang::CXXRecordDecl *, bool>> seen;
    const bool answer = refersToAliased(type, seen, /*apart=*/false, 0);
    referring[key] = answer;
    return answer;
  }
  /// (`seen`: the classes looked into, each once. All of them have to be such,
  /// so that one seen before says nothing more: a tree, `Node *parent;
  /// std::vector<std::unique_ptr<Node>> children;`. `apart`: the object is in a
  /// block of its own, where the place that it keeps in a list of such objects
  /// is a reference, as a pointer is: RFC 0068 amendment 6.)
  [[nodiscard]] bool
  refersToAliased(clang::QualType type,
                  DeclSet<std::pair<const clang::CXXRecordDecl *, bool>> &seen,
                  bool apart, unsigned depth) {
    if (type->isPointerType() || type->isLValueReferenceType())
      return aliased(type->getPointeeType()->getAsCXXRecordDecl());
    if (type->isReferenceType() || depth > Deepest)
      return false;
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    if (type->isPointerType())
      return refersToAliased(type, seen, apart, depth + 1);
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr || record->isLambda() || erased(type))
      return false;
    if (!seen.insert({record, apart}).second)
      return true;
    bool any = false;
    const auto refers = [&](clang::QualType part, bool below) {
      // (A container's allocator holds nothing.)
      const clang::CXXRecordDecl *of = part->getAsCXXRecordDecl();
      if (!tracked(part) ||
          (of != nullptr && of->hasDefinition() && of->isEmpty()))
        return true;
      any = true;
      return refersToAliased(part, seen, below, depth + 1);
    };
    if (isLibrary(*record)) {
      const auto *specialization =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      return specialization != nullptr &&
             (libraryOwner(record) || holdsParts(*specialization) ||
              shared(record)) &&
             llvm::all_of(typeArguments(*specialization),
                          [&](clang::QualType argument) {
                            return refers(argument,
                                          apart ||
                                              !holdsInside(type, argument));
                          }) &&
             any;
    }
    return !polymorphicHolder(type) &&
           llvm::all_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return refers(base.getType(), apart);
                        }) &&
           llvm::all_of(record->fields(),
                        [&](const clang::FieldDecl *field) {
                          return (apart && placeInList(field->getType())) ||
                                 refers(field->getType(), apart);
                        }) &&
           any;
  }
  /// `type` is declared as the iterator of a list or a tree of the library
  /// whose elements are objects of aliased classes, or owners of them
  /// (`std::list<std::unique_ptr<Node>>::iterator self;`).
  [[nodiscard]] bool placeInList(clang::QualType type) const {
    while (const auto *alias = type->getAs<clang::TypedefType>()) {
      const clang::TypedefNameDecl *declared = alias->getDecl();
      const auto *list = llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(
          declared->getDeclContext());
      if (list != nullptr && isLibrary(*list)) {
        Iterators iterators;
        nodeIterators(ast.getCanonicalTagType(list), iterators);
        return iterators.contains(
                   type.getCanonicalType().getUnqualifiedType().getTypePtr()) &&
               llvm::any_of(typeArguments(*list), [](clang::QualType element) {
                 const clang::CXXRecordDecl *of = element->getAsCXXRecordDecl();
                 const auto *owner = llvm::dyn_cast_or_null<
                     clang::ClassTemplateSpecializationDecl>(of);
                 return aliased(of) || (owner != nullptr && isLibrary(*owner) &&
                                        CxxKinds::apart(element) &&
                                        owner->getTemplateArgs()[0].getKind() ==
                                            clang::TemplateArgument::Type &&
                                        aliased(owner->getTemplateArgs()[0]
                                                    .getAsType()
                                                    ->getAsCXXRecordDecl()));
               });
      }
      type = declared->getUnderlyingType();
    }
    return false;
  }
  llvm::DenseMap<std::pair<const clang::Type *, unsigned>, bool> referring;

  /// A struct of the C library that a program holds and cannot look into: one
  /// that the headers only declare (`DIR`), or whose members all have reserved
  /// names (`FILE`). What such a handle keeps, the table says (`kept`).
  [[nodiscard]] static bool opaque(const clang::CXXRecordDecl &record) {
    if (!isLibrary(record) ||
        !record.getDeclContext()->getRedeclContext()->isTranslationUnit())
      return false;
    const clang::CXXRecordDecl *definition = record.getDefinition();
    return definition == nullptr ||
           (!definition->field_empty() &&
            llvm::all_of(definition->fields(),
                         [](const clang::FieldDecl *field) {
                           return field->getIdentifier() != nullptr &&
                                  field->getName().starts_with("_");
                         }));
  }

  /// RFC 0053, amendment 116: `method` keeps nothing of its object, neither
  /// its address nor a view of a part of it, but in what it returns: it, or
  /// one that it overrides, says `WEAVEC_BORROWED` after its parameter list.
  [[nodiscard]] static bool lendsObject(const clang::CXXMethodDecl &method) {
    return llvm::any_of(
               method.redecls(),
               [&](const clang::FunctionDecl *each) {
                 return hasAnnotation(
                     annotationsOf(each->getType(), method.getASTContext()),
                     BorrowedAnnotation);
               }) ||
           llvm::any_of(method.overridden_methods(),
                        [](const clang::CXXMethodDecl *base) {
                          return lendsObject(*base);
                        });
  }

  /// A class of the program that can be declared WEAVEC_ALIASED.
  [[nodiscard]] bool aliasable(const clang::CXXRecordDecl *record) {
    return record != nullptr && !isLibrary(*record) &&
           !switchesAny(ast.getCanonicalTagType(record));
  }

  /// RFC 0047 §5.2 (K): what an object of `type` owns holds storage that
  /// changes type in place, but for a string's characters: a union of two
  /// members that are more than placeholders, a callable or `std::any`
  /// that erases what it holds, or an owned object of a polymorphic class
  /// that is not aliased, whose derived class could hold one. `strings`:
  /// a string's characters count too (RFC 0047 §5.2, W).
  /// RFC 0052 §7: followed to any depth, each class once.
  [[nodiscard]] bool switchesAny(clang::QualType type, bool strings = false) {
    llvm::SmallPtrSet<const clang::CXXRecordDecl *, 16> seen;
    return switchesAny(type, strings, seen, 0);
  }
  /// The same, but for what stands in blocks of its own, whose class is not
  /// known: a block that is released may wait, while an object that lives
  /// changes at once (RFC 0053, amendment 249).
  [[nodiscard]] bool switchesInPlace(clang::QualType type) {
    llvm::SmallPtrSet<const clang::CXXRecordDecl *, 16> seen;
    return switchesAny(type, /*strings=*/false, seen, 0, /*hidden=*/false);
  }
  [[nodiscard]] bool
  switchesAny(clang::QualType type, bool strings,
              llvm::SmallPtrSetImpl<const clang::CXXRecordDecl *> &seen,
              unsigned depth, bool hidden = true) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || depth > Deepest ||
        !seen.insert(record->getCanonicalDecl()).second)
      return false;
    if (isLibrary(*record)) {
      const std::string name = qualifiedName(*record);
      const core::LibrarySpec &table = core::LibrarySpec::shipped();
      if (table.classMember(name, "strings", "c_str"))
        return strings;
      if (shared(record))
        return false;
      if (table.classIs(name, "erased") && !table.classIs(name, "thread") &&
          !table.classMember(name, "joins", "get"))
        return true;
      // A template not yet instantiated is known by its arguments.
      if (const auto *specialization =
              llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record))
        for (const clang::QualType argument : typeArguments(*specialization)) {
          const clang::CXXRecordDecl *of = argument->getAsCXXRecordDecl();
          if ((hidden && of != nullptr && of->hasDefinition() &&
               of->getDefinition()->isPolymorphic() && !isLibrary(*of) &&
               !aliased(of)) ||
              switchesAny(argument, strings, seen, depth + 1, hidden))
            return true;
        }
    }
    record = record->getDefinition();
    if (record == nullptr)
      return false;
    if (record->isUnion()) {
      unsigned members = 0;
      for (const clang::FieldDecl *field : record->fields()) {
        const clang::CXXRecordDecl *of = field->getType()->getAsCXXRecordDecl();
        const bool placeholder =
            of != nullptr && of->hasDefinition() && of->isEmpty();
        if (!field->getType()->isCharType() && !placeholder)
          ++members;
      }
      if (members >= 2)
        return true;
    }
    return llvm::any_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return switchesAny(base.getType(), strings, seen,
                                             depth + 1, hidden);
                        }) ||
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             return switchesAny(field->getType(), strings, seen, depth + 1,
                                hidden);
           });
  }

  /// RFC 0047 §5.2 (S): an object of `type` is or holds a library string.
  [[nodiscard]] static bool holdsString(clang::QualType type,
                                        unsigned depth = 0) {
    type = type.getNonReferenceType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || depth > 8 || !record->hasDefinition())
      return false;
    record = record->getDefinition();
    if (isLibrary(*record) && core::LibrarySpec::shipped().classMember(
                                  qualifiedName(*record), "strings", "c_str"))
      return true;
    if (const auto *specialization =
            llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
        specialization != nullptr && isLibrary(*record))
      return llvm::any_of(typeArguments(*specialization),
                          [&](clang::QualType argument) {
                            return holdsString(argument, depth + 1);
                          });
    return llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
      return holdsString(field->getType(), depth + 1);
    });
  }

  /// A `pointee` that a string of class `record` holds: a character. No
  /// function of a string gives a pointer to its size or its capacity
  /// (RFC 0045, amendment 21). Empty for a class that is no string.
  [[nodiscard]] static std::optional<bool>
  holdsCharacter(const clang::CXXRecordDecl &record, clang::QualType pointee) {
    if (!isLibrary(record) || !core::LibrarySpec::shipped().classMember(
                                  qualifiedName(record), "strings", "c_str"))
      return std::nullopt;
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&record);
    if (specialization == nullptr)
      return std::nullopt;
    const llvm::SmallVector<clang::QualType, 4> arguments =
        typeArguments(*specialization);
    return arguments.empty() || clang::ASTContext::hasSameUnqualifiedType(
                                    arguments.front(), pointee);
  }

  /// An object of `type` is, or holds as a member, an element or a base, a
  /// `pointee`.
  [[nodiscard]] bool contains(clang::QualType type, clang::QualType pointee,
                              unsigned depth = 0) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    if (clang::ASTContext::hasSameUnqualifiedType(type, pointee))
      return true;
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || depth > Deepest)
      return false;
    if (const std::optional<bool> character = holdsCharacter(*record, pointee))
      return *character;
    record = record->getDefinition();
    return record != nullptr &&
           (llvm::any_of(record->bases(),
                         [&](const clang::CXXBaseSpecifier &base) {
                           return contains(base.getType(), pointee, depth + 1);
                         }) ||
            llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
              return contains(field->getType(), pointee, depth + 1);
            }));
  }

  /// RFC 0053, amendment 226: the errors in default initializers of members,
  /// which each constructor runs: where, and the rule.
  std::set<std::pair<clang::SourceLocation, std::string>> inDefaults;
  /// And, for each class that has some and no constructor of its own, one that
  /// runs them all.
  llvm::DenseMap<const clang::Decl *, const clang::CXXConstructorDecl *>
      defaults;

  /// Where RFC 0048 §4 found an address kept: each line, by its start.
  llvm::DenseSet<clang::SourceLocation> keptAt;
  [[nodiscard]] clang::SourceLocation lineOf(clang::SourceLocation at) const {
    const clang::SourceManager &sources = ast.getSourceManager();
    const auto [file, offset] = sources.getDecomposedExpansionLoc(at);
    return sources.translateLineCol(file, sources.getLineNumber(file, offset),
                                    1);
  }

  /// The types that the borrows an object of `type` keeps point to; false
  /// when it may point to anything. With `all`, what an object of just this
  /// type leads to: what it shares, and what calls of its callables return.
  [[nodiscard]] bool pointees(clang::QualType type,
                              llvm::SmallVectorImpl<clang::QualType> &named,
                              bool all = false) {
    if (type.isNull())
      return false;
    // (Asked of the same few types again and again.)
    const auto key = std::make_pair(type.getAsOpaquePtr(),
                                    (all ? 1U : 0U) | (asWritten ? 2U : 0U));
    auto known = pointed.find(key);
    if (known == pointed.end() || relying) {
      Seen seen;
      Pointed found;
      found.known = pointees(type, found.named, seen, 0,
                             {.exact = all, .all = all, .calls = all});
      known = pointed.insert_or_assign(key, std::move(found)).first;
    }
    llvm::append_range(named, known->second.named);
    return known->second.known;
  }

  /// RFC 0048, amendment 21: whether what a borrow of depth `depth` into an
  /// object of `type` points at may be in the object's own bytes: a member,
  /// an element of an array, a short string's characters; not what it owns
  /// in a block. Of a class of the program (`Number{&cell(1)}`, a function
  /// declared and not seen), by what a borrow kept in an object of type
  /// `into` can point to: one in the object's bytes (amendment 22).
  [[nodiscard]] bool ownBytes(clang::QualType type, unsigned depth,
                              clang::QualType into) {
    type = type.getNonReferenceType();
    if (depth == 0) {
      // (RFC 0053, amendment 262: the object itself, unless no pointer in
      // `into` can name one: a tree's root, in what holds pointers to leaves.)
      llvm::SmallVector<clang::QualType, 4> named;
      const clang::CXXRecordDecl *holder = into->getAsCXXRecordDecl();
      return holder == nullptr || holder->isLambda() || !type->isRecordType() ||
             erased(into) || !pointees(into, named) || named.empty() ||
             llvm::any_of(named, [&](clang::QualType pointee) {
               return pointee->isVoidType() || pointee->isAnyCharacterType() ||
                      related(type, pointee) || holdsInside(type, pointee);
             });
    }
    while (const clang::ArrayType *array = ast.getAsArrayType(type)) {
      type = array->getElementType();
      if (--depth == 0)
        return true;
    }
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr)
      return false;
    if (!isLibrary(*record)) {
      llvm::SmallVector<clang::QualType, 4> named;
      return pointees(into, named) &&
             llvm::any_of(named, [&](clang::QualType pointee) {
               return holdsInside(type, pointee);
             });
    }
    if (core::LibrarySpec::shipped().classMember(qualifiedName(*record),
                                                 "strings", "c_str"))
      return depth == 1;
    const auto has = [&](llvm::StringRef member) {
      return !record->lookup(&ast.Idents.get(member)).empty();
    };
    if (has("allocator_type") || has("container_type") || apart(type) ||
        shared(record))
      return false;
    if (erased(type))
      return true;
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
    return specialization != nullptr && !pureView(type) &&
           llvm::any_of(typeArguments(*specialization),
                        [&](clang::QualType argument) {
                          return ownBytes(argument, depth - 1, into);
                        });
  }

  /// Whether an object of `type` holds a `pointee` in its own bytes: as
  /// `contains`, but not what a library class with an allocator keeps in
  /// blocks, except a string's short characters; and what a library class
  /// says as bytes (an older `std::variant` of a `pointee`) or erases, which
  /// may be in it. `counts`: not among the members of such a class outside
  /// a union (the size of a `std::list<std::size_t>` is no element).
  [[nodiscard]] bool holdsInside(clang::QualType type, clang::QualType pointee,
                                 bool counts = true, unsigned depth = 0) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    if (clang::ASTContext::hasSameUnqualifiedType(type, pointee))
      return counts;
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || depth > Deepest)
      return false;
    if (const std::optional<bool> character = holdsCharacter(*record, pointee))
      return *character;
    record = record->getDefinition();
    if (record == nullptr)
      return false;
    if (record->isUnion()) {
      counts = true;
    } else if (isLibrary(*record) &&
               !record->lookup(&ast.Idents.get("allocator_type")).empty()) {
      counts = false;
    } else if (counts && isLibrary(*record) &&
               (erased(type) || saysBytes(type, pointee))) {
      return true;
    }
    return llvm::any_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return holdsInside(base.getType(), pointee, counts,
                                             depth + 1);
                        }) ||
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             return holdsInside(field->getType(), pointee, counts, depth + 1);
           });
  }

  /// Whether a `part` (a member, an element) made from one of `count`
  /// arguments, the one at `index`, of type `given`, taken by reference,
  /// can keep a borrow of that argument. A part of `given`'s own type is a
  /// copy of it, a class of the program is read by its members or its
  /// constructors' parameters, a class of the standard library as
  /// `keepsArgument` says.
  [[nodiscard]] bool partKeeps(clang::QualType part, clang::QualType given,
                               unsigned index = 0, unsigned count = 1,
                               unsigned depth = 0) {
    if (part->isReferenceType())
      return !part->getPointeeType()->isFunctionType() &&
             reachesObject(given, part->getPointeeType());
    if (part->isPointerType())
      return !part->isFunctionPointerType() &&
             reachesObject(given, part->getPointeeType());
    given = given.getNonReferenceType();
    if (count == 1 && clang::ASTContext::hasSameUnqualifiedType(part, given))
      return false;
    const clang::CXXRecordDecl *record = part->getAsCXXRecordDecl();
    if (record == nullptr || !mayBorrow(record, given))
      return false;
    record = record->getDefinition();
    if (record == nullptr || depth > 8)
      return true;
    if (!isLibrary(*record) && !record->isAggregate() &&
        !mayBorrowShown(*record, given))
      return false;
    if (isLibrary(*record))
      return keepsArgument(*record, given, index, count, depth + 1);
    if (record->isAggregate() && record->getNumBases() == 0) {
      if (std::cmp_greater_equal(
              index, std::distance(record->field_begin(), record->field_end())))
        return true;
      return partKeeps(std::next(record->field_begin(), index)->getType(),
                       given, 0, 1, depth + 1);
    }
    bool found = false;
    for (const clang::Decl *declared : record->decls()) {
      if (llvm::isa<clang::FunctionTemplateDecl>(declared) &&
          llvm::isa<clang::CXXConstructorDecl>(
              llvm::cast<clang::FunctionTemplateDecl>(declared)
                  ->getTemplatedDecl()))
        return true;
      const auto *made = llvm::dyn_cast<clang::CXXConstructorDecl>(declared);
      if (made == nullptr || made->isDeleted() || made->isVariadic() ||
          count > made->getNumParams() ||
          count < made->getMinRequiredArguments() ||
          (made->isCopyOrMoveConstructor() && count == 1))
        continue;
      found = true;
      if (saysItKeepsNone(*made->getParamDecl(index)))
        continue;
      const clang::QualType parameter = made->getParamDecl(index)->getType();
      if (parameter->isReferenceType()
              ? reachesObject(given, parameter->getPointeeType())
              : partKeeps(parameter, given, 0, 1, depth + 1))
        return true;
    }
    return !found;
  }

  /// RFC 0053, amendment 171: a constructor of the program keeps no borrow of
  /// what `parameter`, a reference, names: its class is not a view, and nothing
  /// says that the object borrows, without which one that kept it would be an
  /// error where it is defined.
  [[nodiscard]] bool saysItKeepsNone(const clang::ParmVarDecl &parameter) {
    const auto *made =
        llvm::dyn_cast<clang::CXXConstructorDecl>(parameter.getDeclContext());
    if (made == nullptr || isLibrary(*made) || !made->isUserProvided() ||
        !parameter.getType()->isReferenceType() ||
        hasAnnotation(annotationsOf(parameter.getType(), ast),
                      EscapesAnnotation))
      return false;
    // (Its body is held to it: RFC 0053 amendment 116.)
    if (hasAnnotation(annotationsOf(parameter.getType(), ast),
                      BorrowedAnnotation))
      return true;
    const clang::CXXRecordDecl *of = made->getParent();
    const clang::QualType given = parameter.getType()->getPointeeType();
    return !aliased(given->getAsCXXRecordDecl()) &&
           !view(ast.getCanonicalTagType(of)) && !declaresBorrows(*of) &&
           llvm::none_of(made->parameters(),
                         [](const clang::ParmVarDecl *each) {
                           return each->hasAttr<clang::LifetimeBoundAttr>();
                         });
  }

  /// RFC 0053, amendment 142: the type of the object that `tag` says is made
  /// in one of the library class `made`, which holds one of several types
  /// (`emplace<std::string>`, `emplace<1>`); null if it says none.
  [[nodiscard]] static clang::QualType
  alternative(const clang::CXXRecordDecl &made,
              const clang::TemplateArgument &tag) {
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&made);
    if (specialization == nullptr || !classIs(made, "alternatives"))
      return {};
    const llvm::SmallVector<clang::QualType, 4> parts =
        typeArguments(*specialization);
    if (tag.getKind() == clang::TemplateArgument::Integral) {
      const std::optional<std::uint64_t> at =
          tag.getAsIntegral().tryZExtValue();
      return at.has_value() && *at < parts.size() ? parts[*at]
                                                  : clang::QualType();
    }
    if (tag.getKind() != clang::TemplateArgument::Type)
      return {};
    const auto *const found = llvm::find_if(parts, [&](clang::QualType part) {
      return clang::ASTContext::hasSameUnqualifiedType(part, tag.getAsType());
    });
    return found == parts.end() ? clang::QualType() : *found;
  }
  /// The same, of a constructor's first argument, of type `first`
  /// (`std::in_place_type<std::string>`).
  [[nodiscard]] static clang::QualType
  alternativeBy(const clang::CXXRecordDecl &made, clang::QualType first) {
    const auto *tag =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            first.getNonReferenceType()->getAsCXXRecordDecl());
    return tag == nullptr || !isStandard(*tag) || !tag->isEmpty() ||
                   tag->getTemplateArgs().size() != 1
               ? clang::QualType()
               : alternative(made, tag->getTemplateArgs()[0]);
  }
  /// `into`, a class of which an object holds one of several types, holds an
  /// object of type `given` as that.
  [[nodiscard]] static bool holdsAsOne(clang::QualType into,
                                       clang::QualType given) {
    const auto *specialization =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            into.getNonReferenceType()->getAsCXXRecordDecl());
    return specialization != nullptr &&
           classIs(*specialization, "alternatives") &&
           llvm::any_of(typeArguments(*specialization),
                        [&](clang::QualType part) {
                          return clang::ASTContext::hasSameUnqualifiedType(
                              part, given.getNonReferenceType());
                        });
  }

  /// `keepsArgument`, where the type of the first argument, `first`, is known.
  [[nodiscard]] bool keepsGiven(const clang::CXXRecordDecl &made,
                                clang::QualType given, unsigned index,
                                unsigned count, clang::QualType first) {
    if (const clang::QualType chosen = alternativeBy(made, first);
        !chosen.isNull())
      return index != 0 && partKeeps(chosen, given, index - 1, count - 1);
    return keepsArgument(made, given, index, count);
  }

  /// The same for an object of a library class made by its constructor.
  /// The standard library's holders make their parts from their arguments
  /// one for one (`std::pair`, `std::tuple`), a variant its alternative of
  /// the argument's type, an optional or expected its first; one made from
  /// another holder (`std::unexpected`) makes them from that one's parts.
  /// Any other class may keep whatever its members could.
  [[nodiscard]] bool keepsArgument(const clang::CXXRecordDecl &made,
                                   clang::QualType given, unsigned index,
                                   unsigned count, unsigned depth = 0) {
    if (!mayBorrow(&made, given))
      return false;
    given = given.getNonReferenceType();
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&made);
    if (!isLibrary(made) && !made.isAggregate())
      return mayBorrowShown(made, given);
    // (A `std::any` or a `std::function` has a copy of what it is given.)
    if (classIs(made, "erased"))
      return false;
    if (specialization == nullptr || !isStandard(made) || depth > 8 ||
        made.hasAttr<clang::PointerAttr>())
      return true;
    const llvm::SmallVector<clang::QualType, 4> parts =
        typeArguments(*specialization);
    const auto same = [](clang::QualType one, clang::QualType other) {
      return clang::ASTContext::hasSameUnqualifiedType(one, other);
    };
    const auto keeps = [&](clang::QualType part, clang::QualType from) {
      return partKeeps(part, from, 0, 1, depth + 1);
    };
    if (parts.empty() || (count > 1 && classIs(made, "alternatives")))
      return true;
    if (count == parts.size() && holdsParts(*specialization))
      return keeps(parts[index], given);
    const bool own = llvm::any_of(
        parts, [&](clang::QualType part) { return same(part, given); });
    if (count == 1 && !own)
      if (const auto *from =
              llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
                  given->getAsCXXRecordDecl());
          from != nullptr && isStandard(*from) && holdsParts(*from)) {
        const llvm::SmallVector<clang::QualType, 4> theirs =
            typeArguments(*from);
        if (theirs.size() == parts.size()) {
          for (unsigned i = 0; i < parts.size(); ++i)
            if (keeps(parts[i], theirs[i]))
              return true;
          return false;
        }
        return llvm::any_of(theirs, [&](clang::QualType theirOwn) {
          return llvm::none_of(parts,
                               [&](clang::QualType part) {
                                 return same(part, theirOwn);
                               }) &&
                 llvm::any_of(parts, [&](clang::QualType part) {
                   return keeps(part, theirOwn);
                 });
        });
      }
    const bool alternatives = llvm::any_of(
        specialization->getTemplateArgs().asArray(),
        [](const clang::TemplateArgument &argument) {
          return argument.getKind() == clang::TemplateArgument::Pack;
        });
    if (count == 1 && alternatives && own)
      return false;
    if (count == 1 && !alternatives && holdsPart(made, parts.front()))
      return keeps(parts.front(), given);
    // A container of copies (`std::vector<T>(n, value)`).
    if (own && libraryOwner(&made))
      return llvm::any_of(parts, [&](clang::QualType part) {
        return !same(part, given) && keeps(part, given);
      });
    return true;
  }

  /// Whether an argument at `index` of `count`, of type `given`, that a
  /// member function of the standard library's container `container` takes
  /// by reference, can be borrowed by the element the function makes from
  /// it (`push_back(t)`, `emplace_back(s, t)`, `insert_or_assign(k, v)`).
  [[nodiscard]] bool elementKeeps(const clang::CXXRecordDecl &container,
                                  clang::QualType given, unsigned index,
                                  unsigned count) {
    if (!mayBorrow(&container, given) || classIs(container, "erased"))
      return false;
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&container);
    if (specialization == nullptr || !isStandard(container) ||
        !libraryOwner(&container))
      return true;
    const llvm::SmallVector<clang::QualType, 4> parts =
        typeArguments(*specialization);
    if (parts.empty())
      return true;
    // A map's allocator is of its pairs.
    for (const clang::QualType part : parts) {
      const auto *allocator =
          llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
              part->getAsCXXRecordDecl());
      if (allocator == nullptr || !isStandard(*allocator))
        continue;
      const llvm::SmallVector<clang::QualType, 4> of =
          typeArguments(*allocator);
      const auto *pair =
          of.size() != 1
              ? nullptr
              : llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
                    of.front()->getAsCXXRecordDecl());
      if (pair == nullptr || parts.size() < 2 || !isStandard(*pair))
        continue;
      const llvm::SmallVector<clang::QualType, 4> both = typeArguments(*pair);
      if (both.size() != 2 ||
          !clang::ASTContext::hasSameUnqualifiedType(both[0], parts[0]) ||
          !clang::ASTContext::hasSameUnqualifiedType(both[1], parts[1]))
        continue;
      if (count <= 2)
        return partKeeps(of.front(), given, index, count);
      return index == 0 ? partKeeps(both[0], given)
                        : partKeeps(both[1], given, index - 1, count - 1);
    }
    return partKeeps(parts.front(), given, index, count);
  }

  /// A `part` of a library class held in its objects (not in a block).
  [[nodiscard]] bool holdsPart(const clang::CXXRecordDecl &record,
                               clang::QualType part) {
    return part->isReferenceType() ||
           contains(ast.getCanonicalTagType(&record), part);
  }
  [[nodiscard]] bool
  holdsParts(const clang::ClassTemplateSpecializationDecl &record) {
    const llvm::SmallVector<clang::QualType, 4> parts = typeArguments(record);
    return !parts.empty() && llvm::all_of(parts, [&](clang::QualType part) {
      return holdsPart(record, part);
    });
  }

  /// RFC 0052 §2 (D2): whether an object of type `given` can be, contain,
  /// or own an object of type `target` (a pointer or reference target
  /// stands for what it names): through its bases, members and elements,
  /// and the pointees of the pointers an owner keeps of its own blocks (a
  /// library class with a destructor, a class of the program that declares
  /// one). Where a view points, a reference member or a pointer member of
  /// a class that is not an owner, is not part of the object: the flow
  /// follows it by the view's own loans. `void` reaches every type (a
  /// `void *` erases what it points to); bytes reach only bytes, since safe
  /// code makes no object in them; an incomplete class, and a chain deeper
  /// than `Deepest` classes, reach everything. A search of the types'
  /// graph, each class visited once; the answer is kept per pair. A
  /// polymorphic class that is not final reaches everything: the object may
  /// be of a derived class, whose members the search does not see (`label()`
  /// returns a string the base does not have). (A member of its type is one.)
  [[nodiscard]] bool reaches(clang::QualType given, clang::QualType target) {
    // (Amendment 151: what `Node *const &` or `Node **` names is a pointer that
    // an object holds.)
    if (pointerLike(target) && target->getPointeeType()->isPointerType() &&
        !target->getPointeeType()->isFunctionPointerType() &&
        holdsPointer(given, target->getPointeeType()))
      return true;
    target = target.getNonReferenceType();
    if (target->isPointerType())
      target = target->getPointeeType();
    target = target.getCanonicalType().getUnqualifiedType();
    given = given.getNonReferenceType().getCanonicalType().getUnqualifiedType();
    if (target->isVoidType() || target->isIncompleteType())
      return true;
    const auto key = std::make_pair(given.getTypePtr(), target.getTypePtr());
    auto &answers = asWritten ? reaching.back() : reaching.front();
    if (const auto found = answers.find(key); found != answers.end())
      return found->second;
    Seen seen;
    const bool answer = search(given, target, seen, 0);
    answers[key] = answer;
    return answer;
  }

  /// Amendment 239: `reaches`, by the classes as they are written: what an
  /// object of a derived class adds is hidden, and is no answer.
  [[nodiscard]] bool reachesWritten(clang::QualType given,
                                    clang::QualType target) {
    const llvm::SaveAndRestore<bool> hidesDerived(asWritten, true);
    return reaches(given, target);
  }

  /// Whether an object of type `given`, or one that it owns, holds a pointer of
  /// type `pointer`: a member, an element (`reaches` asks for what it points
  /// to).
  [[nodiscard]] bool holdsPointer(clang::QualType given,
                                  clang::QualType pointer) {
    const auto key = std::make_pair(
        given.getNonReferenceType().getCanonicalType().getTypePtr(),
        pointer->getPointeeType().getCanonicalType().getTypePtr());
    if (const auto found = pointersHeld.find(key); found != pointersHeld.end())
      return found->second;
    const bool answer = computeHoldsPointer(given, pointer);
    pointersHeld[key] = answer;
    return answer;
  }
  llvm::DenseMap<std::pair<const clang::Type *, const clang::Type *>, bool>
      pointersHeld;
  [[nodiscard]] bool computeHoldsPointer(clang::QualType given,
                                         clang::QualType pointer) {
    llvm::SmallPtrSet<const clang::Type *, 16> seen;
    llvm::SmallVector<clang::QualType, 8> within = {
        given.getNonReferenceType()};
    const auto add = [&](clang::QualType part) {
      if (const clang::Type *type = part.getCanonicalType().getTypePtr();
          seen.insert(type).second)
        within.push_back(part);
      return false;
    };
    while (!within.empty()) {
      clang::QualType type = within.pop_back_val();
      while (const clang::ArrayType *array = ast.getAsArrayType(type))
        type = array->getElementType();
      if (type->isPointerType()) {
        if (type->isVoidPointerType() ||
            clang::ASTContext::hasSameUnqualifiedType(
                type->getPointeeType(), pointer->getPointeeType()))
          return true;
        continue;
      }
      const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
      if (record == nullptr)
        continue;
      record = record->getDefinition();
      if (record == nullptr || erased(type))
        return true;
      if (says(*record) == Says::Arguments || isLibrary(*record)) {
        (void)anyArgument(*record, add);
        continue;
      }
      for (const clang::CXXBaseSpecifier &base : record->bases())
        add(base.getType());
      for (const clang::FieldDecl *field : record->fields()) {
        add(field->getType());
        // (An owner's own block.)
        if (field->getType()->isPointerType() && ownsBlocks(*record) &&
            ownsBlock(*record, field->getType()))
          add(field->getType()->getPointeeType());
      }
    }
    return false;
  }

  /// `reaches`, for what a pointer points to, which may be a pointer: a
  /// `std::span<T *>` is into an object that holds some.
  [[nodiscard]] bool reachesObject(clang::QualType given,
                                   clang::QualType pointee) {
    return reaches(given, pointee) ||
           (pointee->isPointerType() && !pointee->isFunctionPointerType() &&
            holdsPointer(given, pointee));
  }

  /// `reaches`, but for what a pointer that stands `apart` (a
  /// `std::unique_ptr`) owns: whether a move of `given` moves a `target`.
  [[nodiscard]] bool movesInside(clang::QualType given,
                                 clang::QualType target) {
    // (`T *const *at = list.data();`: at a pointer that the list holds.)
    if (target->isPointerType() && !target->isFunctionPointerType() &&
        holdsPointer(given, target))
      return true;
    if (!reaches(given, target))
      return false;
    target = target.getNonReferenceType();
    if (target->isPointerType())
      target = target->getPointeeType();
    target = target.getCanonicalType().getUnqualifiedType();
    given = given.getNonReferenceType().getCanonicalType().getUnqualifiedType();
    if (target->isVoidType() || target->isIncompleteType())
      return true;
    const auto key = std::make_pair(given.getTypePtr(), target.getTypePtr());
    if (const auto found = moving.find(key); found != moving.end())
      return found->second;
    Seen seen;
    const bool answer = search(given, target, seen, 0, {.near = true});
    moving[key] = answer;
    return answer;
  }

  /// An object that is known as a `record` may be of a class derived from it,
  /// which may own more: a class with virtual functions, or a `Base<Derived>`.
  [[nodiscard]] bool mayBeDerived(const clang::CXXRecordDecl &record) const {
    return derivable(record) ||
           namedDerived(record, [](clang::QualType) { return true; });
  }

  /// The types a borrow of type `borrow` (a reference, a pointer, a view) may
  /// be read as pointing to; false where they are not known.
  [[nodiscard]] bool namedBy(clang::QualType borrow,
                             llvm::SmallVectorImpl<clang::QualType> &named) {
    if (borrow->isReferenceType()) {
      named.push_back(borrow->getPointeeType());
      // (A reference to a view, or a pointer, may be read as one.)
      if (borrow->getPointeeType()->isPointerType() ||
          !borrow->getPointeeType()->isScalarType())
        borrow = borrow->getPointeeType();
    }
    Seen seen;
    return borrow->isReferenceType() ||
           pointees(borrow, named, seen, 0, {.all = true});
  }

  /// RFC 0053, amendment 98: whether an object of type `given` may own what
  /// one of the pointers names that a borrow of type `borrow` (a reference, a
  /// pointer, a view) holds; with `near`, in a place that moves with it.
  /// `unknown`: the answer where what the borrow names is not known.
  [[nodiscard]] bool mayOwn(clang::QualType given, clang::QualType borrow,
                            bool near, bool unknown = true) {
    if (givesNoBorrow(given))
      return false;
    llvm::SmallVector<clang::QualType, 4> named;
    if (!namedBy(borrow, named))
      return unknown && holdsOwners(given);
    given = given.getNonReferenceType();
    return llvm::any_of(named, [&](clang::QualType target) {
      if (related(given, target))
        return ownsItsOwn(given);
      return near ? movesInside(given, target) : reachesObject(given, target);
    });
  }

  /// RFC 0068, amendment 14: whether an object of type `into` shows a place for
  /// a borrow of something in what an object of type `given` owns, and not only
  /// for the address of a whole object of an aliased class. What its derived
  /// classes and its callables hold, no type shows: a function that stores a
  /// borrow there is held to say so.
  [[nodiscard]] bool namesInside(clang::QualType into, clang::QualType given) {
    given = given.getNonReferenceType();
    const llvm::SaveAndRestore<bool> hidesDerived(asWritten, true);
    const llvm::SaveAndRestore<bool> hidesErased(asShown, true);
    llvm::SmallVector<clang::QualType, 4> named;
    Seen seen;
    return !pointees(into, named, seen, 0, {.exact = true}) ||
           llvm::any_of(named, [&](clang::QualType target) {
             return !aliased(target->getAsCXXRecordDecl()) &&
                    (related(given, target) || reachesObject(given, target));
           });
  }

  /// RFC 0068, amendment 14: an object of just the class `made` borrows nothing
  /// but whole objects of aliased classes, by all of its members, and could
  /// borrow the one of type `given`.
  [[nodiscard]] bool namesOnlyAliased(clang::QualType made,
                                      clang::QualType given) {
    const llvm::SaveAndRestore<bool> hidesDerived(asWritten, true);
    llvm::SmallVector<clang::QualType, 4> named;
    Seen seen;
    return made->isRecordType() && !holdsErased(made) &&
           pointees(made, named, seen, 0, {.exact = true}) &&
           llvm::all_of(named,
                        [](clang::QualType target) {
                          return aliased(target->getAsCXXRecordDecl());
                        }) &&
           llvm::any_of(named, [&](clang::QualType target) {
             return related(target, given);
           });
  }

  /// Amendment 15: no member of an object of just the class `made` can borrow
  /// but whole objects of aliased classes.
  [[nodiscard]] bool borrowsOnlyAliased(clang::QualType made) {
    const llvm::SaveAndRestore<bool> hidesDerived(asWritten, true);
    llvm::SmallVector<clang::QualType, 4> named;
    Seen seen;
    return made->isRecordType() && !holdsErased(made) &&
           pointees(made, named, seen, 0, {.exact = true}) &&
           llvm::all_of(named, [](clang::QualType target) {
             return aliased(target->getAsCXXRecordDecl());
           });
  }

  /// Amendment 14: each constructor of `made`, a class of the program, that can
  /// be given `count` arguments says that it only borrows the one at `index`.
  [[nodiscard]] bool madeLends(clang::QualType made, unsigned index,
                               unsigned count) {
    const clang::CXXRecordDecl *record = made->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition() || isLibrary(*record))
      return false;
    bool found = false;
    for (const clang::CXXConstructorDecl *each :
         record->getDefinition()->ctors()) {
      if (each->isDeleted() || count < each->getMinRequiredArguments() ||
          count > each->getNumParams() ||
          (each->isCopyOrMoveConstructor() && count == 1))
        continue;
      if (!each->getParamDecl(index)->getType()->isReferenceType() ||
          !hasAnnotation(
              annotationsOf(each->getParamDecl(index)->getType(), ast),
              BorrowedAnnotation))
        return false;
      found = true;
    }
    return found;
  }

  /// RFC 0068, amendment 14: `type`, a class that others derive from or what
  /// owns such objects, shows no place for a view of type `view`: one that is
  /// stored there is in a member of a derived class
  /// (`static_cast<Label &>(node).text = text`).
  [[nodiscard]] bool hidesPlace(clang::QualType type, clang::QualType view) {
    if (!polymorphicHolder(type))
      return false;
    const llvm::SaveAndRestore<bool> hidesDerived(asWritten, true);
    return !keepsSomewhere(type, view, /*exact=*/true);
  }

  /// RFC 0053, amendment 274: `type` is a `std::function` whose calls return no
  /// borrow: no reference is into what it owns.
  [[nodiscard]] bool givesNoBorrow(clang::QualType type) {
    const auto *callable =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type.getNonReferenceType()->getAsCXXRecordDecl());
    if (callable == nullptr || !anyCallable(type) || !erased(type))
      return false;
    const llvm::SmallVector<clang::QualType, 4> arguments =
        typeArguments(*callable);
    const auto *signature =
        arguments.empty()
            ? nullptr
            : arguments.front()->getAs<clang::FunctionProtoType>();
    return signature != nullptr && !pointerLike(signature->getReturnType()) &&
           !tracked(signature->getReturnType());
  }

  /// RFC 0053, amendment 126: an object of just the class `made` refers only
  /// to objects that one of type `given` cannot own.
  [[nodiscard]] bool namesWhole(clang::QualType made, clang::QualType given) {
    given = given.getNonReferenceType();
    llvm::SmallVector<clang::QualType, 4> named;
    Seen seen;
    return made->isRecordType() &&
           pointees(made, named, seen, 0, {.exact = true, .all = true}) &&
           !named.empty() &&
           (givesNoBorrow(given) ||
            llvm::none_of(named, [&](clang::QualType target) {
              return related(given, target)
                         ? lendsParts(given) && ownsItsOwn(given)
                         : reachesObject(given, target);
            }));
  }

  /// Amendment 237: each borrow that the members of `made`, a class of the
  /// program with constructors, show is of the whole of what one is given as a
  /// `given`. What a member hides (a callable, an object of a class with
  /// virtual functions) its constructors say, or are an error.
  [[nodiscard]] bool showsWhole(clang::QualType made, clang::QualType given) {
    const clang::CXXRecordDecl *record =
        made.isNull() ? nullptr : made->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition() || isLibrary(*record) ||
        record->isLambda() || record->getDefinition()->isAggregate() ||
        holdsRun(made))
      return false;
    const llvm::SaveAndRestore<bool> hidesDerived(asWritten, true);
    const llvm::SaveAndRestore<bool> hidesErased(asShown, true);
    return namesWhole(made, given);
  }

  /// RFC 0047 §5.2 (W): `given` reaches an object of type `target`, and only
  /// through a shared pointer: the object has other owners.
  [[nodiscard]] bool reachesShared(clang::QualType given,
                                   clang::QualType target) {
    target = target.getNonReferenceType();
    if (target->isPointerType())
      target = target->getPointeeType();
    if (!reaches(given, target))
      return false;
    target = target.getCanonicalType().getUnqualifiedType();
    given = given.getNonReferenceType().getCanonicalType().getUnqualifiedType();
    if (target->isVoidType() || target->isIncompleteType())
      return false;
    const auto key = std::make_pair(given.getTypePtr(), target.getTypePtr());
    if (const auto found = alone.find(key); found != alone.end())
      return !found->second;
    Seen seen;
    const bool answer = search(given, target, seen, 0, {.alone = true});
    alone[key] = answer;
    return !answer;
  }

  /// RFC 0052 §4 (D4): a view of `type` can change what it points to: it
  /// is, or holds as a member or base, a reference or a pointer to what is
  /// not `const` (`std::span<T>`, `std::reference_wrapper<T>`, an
  /// iterator; not `std::string_view`, `std::span<const T>`, a
  /// `const_iterator`). A type that erases what it holds is not read here:
  /// what a callable may change is read from its body, and one the
  /// function cannot see is believed (RFC 0052 §5.2).
  /// An owner's pointers to its own blocks (a `std::vector`'s) are no views:
  /// only what is in the blocks may write.
  /// (RFC 0053, amendment 196: `const` is shallow for a pointer to an object
  /// with a `mutable` owner.)
  [[nodiscard]] bool writesThrough(clang::QualType type, unsigned depth = 0,
                                   Taken how = {}) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    if (type->isPointerType())
      return !type->isFunctionPointerType() &&
             (!type->getPointeeType().isConstQualified() ||
              mutableOwners(type->getPointeeType()));
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || erased(type))
      return false;
    // RFC 0053: a type deeper than the search follows may write through
    // what it holds.
    if (depth > Deepest)
      return true;
    record = record->getDefinition();
    if (record == nullptr || synchronizer(*record))
      return false;
    if (coroutineClass(record))
      return true;
    // RFC 0053 §6 (D5): a class derived from a polymorphic one may write
    // through what it holds.
    if (!how.exact && (derivable(*record) ||
                       namedDerived(*record, [&](clang::QualType whole) {
                         return writesThrough(whole, depth + 1,
                                              {.exact = true});
                       })))
      return true;
    return held(how.owned ? privateWriters : writers, record,
                [&] { return computeWrites(*record, depth, how.owned); });
  }

  [[nodiscard]] bool computeWrites(const clang::CXXRecordDecl &record,
                                   unsigned depth, bool owned) {
    // (A shared pointer's object has other owners, who may hold borrows of
    // it.)
    const bool sharing = shared(&record);
    if (says(record) == Says::Arguments)
      return anyArgument(record, [&](clang::QualType argument) {
        return (sharing && !argument.isConstQualified()) ||
               writesThrough(argument, depth + 1);
      });
    if (anyElement(record, [&](clang::QualType element) {
          return (sharing && !element.isConstQualified()) ||
                 writesThrough(element, depth + 1);
        }))
      return true;
    const bool owner = ownsPointers(record, owned);
    const auto member = [&](clang::QualType type, bool borrowed) {
      while (const clang::ArrayType *array = ast.getAsArrayType(type))
        type = array->getElementType();
      if (type->isReferenceType())
        return !type->getPointeeType().isConstQualified() &&
               !type->getPointeeType()->isFunctionType();
      if (type->isPointerType())
        return !type->isFunctionPointerType() &&
               (owner && !borrowed && ownsBlock(record, type)
                    ? writesThrough(type->getPointeeType(), depth + 1)
                    : !type->getPointeeType().isConstQualified());
      return writesThrough(
          type, depth + 1,
          {.owned = owner && privatePart(record, type->getAsCXXRecordDecl()),
           .exact = true});
    };
    return llvm::any_of(record.bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return shows(record, base.getAccessSpecifier()) &&
                                 member(base.getType(), false);
                        }) ||
           llvm::any_of(record.fields(), [&](const clang::FieldDecl *field) {
             return shows(record, field->getAccess()) &&
                    member(field->getType(),
                           hasAnnotation(annotationsOf(field->getType(), ast),
                                         BorrowedAnnotation));
           });
  }

  /// RFC 0052 §4 (D4): a change made through a view of type `view` can end a
  /// borrow held in an object of type `borrow` (a reference, a pointer, a
  /// view): one of the objects the view leads to that are not `const` owns
  /// what one of the borrow's pointers names. A lexer that is a
  /// `std::string_view` and a position owns no text, so a parser's change of
  /// its lexer leaves the tokens' views of the text alone.
  /// `written`: a polymorphic object refers to, and owns, nothing but what its
  /// class says (amendment 107: what of an object the function was handed, of
  /// which it knows no more).
  [[nodiscard]] bool endsThrough(clang::QualType view, clang::QualType borrow,
                                 bool written = false) {
    const llvm::SaveAndRestore<bool> as(asWritten, written);
    llvm::SmallVector<clang::QualType, 4> named;
    const bool known = namedBy(borrow, named);
    llvm::SmallVector<clang::QualType, 8> objects;
    {
      Seen seen;
      if (!pointees(view, objects, seen, 0, {.all = true}))
        return true;
    }
    llvm::SmallPtrSet<const clang::Type *, 8> visited;
    for (std::size_t at = 0; at < objects.size(); ++at) {
      const clang::QualType object = objects[at];
      // (What the library makes for a call refers to the library's objects.)
      if (object->isFunctionType() || tableIs(object, "context"))
        continue;
      if (object->isVoidType() || object->isIncompleteType())
        return true;
      // (Whatever a borrow of a type that hides it is of, a number owns none.)
      if (!known && !object->isArithmeticType() && !object->isEnumeralType())
        return true;
      if (!object.isConstQualified() || mutableOwners(object))
        for (const clang::QualType target : named)
          if (related(object, target) ? ownsItsOwn(object)
                                      : reachesObject(object, target))
            return true;
      if (!visited.insert(object.getCanonicalType().getTypePtr()).second)
        continue;
      Seen seen;
      if (!pointees(object, objects, seen, 0, {.all = true}))
        return true;
    }
    return false;
  }

  /// RFC 0053, amendment 109: `keeper` and `changer`, types of objects with
  /// references in them, may lead to one object, which the second may change
  /// and which owns what a borrow of type `borrow` names. `known`: the borrow
  /// is of that object; else it is of anything the first leads to, and is
  /// taken to be of what the two do not share, if one of those owns what it
  /// names (a parser's text, beside its list of errors).
  [[nodiscard]] bool endsShared(clang::QualType keeper, clang::QualType changer,
                                clang::QualType borrow, bool known) {
    const llvm::SaveAndRestore<bool> as(asWritten, true);
    llvm::SmallVector<clang::QualType, 4> named;
    llvm::SmallVector<clang::QualType, 8> kept;
    llvm::SmallVector<clang::QualType, 8> changed;
    if (!namedBy(borrow, named))
      return true;
    allNamed(keeper, kept);
    allNamed(changer, changed);
    llvm::erase_if(changed, [&](clang::QualType object) {
      return (object.isConstQualified() && !mutableOwners(object)) ||
             !lendsParts(object);
    });
    const auto owns = [&](clang::QualType object) {
      return llvm::any_of(named, [&](clang::QualType target) {
        return related(object, target) ? ownsItsOwn(object)
                                       : reachesObject(object, target);
      });
    };
    bool shared = false;
    for (const clang::QualType object : kept) {
      if (!owns(object))
        continue;
      if (llvm::any_of(changed, [&](clang::QualType other) {
            return related(object, other);
          }))
        shared = true;
      else if (!known)
        return false;
    }
    return shared;
  }

  /// RFC 0068 §3: what an object of type `holder` refers to and owns what a
  /// borrow of type `borrow` names is of aliased classes only.
  [[nodiscard]] bool borrowsOfAliased(clang::QualType holder,
                                      clang::QualType borrow) {
    const auto [found, inserted] =
        ofAliased.try_emplace({holder.getCanonicalType().getTypePtr(),
                               borrow.getCanonicalType().getTypePtr()},
                              false);
    if (!inserted)
      return found->second;
    const llvm::SaveAndRestore<bool> as(asWritten, true);
    llvm::SmallVector<clang::QualType, 4> named;
    llvm::SmallVector<clang::QualType, 8> objects;
    if (!namedBy(borrow, named))
      return false;
    allNamed(holder, objects);
    const bool all = llvm::all_of(objects, [&](clang::QualType object) {
      return aliased(object->getAsCXXRecordDecl()) ||
             llvm::none_of(named, [&](clang::QualType target) {
               return related(object, target) || reachesObject(object, target);
             });
    });
    return ofAliased[{holder.getCanonicalType().getTypePtr(),
                      borrow.getCanonicalType().getTypePtr()}] = all;
  }
  llvm::DenseMap<std::pair<const clang::Type *, const clang::Type *>, bool>
      ofAliased;

  /// Amendment 109: an object of type `writer` refers to something, not
  /// `const`, that owns what a borrow can be into, and that may be an object of
  /// type `other`, or a part of one, or have one as a part.
  [[nodiscard]] bool changesPart(clang::QualType writer,
                                 clang::QualType other) {
    const llvm::SaveAndRestore<bool> as(asWritten, true);
    llvm::SmallVector<clang::QualType, 8> changed;
    allNamed(writer, changed);
    return llvm::any_of(changed, [&](clang::QualType object) {
      return (!object.isConstQualified() || mutableOwners(object)) &&
             lendsParts(object) &&
             (related(object, other) || reachesObject(object, other) ||
              reachesObject(other, object));
    });
  }

  /// Amendment 165: what views of the types `writer` and `other` lead to may be
  /// one object, or one in the other, which the first may change and which owns
  /// what a borrow can be into: `std::span<Name>`, `std::span<const Name>`.
  [[nodiscard]] bool changesSame(clang::QualType writer,
                                 clang::QualType other) {
    llvm::SmallVector<clang::QualType, 8> objects;
    allNamed(other, objects);
    return llvm::any_of(objects, [&](clang::QualType object) {
      return changesPart(writer, object);
    });
  }

  /// Amendment 165: an object of type `place` may be one that a view of type
  /// `view` leads to, or in one.
  [[nodiscard]] bool leadsTo(clang::QualType view, clang::QualType place) {
    const llvm::SaveAndRestore<bool> as(asWritten, true);
    llvm::SmallVector<clang::QualType, 8> objects;
    allNamed(view, objects);
    return llvm::any_of(objects, [&](clang::QualType object) {
      return related(object, place) || reachesObject(object, place);
    });
  }

  /// RFC 0046, amendment 68: a plain pointer that an object of `type` keeps,
  /// which `call-alias` says nothing of (a struct with a `const int *`), may
  /// point into an object of `place`.
  [[nodiscard]] bool pointsInto(clang::QualType type, clang::QualType place) {
    llvm::SmallPtrSet<const clang::Type *, 8> visited;
    return pointsInto(type, place, visited);
  }

  /// The types of what an object of `type` refers to, and of what that does.
  void allNamed(clang::QualType type,
                llvm::SmallVectorImpl<clang::QualType> &objects) {
    Seen first;
    if (type->isReferenceType())
      objects.push_back(type->getPointeeType());
    else
      static_cast<void>(pointees(type, objects, first, 0, {.all = true}));
    llvm::SmallPtrSet<const clang::Type *, 8> visited;
    for (std::size_t at = 0; at < objects.size(); ++at) {
      const clang::QualType object = objects[at];
      if (!object->isRecordType() || object->isIncompleteType() ||
          !visited.insert(object.getCanonicalType().getTypePtr()).second)
        continue;
      Seen seen;
      static_cast<void>(pointees(object, objects, seen, 0, {.all = true}));
    }
  }

  /// RFC 0052 §6: a view of class `record` made from an object of type
  /// `given` points at it, not into it: a reference or pointer it holds
  /// (in a member, a base, or a member that is itself such a view) names
  /// an object of `given`'s type, or of an element's for an array
  /// (`std::reference_wrapper<T>` of a `T`, `std::span<T>` of a `T[N]`),
  /// and nothing it holds could name what the object owns. So every
  /// borrowing member names the object's type or one the object does not
  /// reach (a `Parser` of `Lexer &` and `Stats &`; not one that also keeps
  /// a `std::string_view`, which can point into the lexer's text), and the
  /// object owns none of its own type (a reference to a tree's node can
  /// name a child). A view that erases what it holds points anywhere.
  /// With `callables`, of an object whose callables hold no borrow of `given`
  /// (RFC 0053, amendment 225).
  [[nodiscard]] bool pointsAt(const clang::CXXRecordDecl *record,
                              clang::QualType given, bool callables = false) {
    given = given.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(given))
      given = array->getElementType();
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr)
      return false;
    llvm::SmallVector<clang::QualType, 4> named;
    Seen seen;
    if (!pointees(ast.getCanonicalTagType(record), named, seen, 0,
                  {.calls = callables}))
      return false;
    bool names = false;
    for (const clang::QualType pointee : named) {
      if (related(given, pointee))
        names = true;
      else if (reachesObject(given, pointee))
        return false;
    }
    return names && !ownsItsOwn(given);
  }

  /// RFC 0053, amendment 225: what an object of class `record` names of `given`
  /// is what its reference members, which nothing sets again, were made with:
  /// no other member could name an object of that type, or what one owns, but a
  /// callable.
  [[nodiscard]] bool refersAsMade(const clang::CXXRecordDecl *record,
                                  clang::QualType given, unsigned depth = 0) {
    given = given.getNonReferenceType();
    if (record != nullptr)
      record = record->getDefinition();
    return record != nullptr && depth <= Deepest && !isLibrary(*record) &&
           !declaresBorrows(*record) &&
           llvm::all_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return refersAsMade(
                              base.getType()->getAsCXXRecordDecl(), given,
                              depth + 1);
                        }) &&
           llvm::all_of(record->fields(), [&](const clang::FieldDecl *field) {
             const clang::QualType type = field->getType();
             if (type->isReferenceType())
               return related(given, type->getPointeeType()) ||
                      !reachesObject(given, type->getPointeeType());
             llvm::SmallVector<clang::QualType, 4> named;
             Seen seen;
             // (And what a view names: `std::string_view current_;`, which a
             // member function sets.)
             Seen direct;
             const llvm::SaveAndRestore<bool> hidesErased(asShown, true);
             return pointees(type, named, direct, 0) &&
                    pointees(type, named, seen, 0, {.calls = true}) &&
                    llvm::none_of(named, [&](clang::QualType pointee) {
                      return related(given, pointee) ||
                             reachesObject(given, pointee);
                    });
           });
  }

  /// Amendment 225: an object of `given`'s type may be what a view of
  /// class `record` points at, beside a borrow into it: a member names an
  /// object of its type, or what the members name is not known (`Cat &cat;
  /// std::function<…> on;`).
  [[nodiscard]] bool mayPointAt(const clang::CXXRecordDecl &record,
                                clang::QualType given) {
    given = given.getNonReferenceType();
    llvm::SmallVector<clang::QualType, 4> named;
    Seen seen;
    return !pointees(ast.getCanonicalTagType(&record), named, seen, 0) ||
           llvm::any_of(named, [&](clang::QualType pointee) {
             return related(given, pointee);
           });
  }

  /// Whether functions that are given a `base` can tell that it may be a
  /// `of`, a class derived from it: by its virtual functions, or its name; or
  /// have no need to, since the rest of an `of` owns nothing that a borrow can
  /// be into.
  [[nodiscard]] bool tellsDerived(const clang::CXXRecordDecl &base,
                                  const clang::CXXRecordDecl &of) {
    if (base.isPolymorphic() || namedDerived(base, [&](clang::QualType whole) {
          return related(whole, ast.getCanonicalTagType(&of));
        }))
      return true;
    const auto owns = [&](clang::QualType part) {
      return lendsParts(part) || switchesAny(part, /*strings=*/true);
    };
    return llvm::none_of(of.fields(),
                         [&](const clang::FieldDecl *field) {
                           return owns(field->getType());
                         }) &&
           llvm::all_of(of.bases(), [&](const clang::CXXBaseSpecifier &each) {
             const clang::CXXRecordDecl *of =
                 each.getType()->getAsCXXRecordDecl();
             return of == nullptr || !of->hasDefinition() ||
                    declaresSameEntity(of, &base) ||
                    (of->isDerivedFrom(&base)
                         ? tellsDerived(base, *of->getDefinition())
                         : !owns(each.getType()));
           });
  }

  /// Whether an object of type `given` keeps, in a block it owns or in a
  /// member, another object a reference to its type could name (a node's
  /// children, a list's next): a change of the object's value can then end
  /// what such a reference names. Its own bases are the object itself.
  [[nodiscard]] bool ownsItsOwn(clang::QualType given) {
    given = given.getNonReferenceType().getCanonicalType().getUnqualifiedType();
    const clang::CXXRecordDecl *record = given->getAsCXXRecordDecl();
    if (record == nullptr)
      return false;
    record = record->getDefinition();
    if (record == nullptr)
      return true;
    auto &answers = asWritten ? selfOwners.back() : selfOwners.front();
    if (const auto found = answers.find(record); found != answers.end())
      return found->second;
    Seen seen;
    const bool answer = ownsOfType(record, given, seen, 0, false);
    answers[record] = answer;
    return answer;
  }

  /// RFC 0052 §6 (D7): a class whose objects may hold a borrow: a view
  /// class, or one with a pointer member (in an array, a base, or a member
  /// of such a class) that is not a function's, unless the class is an
  /// owner of what it points to. A class of the program is an owner when
  /// it declares a destructor, which only code that is not safe can give
  /// it; one of the library's when its destructor does anything (a pointer
  /// an owner keeps of its own block, `std::string`'s or `std::vector`'s,
  /// borrows nothing). A library class with a trivial destructor and a
  /// pointer or reference member is a view (`std::initializer_list`,
  /// `std::ranges::ref_view`), which the flow follows as one.
  [[nodiscard]] bool borrowing(const clang::CXXRecordDecl *record,
                               unsigned depth = 0) {
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr)
      return false;
    if (synchronizer(*record))
      return false;
    // RFC 0053: a class deeper than the search follows may borrow.
    if (depth > Deepest || viewClass(record))
      return true;
    // Amendment 183: a lambda, when what it copied does (a
    // `std::vector<const char *>`, a struct with a pointer).
    if (!record->isLambda() &&
        (isLibrary(*record)
             ? !record->hasTrivialDestructor() && !libraryOfViews(*record)
             : ownsBlocks(*record)))
      return false;
    if (isLibrary(*record) && libraryOfViews(*record))
      return true;
    return held(borrowers, record,
                [&] { return computeBorrows(*record, depth); });
  }

  [[nodiscard]] bool computeBorrows(const clang::CXXRecordDecl &record,
                                    unsigned depth) {
    const auto holds = [&](clang::QualType member) {
      while (const clang::ArrayType *array = ast.getAsArrayType(member))
        member = array->getElementType();
      if (member->isPointerType())
        return !member->isFunctionPointerType();
      if (member->isReferenceType())
        return !member->getPointeeType()->isFunctionType();
      return borrowing(member->getAsCXXRecordDecl(), depth + 1);
    };
    return llvm::any_of(record.bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return shows(record, base.getAccessSpecifier()) &&
                                 holds(base.getType());
                        }) ||
           llvm::any_of(record.fields(), [&](const clang::FieldDecl *field) {
             return (record.isLambda() || shows(record, field->getAccess())) &&
                    holds(field->getType());
           });
  }

  /// RFC 0052 §5.3 (D6): the first capture a callable that is kept may not
  /// have: one by reference, `this`, or a copy of a pointer or of a view
  /// (a `std::shared_ptr` or `std::weak_ptr` owns: one of an object that is a
  /// view is one, RFC 0053, amendment 217). Empty when there is none.
  /// With `own`, `this` is not one: the callable is kept in the object. Nor is
  /// one that `handed` says others answer for, or a pointer or a reference to
  /// an object of an aliased class (RFC 0068, amendment 14).
  [[nodiscard]] std::string keptCapture(
      const clang::LambdaExpr &lambda, bool own = false,
      llvm::function_ref<bool(const clang::LambdaCapture &capture,
                              const clang::Expr *init)> handed = nullptr) {
    for (const auto &[capture, copied] :
         llvm::zip(lambda.captures(), lambda.capture_inits())) {
      if (capture.capturesThis()) {
        if (capture.getCaptureKind() == clang::LCK_This && !own &&
            !refersToAliased(copied->getType()))
          return "'this'";
        continue;
      }
      if (!capture.capturesVariable() || (handed && handed(capture, copied)))
        continue;
      const clang::ValueDecl *variable = capture.getCapturedVar();
      const std::string name = "'" + variable->getNameAsString() + "'";
      // (A copy of what a reference names.)
      const clang::QualType type = variable->getType().getNonReferenceType();
      if (capture.getCaptureKind() == clang::LCK_ByRef) {
        if (aliased(type->getAsCXXRecordDecl()))
          continue;
        return name + " by reference";
      }
      if (!pureView(type) && refersToAliased(type))
        continue;
      if (pointerLike(type))
        return name + ", a pointer";
      const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
      if (record != nullptr &&
          (view(type) || (!shared(record) && borrowing(record))))
        return name + ", which holds a borrow";
    }
    return {};
  }

  /// A synchronization object of the library (`std::mutex`,
  /// `std::condition_variable`: a table row, with no type of the program
  /// among its arguments). Its pointers are the platform's own (glibc keeps
  /// a mutex in a list), so it holds no borrow and gives none.
  [[nodiscard]] static bool synchronizer(const clang::CXXRecordDecl &record) {
    if (!isLibrary(record))
      return false;
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&record);
    if (specialization != nullptr && !typeArguments(*specialization).empty())
      return false;
    const std::string name = qualifiedName(record);
    const core::LibrarySpec &table = core::LibrarySpec::shipped();
    return table.classIs(name, "lock") || table.classIs(name, "shareable");
  }

  /// What says what an object of a class holds. A class of the standard
  /// library is not read from its implementation: a `std::mutex` keeps the
  /// platform's pointers, a `std::map` pointers between its nodes, a
  /// `std::error_code` one to an object that lives forever, and none is a
  /// borrow. Its type arguments say it (`Arguments`), and a class that is no
  /// template holds what its public members show (`Public`:
  /// `std::from_chars_result`). Only a class that is a view (Clang's
  /// `gsl::Pointer`, a template with a destructor that does nothing:
  /// `std::initializer_list`, `std::ranges::ref_view`, an iterator) says it by
  /// all its members (`Members`), as do the program's classes and those of
  /// other libraries.
  enum class Says : std::uint8_t { Members, Arguments, Public };
  [[nodiscard]] static Says says(const clang::CXXRecordDecl &record) {
    if (!isStandard(record) || record.isLambda() ||
        record.hasAttr<clang::PointerAttr>())
      return Says::Members;
    for (const clang::DeclContext *context = &record; context != nullptr;
         context = context->getParent())
      if (llvm::isa<clang::ClassTemplateSpecializationDecl>(context))
        return record.hasTrivialDestructor() ? Says::Members : Says::Arguments;
    return Says::Public;
  }
  /// Whether a member or a base with this access says what the class holds.
  [[nodiscard]] static bool shows(const clang::CXXRecordDecl &record,
                                  clang::AccessSpecifier access) {
    return access == clang::AS_public || says(record) != Says::Public;
  }
  /// For a class its type arguments speak for (`Says::Arguments`): whether
  /// `holds` of one, with a reference argument given as the pointer it is.
  [[nodiscard]] bool
  anyArgument(const clang::CXXRecordDecl &record,
              llvm::function_ref<bool(clang::QualType argument)> holds) const {
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&record);
    return specialization != nullptr &&
           llvm::any_of(
               typeArguments(*specialization), [&](clang::QualType argument) {
                 while (const clang::ArrayType *array =
                            ast.getAsArrayType(argument))
                   argument = array->getElementType();
                 if (argument->isReferenceType())
                   argument = ast.getPointerType(argument->getPointeeType());
                 return !argument->isFunctionType() &&
                        !argument->isFunctionPointerType() && holds(argument);
               });
  }

  /// Whether the pointers of an object of `record` are to its own blocks: a
  /// class that is an owner (of the program, or a library class with a
  /// destructor that does something), or a private part of a library class
  /// that is one (`owned`: the union `std::any` keeps its pointer in). A
  /// lambda's are its captures.
  [[nodiscard]] static bool ownsPointers(const clang::CXXRecordDecl &record,
                                         bool owned) {
    if (record.isLambda())
      return false;
    // (What a `weavec::task` awaits, `channel::receiver`, leaves a ring where
    // it is destroyed, and refers to the channel.)
    if (!isStandard(record) && record.hasAttr<clang::PointerAttr>())
      return false;
    return isLibrary(record) ? owned || !record.hasTrivialDestructor()
                             : ownsBlocks(record);
  }

  /// Whether `part`, held by value in the owner `record`, is a private part
  /// of it. An object of one of `record`'s type arguments is not: a
  /// `std::string_view` in a `std::variant` points where it was told to,
  /// although the variant has a destructor for another alternative's sake.
  /// Nor is a member of a class of the program, whatever its destructor
  /// does: only the library keeps its own blocks behind a class of its own.
  [[nodiscard]] static bool privatePart(const clang::CXXRecordDecl &record,
                                        const clang::CXXRecordDecl *part) {
    if (!isLibrary(record))
      return false;
    // (Its own arguments, or those of the class it is nested in: the
    // anonymous union of a `std::expected`.)
    for (const clang::DeclContext *context = &record;
         part != nullptr && context != nullptr; context = context->getParent())
      if (const auto *specialization =
              llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(context);
          specialization != nullptr &&
          llvm::any_of(
              typeArguments(*specialization), [&](clang::QualType argument) {
                const clang::CXXRecordDecl *of = argument->getAsCXXRecordDecl();
                return of != nullptr &&
                       of->getCanonicalDecl() == part->getCanonicalDecl();
              }))
        return false;
    return true;
  }

  /// The block that `pointer`, a member of an owner of class `record`, points
  /// to is the owner's. (RFC 0068 amendment 6: an object of an aliased class is
  /// not: a class of the program refers to it by a pointer.)
  [[nodiscard]] static bool ownsBlock(const clang::CXXRecordDecl &record,
                                      clang::QualType pointer) {
    return isLibrary(record) ||
           !aliased(pointer->getPointeeType()->getAsCXXRecordDecl());
  }

  /// RFC 0053 §7 (D7): a class of the program is an owner only if its
  /// destructor does something it wrote (not `= default`).
  [[nodiscard]] static bool ownsBlocks(const clang::CXXRecordDecl &record) {
    const clang::CXXDestructorDecl *destructor = record.getDestructor();
    return destructor != nullptr && destructor->isUserProvided();
  }

  /// RFC 0053 §1: an object of `type` (a binder, a functor) holds views of
  /// `const` objects only, none of which may be changed through `const`
  /// (a view, a callable, a `mutable` owner): a call of it only reads.
  [[nodiscard]] bool readsOnly(clang::QualType type) {
    llvm::SmallVector<clang::QualType, 4> named;
    Seen seen;
    if (!pointees(type, named, seen, 0) || named.empty())
      return false;
    return llvm::all_of(named, [&](clang::QualType pointee) {
      const clang::CXXRecordDecl *record = pointee->getAsCXXRecordDecl();
      return pointee.isConstQualified() && !erased(pointee) &&
             !(tracked(pointee) && writesThrough(pointee)) &&
             (record == nullptr || !record->isLambda()) &&
             !mutableOwners(pointee);
    });
  }

  /// RFC 0053, amendment 83: nothing copies, moves or assigns an object of
  /// the class, and its definition says so: each unit that has the class
  /// knows it.
  [[nodiscard]] static bool pinned(const clang::CXXRecordDecl *record,
                                   unsigned depth = 0) {
    if (record == nullptr || !record->hasDefinition() || isStandard(*record) ||
        depth > 8)
      return false;
    record = record->getDefinition();
    bool copies = false;
    bool copyAssigns = false;
    bool moves = false;
    for (const clang::CXXMethodDecl *method : record->methods()) {
      const auto *constructor =
          llvm::dyn_cast<clang::CXXConstructorDecl>(method);
      const bool copy = constructor != nullptr
                            ? constructor->isCopyConstructor()
                            : method->isCopyAssignmentOperator();
      const bool move = constructor != nullptr
                            ? constructor->isMoveConstructor()
                            : method->isMoveAssignmentOperator();
      if (method->isImplicit() || !(copy || move))
        continue;
      if (!method->isDeleted())
        return false;
      moves |= move;
      copies |= copy && constructor != nullptr;
      copyAssigns |= copy && constructor == nullptr;
    }
    // (One that declares how it moves is not copied unless it says how.)
    return moves || (copies && copyAssigns) ||
           (!copies && !copyAssigns &&
            llvm::any_of(record->bases(),
                         [&](const clang::CXXBaseSpecifier &base) {
                           return pinned(base.getType()->getAsCXXRecordDecl(),
                                         depth + 1);
                         }));
  }

  /// An object of `type` ends with no code of the program.
  [[nodiscard]] bool endsPlainly(clang::QualType type, unsigned depth = 0) {
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || pointerLike(type))
      return true;
    if (record->getDefinition() == nullptr || depth > 8)
      return false;
    record = record->getDefinition();
    if (isLibrary(*record)) {
      const auto *specialization =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      return specialization == nullptr ||
             llvm::all_of(typeArguments(*specialization),
                          [&](clang::QualType argument) {
                            return argument->isFunctionType() ||
                                   endsPlainly(argument, depth + 1);
                          });
    }
    const clang::CXXDestructorDecl *destructor = record->getDestructor();
    return (destructor == nullptr || !destructor->isUserProvided()) &&
           llvm::all_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return endsPlainly(base.getType(), depth + 1);
                        }) &&
           llvm::all_of(record->fields(), [&](const clang::FieldDecl *field) {
             return endsPlainly(field->getType(), depth + 1);
           });
  }

  /// An object of `type` holds erased callables by value (a `std::function`, a
  /// container of them, or of structs with one), and nothing that runs one
  /// when it ends.
  [[nodiscard]] bool tableOfCallables(clang::QualType type,
                                      unsigned depth = 0) {
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || pointerLike(type) || depth > 8 ||
        record->getDefinition() == nullptr)
      return false;
    record = record->getDefinition();
    if (!isLibrary(*record))
      return endsPlainly(type) &&
             llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
               return tableOfCallables(field->getType(), depth + 1);
             });
    if (erased(type) && hasCallOperator(record))
      return true;
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
    return specialization != nullptr && !shared(record) && !apart(type) &&
           !viewClass(record) && !holdsThread(type) && endsPlainly(type) &&
           llvm::any_of(typeArguments(*specialization),
                        [&](clang::QualType argument) {
                          return tableOfCallables(argument, depth + 1);
                        });
  }

  /// RFC 0053, amendment 83: `field` may keep callables that capture the
  /// object it is in, with which it ends: a member of a class that is pinned,
  /// one of whose functions captures `this`. (Not of one other threads use, or
  /// that is changed through pointers kept elsewhere.)
  /// `ifPinned`: as if the class were pinned.
  [[nodiscard]] bool ownCallable(const clang::FieldDecl &field,
                                 bool ifPinned = false) {
    const auto *record =
        llvm::dyn_cast<clang::CXXRecordDecl>(field.getParent());
    if (record == nullptr || field.isMutable() ||
        !(ifPinned || pinned(record)) || aliased(record) ||
        !tableOfCallables(field.getType()))
      return false;
    const LockedClass &info = lockedClass(*record);
    return info.lock == nullptr && !info.severalLocks && info.threads.empty() &&
           capturesSelf(*record);
  }

  using OwnFields = llvm::SmallPtrSet<const clang::FieldDecl *, 2>;

  /// The members of `record` that may keep callables that capture the object.
  /// (What it returns stays where it is.)
  [[nodiscard]] const OwnFields &
  ownCallables(const clang::CXXRecordDecl &record) {
    const auto [found, inserted] =
        ownFields.try_emplace(record.getCanonicalDecl());
    if (inserted && record.hasDefinition())
      for (const clang::FieldDecl *field : record.getDefinition()->fields())
        if (ownCallable(*field))
          found->second.insert(field);
    return found->second;
  }

  /// What `ownCallables` would say if nothing could copy or move an object of
  /// `record`, a class of the program whose implicit copies and moves nothing
  /// in the unit uses: empty otherwise.
  [[nodiscard]] OwnFields wouldOwn(const clang::CXXRecordDecl &record) {
    OwnFields own;
    if (!mayPin(record))
      return own;
    for (const clang::FieldDecl *field : record.getDefinition()->fields())
      if (ownCallable(*field, /*ifPinned=*/true))
        own.insert(field);
    return own;
  }

  /// Nothing in the unit copies or moves an object of `record`, a class of
  /// the program that says nothing of it.
  [[nodiscard]] static bool mayPin(const clang::CXXRecordDecl &record) {
    const clang::CXXRecordDecl *defined = record.getDefinition();
    if (defined == nullptr || isLibrary(*defined) || pinned(defined) ||
        defined->getIdentifier() == nullptr)
      return false;
    return llvm::all_of(
        defined->methods(), [](const clang::CXXMethodDecl *method) {
          const auto *constructor =
              llvm::dyn_cast<clang::CXXConstructorDecl>(method);
          const bool copies = constructor != nullptr
                                  ? constructor->isCopyOrMoveConstructor()
                                  : method->isCopyAssignmentOperator() ||
                                        method->isMoveAssignmentOperator();
          return !copies || (method->isImplicit() && !method->isUsed() &&
                             !method->isReferenced());
        });
  }

  /// Amendment 83: the fix of a callable that captures `this` and is kept in
  /// a member of its own object, whose class `record` can be copied: its copy
  /// operations, deleted. Returns the note. `inside`: it keeps, not a callable,
  /// views into its own parts (amendment 84).
  [[nodiscard]] std::string pin(const clang::CXXRecordDecl &record,
                                clang::SourceLocation at,
                                bool inside = false) const {
    const std::string name = record.getNameAsString();
    if (const std::optional<Want> wanted = pinWant(record, inside);
        wanted.has_value())
      want(at, *wanted);
    return "a copy of the '" + name + "' would hold " +
           (inside ? "views into" : "a callable that uses") +
           " this one, which may be gone: "
           "delete its copy operations ('" +
           deletedCopies(record) + "')";
  }
  [[nodiscard]] static std::string
  deletedCopies(const clang::CXXRecordDecl &record,
                llvm::StringRef between = " ") {
    const std::string name = record.getNameAsString();
    return name + "(const " + name + " &) = delete;" + between.str() + name +
           " &operator=(const " + name + " &) = delete;";
  }

  /// Whether a lambda in a member function of `record` captures `this`, or one
  /// may in a function the unit does not have the body of: only such a
  /// lambda is kept in a member of its own object. (Not in a `const` one,
  /// which stores nothing in a member: amendment 104.)
  [[nodiscard]] bool capturesSelf(const clang::CXXRecordDecl &record) {
    const auto [found, inserted] =
        selfCaptures.try_emplace(record.getCanonicalDecl(), false);
    if (!inserted || !record.hasDefinition())
      return found->second;
    const auto captures = [](const clang::Stmt *statement,
                             const auto &self) -> bool {
      if (statement == nullptr)
        return false;
      if (const auto *lambda = llvm::dyn_cast<clang::LambdaExpr>(statement))
        return capturesThis(*lambda) || self(lambda->getBody(), self);
      return llvm::any_of(statement->children(), [&](const clang::Stmt *child) {
        return self(child, self);
      });
    };
    const bool any = anyOwnCode(record, captures);
    return selfCaptures[record.getCanonicalDecl()] = any;
  }

  [[nodiscard]] static bool capturesThis(const clang::LambdaExpr &lambda) {
    return llvm::any_of(lambda.captures(),
                        [](const clang::LambdaCapture &capture) {
                          return capture.getCaptureKind() == clang::LCK_This;
                        });
  }

  /// RFC 0046, amendment 59: a thread (or, `results`, a `std::future`) that
  /// `field` keeps may use the object it is in: a function of the class, or one
  /// whose body the unit does not have, starts one with `this`.
  [[nodiscard]] bool runsWithSelf(const clang::FieldDecl &field) {
    const auto *record =
        llvm::dyn_cast<clang::CXXRecordDecl>(field.getParent());
    if (record == nullptr || !record->hasDefinition() || isLibrary(*record) ||
        !holdsRun(field.getType()))
      return false;
    const bool results = !holdsThread(field.getType());
    const auto [found, inserted] = selfStarts.try_emplace(
        std::pair(record->getCanonicalDecl(), results), false);
    if (!inserted)
      return found->second;
    const auto leads = [](const clang::Stmt *statement,
                          const auto &self) -> bool {
      if (statement == nullptr)
        return false;
      if (const auto *lambda = llvm::dyn_cast<clang::LambdaExpr>(statement))
        return capturesThis(*lambda);
      return llvm::isa<clang::CXXThisExpr>(statement) ||
             llvm::any_of(statement->children(), [&](const clang::Stmt *child) {
               return self(child, self);
             });
    };
    // (What only reads a member of a plain type gives the thread a copy.)
    const auto given = [&](const clang::Expr *argument) {
      const clang::Expr *plain = argument->IgnoreParenImpCasts();
      return leads(argument, leads) &&
             (!llvm::isa<clang::MemberExpr>(plain) ||
              holdsErased(plain->getType()) || pointerLike(plain->getType()));
    };
    const auto starts = [&](const clang::Stmt *statement,
                            const auto &self) -> bool {
      if (statement == nullptr)
        return false;
      if (const auto *made = llvm::dyn_cast<clang::Expr>(statement);
          made != nullptr && !made->isTypeDependent() &&
          future(made->getType()) == results)
        if (const auto crossing = startOf(*made);
            crossing.has_value() && llvm::any_of(*crossing, given))
          return true;
      if (const auto *lambda = llvm::dyn_cast<clang::LambdaExpr>(statement))
        return self(lambda->getBody(), self);
      return llvm::any_of(statement->children(), [&](const clang::Stmt *child) {
        return self(child, self);
      });
    };
    const bool any = anyOwnCode(*record, starts);
    return selfStarts[std::pair(record->getCanonicalDecl(), results)] = any;
  }

  /// `test` holds for code of a member function of `record` or for an
  /// initializer of a member, or the unit does not have the body of one that is
  /// not `const`.
  template <typename Test>
  [[nodiscard]] static bool anyOwnCode(const clang::CXXRecordDecl &record,
                                       const Test &test) {
    const auto may = [&](const clang::FunctionDecl &written) {
      if (written.isImplicit() || written.isDeleted() ||
          written.isDefaulted() || written.isPureVirtual())
        return false;
      if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&written);
          method != nullptr && method->isConst())
        return false;
      const clang::FunctionDecl *defined = nullptr;
      if (!written.hasBody(defined)) {
        const clang::FunctionDecl *pattern =
            written.getTemplateInstantiationPattern();
        if (pattern == nullptr || !pattern->hasBody(defined))
          return true;
      }
      if (const auto *constructor =
              llvm::dyn_cast<clang::CXXConstructorDecl>(defined))
        for (const clang::CXXCtorInitializer *each : constructor->inits())
          if (test(each->getInit(), test))
            return true;
      return test(defined->getBody(), test);
    };
    return llvm::any_of(
        record.getDefinition()->decls(), [&](const clang::Decl *declared) {
          if (const auto *field = llvm::dyn_cast<clang::FieldDecl>(declared))
            return test(field->getInClassInitializer(), test);
          if (const auto *generic =
                  llvm::dyn_cast<clang::FunctionTemplateDecl>(declared))
            declared = generic->getTemplatedDecl();
          const auto *written = llvm::dyn_cast<clang::FunctionDecl>(declared);
          return written != nullptr && may(*written);
        });
  }

  /// RFC 0053, amendment 84: what `type` holds that points elsewhere are
  /// references, pointers and views of `const` objects, not iterators, with
  /// nothing that hides what it holds: they are as good as the objects are,
  /// and nobody changes the objects through them.
  [[nodiscard]] bool plainViews(clang::QualType type, unsigned depth = 0) {
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    if (depth > Deepest || holdsErased(type))
      return false;
    if (pointerLike(type)) {
      const clang::QualType pointee = type->getPointeeType();
      return !pointee.isNull() && pointee.isConstQualified() &&
             !tracked(pointee);
    }
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    // (An empty class, a `std::hash<std::string_view>`, holds nothing.)
    if (record == nullptr || !tracked(type) ||
        (record->hasDefinition() && record->isEmpty()))
      return true;
    if (writesThrough(type) || shared(record) || record->isPolymorphic())
      return false;
    if (tableIs(type, "checked"))
      return true;
    // (A container's type arguments speak for it, and a `std::optional`'s of a
    // view; another library class that is a view is read as a class of the
    // program is, but has no pointer of its own.)
    const bool library = isLibrary(*record);
    if (library && (!pureView(type) || tableIs(type, "values"))) {
      const auto *made =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      return made != nullptr &&
             llvm::all_of(typeArguments(*made), [&](clang::QualType each) {
               return plainViews(each, depth + 1);
             });
    }
    return record->hasDefinition() &&
           !(library && record->hasAttr<clang::PointerAttr>()) &&
           llvm::all_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return plainViews(base.getType(), depth + 1);
                        }) &&
           llvm::all_of(record->getDefinition()->fields(),
                        [&](const clang::FieldDecl *field) {
                          return !(library && pointerLike(field->getType())) &&
                                 plainViews(field->getType(), depth + 1);
                        });
  }

  /// How deep below an object of `type` one with such a member may first be:
  /// 0 for one that has it, 1 for a container of them.
  [[nodiscard]] unsigned callersDepth(clang::QualType type,
                                      unsigned depth = 0) {
    const auto *specialization =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type.getNonReferenceType()->getAsCXXRecordDecl());
    if (specialization == nullptr || !isLibrary(*specialization) || depth >= 4)
      return 0;
    const bool elements =
        !specialization->lookup(&ast.Idents.get("allocator_type")).empty();
    if (!elements && !apart(type))
      return 0;
    unsigned least = 4;
    for (const clang::QualType argument : typeArguments(*specialization))
      if (!argument->isFunctionType() && ownsCallables(argument))
        least = std::min(least, callersDepth(argument, depth + 1));
    return least + 1;
  }

  /// Whether an object of `type` leads, through pointers, references and what
  /// it owns, to one that may keep callables that capture it.
  [[nodiscard]] bool leadsToCallers(clang::QualType type) {
    llvm::SmallPtrSet<const clang::CXXRecordDecl *, 8> seen;
    return leadsToCallers(type, seen);
  }
  [[nodiscard]] bool
  leadsToCallers(clang::QualType type,
                 llvm::SmallPtrSetImpl<const clang::CXXRecordDecl *> &seen) {
    type = type.getNonReferenceType();
    while (type->isPointerType() || type->isArrayType())
      type = type->isPointerType() ? type->getPointeeType()
                                   : ast.getAsArrayType(type)->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr || !seen.insert(record).second)
      return false;
    if (ownsCallables(type))
      return true;
    if (isLibrary(*record)) {
      const auto *specialization =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      return specialization != nullptr &&
             llvm::any_of(typeArguments(*specialization),
                          [&](clang::QualType argument) {
                            return !argument->isFunctionType() &&
                                   leadsToCallers(argument, seen);
                          });
    }
    return llvm::any_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return leadsToCallers(base.getType(), seen);
                        }) ||
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             return leadsToCallers(field->getType(), seen);
           });
  }

  /// An object of `type` may keep callables that capture it, or an object in
  /// it.
  [[nodiscard]] bool ownsCallables(clang::QualType type) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record =
        type->isPointerType() ? nullptr : type->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr)
      return false;
    return held(selfCallers, record, [&] {
      if (const auto *specialization =
              llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
          isLibrary(*record))
        return specialization != nullptr &&
               llvm::any_of(typeArguments(*specialization),
                            [&](clang::QualType argument) {
                              return !argument->isFunctionType() &&
                                     ownsCallables(argument);
                            });
      return llvm::any_of(record->bases(),
                          [&](const clang::CXXBaseSpecifier &base) {
                            return ownsCallables(base.getType());
                          }) ||
             llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
               return ownCallable(*field) || ownsCallables(field->getType());
             });
    });
  }

  /// RFC 0053 §7 (D7): a class of the program with a `mutable` member that
  /// holds owners, in it or in a member: a `const` call may change it.
  /// A base counts, and so does an element or a type argument of the
  /// library's (a `std::optional`, a `std::vector`, a `std::pair` of one).
  [[nodiscard]] bool mutableOwners(clang::QualType type) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr)
      return false;
    return held(mutables, record,
                [&] { return computeMutableOwners(*record); });
  }

  [[nodiscard]] bool computeMutableOwners(const clang::CXXRecordDecl &record) {
    if (isLibrary(record)) {
      const auto *specialization =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&record);
      return specialization != nullptr &&
             llvm::any_of(typeArguments(*specialization),
                          [&](clang::QualType argument) {
                            return mutableOwners(argument);
                          });
    }
    return llvm::any_of(record.bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return mutableOwners(base.getType());
                        }) ||
           llvm::any_of(record.fields(), [&](const clang::FieldDecl *field) {
             // (A callable that captured the object changes it, whatever the
             // path to the callable: amendment 83.)
             return (field->isMutable() && holdsOwners(field->getType())) ||
                    ownCallable(*field) || mutableOwners(field->getType());
           });
  }

  /// RFC 0053 §7 (D6): making, copying or destroying an object of `type`
  /// runs code of the program (a constructor or destructor it wrote, in
  /// the class, a member, a base, or an element of the library's), which
  /// may change any global.
  [[nodiscard]] bool runsProgram(clang::QualType type) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    if (type->isPointerType())
      return false;
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr || record->isLambda())
      return false;
    return held(programs, record, [&] { return computeRunsProgram(*record); });
  }

  /// RFC 0053, amendment 55: copying, moving or destroying an object of
  /// `type` runs a function the program wrote: the class's, a base's or a
  /// member's. (Its other constructors do not run.)
  [[nodiscard]] bool copyRunsProgram(clang::QualType type) const {
    llvm::SmallPtrSet<const clang::CXXRecordDecl *, 8> asked;
    return copyRunsProgram(type, asked);
  }
  [[nodiscard]] bool copyRunsProgram(
      clang::QualType type,
      llvm::SmallPtrSetImpl<const clang::CXXRecordDecl *> &asked) const {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr || record->isLambda() || !asked.insert(record).second)
      return false;
    const auto runs = [&](clang::QualType each) {
      return copyRunsProgram(each, asked);
    };
    if (isLibrary(*record)) {
      const auto *specialization =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      return specialization != nullptr &&
             llvm::any_of(typeArguments(*specialization), runs);
    }
    const auto wrote = [](const clang::FunctionDecl *special) {
      return special != nullptr && special->isUserProvided();
    };
    return wrote(record->getDestructor()) ||
           llvm::any_of(record->ctors(),
                        [&](const clang::CXXConstructorDecl *made) {
                          return made->isCopyOrMoveConstructor() && wrote(made);
                        }) ||
           llvm::any_of(record->methods(),
                        [&](const clang::CXXMethodDecl *method) {
                          return (method->isCopyAssignmentOperator() ||
                                  method->isMoveAssignmentOperator()) &&
                                 wrote(method);
                        }) ||
           llvm::any_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return runs(base.getType());
                        }) ||
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             return runs(field->getType());
           });
  }

  /// RFC 0053, amendment 54: a member function of an object of `type`, an
  /// iterator or a view of the library, runs nothing of the program: its
  /// class says which elements it leads to, not what it holds, unless one
  /// of its type arguments is a callable it may call.
  [[nodiscard]] bool onlySteps(clang::QualType type) {
    type = type.getNonReferenceType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    return record != nullptr && isLibrary(*record) &&
           record->hasAttr<clang::PointerAttr>() &&
           type.isTriviallyCopyableType(ast) && pureView(type) &&
           !tableIs(type, "inserts") && !callsProgram(*record);
  }

  /// Copying, moving or destroying what a pointer of `type`, or an iterator
  /// whose class names one (libc++'s `__wrap_iter<T *>`), points to runs code
  /// of the program.
  [[nodiscard]] bool leadsToProgram(clang::QualType type) {
    type = type.getNonReferenceType();
    if (type->isPointerType())
      return runsProgram(type->getPointeeType());
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    const auto *specialization =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(record);
    return specialization != nullptr && isLibrary(*record) &&
           llvm::any_of(typeArguments(*specialization),
                        [&](clang::QualType argument) {
                          return argument->isPointerType() &&
                                 runsProgram(argument->getPointeeType());
                        });
  }

  /// A type argument of the library class `record`, or of one of them, is a
  /// callable that is not the library's (a map's comparator).
  [[nodiscard]] bool callsProgram(const clang::CXXRecordDecl &record,
                                  unsigned depth = 0) {
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&record);
    return specialization != nullptr &&
           llvm::any_of(typeArguments(*specialization),
                        [&](clang::QualType argument) {
                          const clang::CXXRecordDecl *named =
                              argument->getAsCXXRecordDecl();
                          if (named == nullptr || !isLibrary(*named))
                            return anyCallable(argument) ||
                                   argument->isFunctionPointerType() ||
                                   argument->isFunctionType();
                          return depth > 8 || erased(argument) ||
                                 callsProgram(*named, depth + 1);
                        });
  }

  [[nodiscard]] bool computeRunsProgram(const clang::CXXRecordDecl &record) {
    if (isLibrary(record)) {
      const auto *specialization =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&record);
      return specialization != nullptr &&
             llvm::any_of(typeArguments(*specialization),
                          [&](clang::QualType argument) {
                            return runsProgram(argument);
                          });
    }
    const auto wrote = [](const clang::FunctionDecl *special) {
      return special != nullptr && special->isUserProvided();
    };
    return wrote(record.getDestructor()) ||
           llvm::any_of(record.ctors(), wrote) ||
           llvm::any_of(record.methods(),
                        [&](const clang::CXXMethodDecl *method) {
                          return (method->isCopyAssignmentOperator() ||
                                  method->isMoveAssignmentOperator()) &&
                                 wrote(method);
                        }) ||
           llvm::any_of(record.bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return runsProgram(base.getType());
                        }) ||
           llvm::any_of(record.fields(), [&](const clang::FieldDecl *field) {
             return runsProgram(field->getType());
           });
  }

  /// The same, of destroying an object of `type` alone: it runs a destructor
  /// the program wrote, or may (that of a class derived from a polymorphic
  /// one a smart pointer owns).
  [[nodiscard]] bool endsInProgram(clang::QualType type) {
    return endsWith(endings, type, [](clang::QualType) { return true; });
  }
  /// And one that may use what the object borrows: the class that has it holds
  /// a borrow or a callable itself.
  [[nodiscard]] bool usesAtEnd(clang::QualType type) {
    return endsWith(uses, type, [&](clang::QualType part) {
      return tracked(part) || holdsErased(part);
    });
  }
  /// The `Want` of `pin`: after the last constructor, or where the public
  /// members start.
  [[nodiscard]] std::optional<Want> pinWant(const clang::CXXRecordDecl &record,
                                            bool inside) const {
    const clang::SourceManager &sources = ast.getSourceManager();
    const clang::LangOptions &language = ast.getLangOpts();
    const clang::CXXRecordDecl *defined = record.getDefinition();
    const clang::CXXConstructorDecl *last = nullptr;
    clang::SourceLocation at = defined->isStruct()
                                   ? defined->getBraceRange().getBegin()
                                   : clang::SourceLocation();
    for (const clang::Decl *declared : defined->decls()) {
      if (const auto *access = llvm::dyn_cast<clang::AccessSpecDecl>(declared);
          access != nullptr && at.isInvalid() &&
          access->getAccess() == clang::AS_public)
        at = access->getColonLoc();
      if (const auto *generic =
              llvm::dyn_cast<clang::FunctionTemplateDecl>(declared))
        declared = generic->getTemplatedDecl();
      if (const auto *constructor =
              llvm::dyn_cast<clang::CXXConstructorDecl>(declared);
          constructor != nullptr && !constructor->isImplicit())
        last = constructor;
    }
    if (last != nullptr) {
      at = last->getSourceRange().getEnd();
      if (!last->doesThisDeclarationHaveABody()) {
        if (at.isInvalid() || at.isMacroID())
          return std::nullopt;
        const std::optional<clang::Token> next =
            clang::Lexer::findNextToken(at, sources, language);
        if (!next.has_value() || next->isNot(clang::tok::semi))
          return std::nullopt;
        at = next->getLocation();
      }
    }
    if (at.isInvalid() || at.isMacroID())
      return std::nullopt;
    // (On lines of their own, as far in as the constructor is.)
    const unsigned in =
        last != nullptr
            ? sources.getSpellingColumnNumber(last->getBeginLoc()) - 1
            : sources.getSpellingColumnNumber(defined->getBeginLoc()) + 1;
    const std::string line = "\n" + std::string(in, ' ');
    std::string text;
    if (last == nullptr)
      text = line + record.getNameAsString() + "() = default;";
    text += line + deletedCopies(record, line);
    Want wanted;
    wanted.kind = Want::Kind::Write;
    wanted.declaration = defined;
    wanted.level = "likely";
    wanted.aspect = "copies";
    wanted.fact = "deleted";
    wanted.insertions.emplace_back(
        clang::Lexer::getLocForEndOfToken(at, 0, sources, language), text);
    wanted.description =
        "write '" + deletedCopies(record) + "', so that no copy of a '" +
        record.getNameAsString() + "' keeps " +
        (inside ? "views into" : "a callable that uses") + " another one";
    return wanted;
  }

  /// The note for a callable that captures `this` and is kept in the object's
  /// own member: a table of commands.
  [[nodiscard]] static std::string
  ownTableFix(const clang::CXXRecordDecl &record) {
    const std::string name = record.getNameAsString();
    return "let the callable take the object as an argument ('[](" + name +
           " &self, ...) { ... }') and keep it in a 'static const' table; or, "
           "if no '" +
           name + "' is copied or moved, delete its copy operations ('" + name +
           "(const " + name + " &) = delete;')";
  }

  /// The note of a kept callable's `escape` (RFC 0052 §9), which uses an
  /// object of class `object` (as written; empty if it has no one class).
  [[nodiscard]] static std::string keptFix(bool sharedClass,
                                           const std::string &object) {
    if (sharedClass)
      return "capture '[weak = weak_from_this()]' and lock it in the body, "
             "so that the callable does not outlive the object it uses";
    return "a kept callable owns what it uses: capture by value what the body "
           "needs, a 'std::shared_ptr' or 'std::weak_ptr' to the object, or "
           "take the object as the callable's argument" +
           (object.empty() || object.size() > 40 ? std::string()
                                                 : " ('" + object + " &')");
  }

  /// The lambda an initializer makes, through the conversions to the type
  /// that keeps it.
  [[nodiscard]] static const clang::LambdaExpr *
  lambdaIn(const clang::Expr *expression) {
    while (expression != nullptr) {
      expression = expression->IgnoreImplicit()->IgnoreParens();
      if (const auto *lambda = llvm::dyn_cast<clang::LambdaExpr>(expression))
        return lambda;
      if (const auto *construct =
              llvm::dyn_cast<clang::CXXConstructExpr>(expression);
          construct != nullptr && construct->getNumArgs() >= 1)
        expression = construct->getArg(0);
      else if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(expression))
        expression = cast->getSubExpr();
      else if (const auto *temporary =
                   llvm::dyn_cast<clang::MaterializeTemporaryExpr>(expression))
        expression = temporary->getSubExpr();
      else
        return nullptr;
    }
    return nullptr;
  }

  /// RFC 0053, amendment 138: `method`, a library base's, gives an owner of the
  /// object it is called on, whose class the base is of
  /// (`std::enable_shared_from_this<T>`): it points at no place in it.
  [[nodiscard]] static bool givesOwner(const clang::CXXMethodDecl &method) {
    const auto *base = llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(
        method.getParent());
    const auto *owner =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            method.getReturnType()->getAsCXXRecordDecl());
    if (base == nullptr || owner == nullptr || !isLibrary(*base) ||
        !isLibrary(*owner))
      return false;
    const llvm::SmallVector<clang::QualType, 4> of = typeArguments(*base);
    const llvm::SmallVector<clang::QualType, 4> named = typeArguments(*owner);
    if (of.size() != 1 || named.size() != 1 ||
        of.front().getCanonicalType().getUnqualifiedType() !=
            named.front().getCanonicalType().getUnqualifiedType())
      return false;
    const clang::CXXRecordDecl *self = of.front()->getAsCXXRecordDecl();
    return self != nullptr && self->hasDefinition() &&
           self->isDerivedFrom(base);
  }

  /// The class derives from a library base that keeps a library pointer
  /// to it (`std::enable_shared_from_this`, whose member is a
  /// `std::weak_ptr` of the class): it can give a `weak_from_this()`.
  [[nodiscard]] static bool sharesFromThis(const clang::CXXRecordDecl *record) {
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr)
      return false;
    const clang::CXXRecordDecl *self = record->getCanonicalDecl();
    for (const clang::CXXBaseSpecifier &base : record->bases()) {
      const clang::CXXRecordDecl *of = base.getType()->getAsCXXRecordDecl();
      if (of == nullptr || !of->hasDefinition() || !isLibrary(*of))
        continue;
      for (const clang::FieldDecl *field : of->getDefinition()->fields()) {
        const auto *keeps =
            llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
                field->getType()->getAsCXXRecordDecl());
        if (keeps != nullptr && isLibrary(*keeps) &&
            llvm::any_of(typeArguments(*keeps), [&](clang::QualType argument) {
              const clang::CXXRecordDecl *named =
                  argument->getAsCXXRecordDecl();
              return named != nullptr && named->getCanonicalDecl() == self;
            }))
          return true;
      }
    }
    return false;
  }

  /// RFC 0052 §6: the aliasing constructor of a shared pointer
  /// (`std::shared_ptr<T>(owner, pointer)`), which owns what `owner` owns
  /// and points where `pointer` does.
  [[nodiscard]] static bool aliasing(const clang::CXXConstructorDecl &made) {
    return shared(made.getParent()) && made.getNumParams() == 2 &&
           made.getParamDecl(0)->getType()->isReferenceType() &&
           shared(made.getParamDecl(0)
                      ->getType()
                      ->getPointeeType()
                      ->getAsCXXRecordDecl()) &&
           made.getParamDecl(1)->getType()->isPointerType();
  }

  /// RFC 0053 amendment 59: the iterators of the containers inside an object
  /// of `type` that keep each element in a block of its own (the table's
  /// `adds`: a list, a tree), which stay with their element however the
  /// object changes or moves.
  using Iterators = llvm::SmallPtrSet<const clang::Type *, 4>;
  void nodeIterators(
      clang::QualType type, Iterators &found, unsigned depth = 0,
      llvm::SmallVectorImpl<clang::QualType> *containers = nullptr) const {
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || depth > 8 || !record->hasDefinition())
      return;
    record = record->getDefinition();
    if (isLibrary(*record)) {
      const std::string name = qualifiedName(*record);
      const core::LibrarySpec &table = core::LibrarySpec::shipped();
      // (Amendment 234: `std::map<Price, std::list<Order>>`. The lists may
      // move, with their elements where they were.)
      if (const auto *made =
              llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
          made != nullptr && libraryOwner(record) && !shared(record))
        for (const clang::QualType argument : typeArguments(*made))
          nodeIterators(argument, found, depth + 1, containers);
      if (!table.classMember(name, "adds", "insert") &&
          !table.classMember(name, "adds", "push_front"))
        return;
      if (containers != nullptr)
        containers->push_back(type);
      for (const llvm::StringRef member : {"iterator", "const_iterator"})
        for (const clang::NamedDecl *each :
             record->lookup(&ast.Idents.get(member)))
          if (const auto *named = llvm::dyn_cast<clang::TypedefNameDecl>(each))
            found.insert(
                clang::ASTContext::getCanonicalType(named->getUnderlyingType())
                    .getTypePtr());
      return;
    }
    for (const clang::CXXBaseSpecifier &base : record->bases())
      nodeIterators(base.getType(), found, depth + 1, containers);
    for (const clang::FieldDecl *field : record->fields())
      nodeIterators(field->getType(), found, depth + 1, containers);
  }

  /// RFC 0053 amendment 143: an object of `type` is, or has in itself or in a
  /// container, an object that nothing copies or moves, whose class may let it
  /// keep views of itself (amendment 84).
  [[nodiscard]] static bool holdsPinned(clang::QualType type,
                                        unsigned depth = 0) {
    type = clang::ASTContext::getCanonicalType(type.getNonReferenceType());
    if (type->isPointerType())
      return false;
    if (type->isArrayType())
      type = clang::QualType(type->getBaseElementTypeUnsafe(), 0);
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr)
      return false;
    if (!record->hasDefinition() || depth > 8)
      return true;
    // (What a handle names is elsewhere, as what a pointer does.)
    if (runsPromise(type))
      return false;
    if (isStandard(*record)) {
      const auto *specialization =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      return specialization != nullptr &&
             llvm::any_of(typeArguments(*specialization),
                          [&](clang::QualType argument) {
                            return holdsPinned(argument, depth + 1);
                          });
    }
    record = record->getDefinition();
    return pinned(record) ||
           llvm::any_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return holdsPinned(base.getType(), depth + 1);
                        }) ||
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             return holdsPinned(field->getType(), depth + 1);
           });
  }

  /// The iterators of a list or a tree of the library, which `type` is.
  void listPositions(clang::QualType type, Iterators &found) const {
    if (const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
        record != nullptr && isLibrary(*record))
      nodeIterators(type, found);
  }

  /// Every borrow an object of `type` keeps is one of `iterators`.
  [[nodiscard]] bool keepsOnly(clang::QualType type, const Iterators &iterators,
                               unsigned depth = 0) {
    type = clang::ASTContext::getCanonicalType(type.getNonReferenceType());
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    if (iterators.contains(type.getTypePtr()))
      return true;
    if (type->isPointerType() || erased(type) || depth > 8)
      return false;
    if (!tracked(type))
      return true;
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition())
      return false;
    if (record->isEmpty()) // (`std::hash<const Node *>`)
      return true;
    llvm::SmallVector<clang::QualType, 8> parts;
    if (isLibrary(*record)) {
      const auto *specialization =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      if (specialization == nullptr)
        return false;
      // (Amendment 149: `std::unordered_map<const Node *, Iterator>`: nor are
      // the pointers to objects beside them more than references.)
      llvm::copy_if(typeArguments(*specialization), std::back_inserter(parts),
                    [](clang::QualType argument) {
                      return !argument->isPointerType() ||
                             !argument->getPointeeType()->isRecordType();
                    });
    } else {
      record = record->getDefinition();
      for (const clang::CXXBaseSpecifier &base : record->bases())
        parts.push_back(base.getType());
      // (A pointer member is a reference, stored as one is.)
      for (const clang::FieldDecl *field : record->fields())
        if (!field->getType()->isPointerType())
          parts.push_back(field->getType());
    }
    // (One that no part explains keeps something else.)
    return llvm::any_of(parts,
                        [&](clang::QualType part) { return tracked(part); }) &&
           llvm::all_of(parts, [&](clang::QualType part) {
             return keepsOnly(part, iterators, depth + 1);
           });
  }

  /// Every view that an object of `type`, a class of the program, keeps is an
  /// iterator of one of its own lists or trees, and `given` has no such list
  /// and no such iterator: what the object keeps of `given` is a pointer
  /// member, a reference.
  [[nodiscard]] bool keepsAsReference(clang::QualType type,
                                      clang::QualType given) {
    type = type.getNonReferenceType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || isLibrary(*record))
      return false;
    Iterators iterators;
    llvm::SmallVector<clang::QualType, 4> containers;
    nodeIterators(type, iterators, 0, &containers);
    return !iterators.empty() && keepsOnly(type, iterators) &&
           llvm::none_of(containers,
                         [&](clang::QualType container) {
                           return reaches(given, container);
                         }) &&
           llvm::none_of(iterators, [&](const clang::Type *iterator) {
             // (One that nothing made has no object.)
             return !iterator->isIncompleteType() &&
                    reaches(given, clang::QualType(iterator, 0));
           });
  }

  /// An object of the class may keep an iterator into itself: one of its
  /// members is a list or a tree, and another holds iterators of it. (The
  /// end of one is in the object, not in a block of its own.)
  [[nodiscard]] bool linksItself(const clang::CXXRecordDecl &record) {
    if (isLibrary(record) || !record.hasDefinition())
      return false;
    Iterators iterators;
    nodeIterators(ast.getCanonicalTagType(&record), iterators);
    return !iterators.empty() &&
           llvm::any_of(record.getDefinition()->fields(),
                        [&](const clang::FieldDecl *field) {
                          return tracked(field->getType()) &&
                                 keepsOnly(field->getType(), iterators);
                        });
  }

  /// RFC 0053, amendment 86: the class of an object that a copy of one of
  /// `type` copies member by member and that may keep iterators into itself:
  /// the copy's would be into the original.
  [[nodiscard]] const clang::CXXRecordDecl *copiesLinks(clang::QualType type,
                                                        unsigned depth = 0) {
    if (type.isNull() || type->isReferenceType() || depth > 8)
      return nullptr;
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition())
      return nullptr;
    record = record->getDefinition();
    llvm::SmallVector<clang::QualType, 8> parts;
    if (isLibrary(*record)) {
      const auto *specialization =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      if (specialization == nullptr || shared(record) || pureView(type) ||
          erased(type))
        return nullptr;
      llvm::append_range(parts, typeArguments(*specialization));
    } else {
      // (A copy constructor the program wrote copies as it says.)
      if (llvm::any_of(
              record->ctors(), [](const clang::CXXConstructorDecl *made) {
                return made->isCopyConstructor() && made->isUserProvided();
              }))
        return nullptr;
      if (linksItself(*record))
        return record;
      for (const clang::CXXBaseSpecifier &base : record->bases())
        parts.push_back(base.getType());
      for (const clang::FieldDecl *field : record->fields())
        parts.push_back(field->getType());
    }
    for (const clang::QualType part : parts)
      if (const clang::CXXRecordDecl *found = copiesLinks(part, depth + 1))
        return found;
    return nullptr;
  }

  /// Moving an object of `type` moves each of its parts: no class in it has a
  /// move constructor that the program wrote, or none.
  [[nodiscard]] bool movesParts(clang::QualType type, unsigned depth = 0) {
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition() || depth > 8)
      return depth <= 8;
    record = record->getDefinition();
    return isLibrary(*record) ||
           (record->hasMoveConstructor() &&
            llvm::none_of(record->ctors(),
                          [](const clang::CXXConstructorDecl *made) {
                            return made->isMoveConstructor() &&
                                   (made->isUserProvided() ||
                                    made->isDeleted());
                          }) &&
            llvm::all_of(record->bases(),
                         [&](const clang::CXXBaseSpecifier &base) {
                           return movesParts(base.getType(), depth + 1);
                         }) &&
            llvm::all_of(record->fields(), [&](const clang::FieldDecl *field) {
              return movesParts(field->getType(), depth + 1);
            }));
  }

  /// An object of `type` holds a pointer (not to a function).
  [[nodiscard]] bool holdsPointer(clang::QualType type, unsigned depth = 0) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    if (type->isPointerType())
      return !type->isFunctionPointerType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || depth > 12)
      return false;
    record = record->getDefinition();
    return record == nullptr ||
           llvm::any_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return holdsPointer(base.getType(), depth + 1);
                        }) ||
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             return holdsPointer(field->getType(), depth + 1);
           });
  }

  /// A local of this type has a set of borrows the rules follow.
  /// An array holds what its elements do.
  [[nodiscard]] bool tracked(clang::QualType type) {
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    return view(type) || erased(type) ||
           borrowing(type.getNonReferenceType()->getAsCXXRecordDecl()) ||
           // (RFC 0073 §2: what a scope runs, no member of it shows.)
           holdsCoroutine(type) || polymorphicHolder(type);
  }

  /// RFC 0053 §6 (D5): a polymorphic class of the program that is not
  /// final, or a library template of one (a smart pointer to a base):
  /// followed by the flow, with the loans of what it was made from and
  /// none by default. So is a class with a member of such a type.
  [[nodiscard]] bool polymorphicHolder(clang::QualType type,
                                       unsigned depth = 0) {
    type = type.getNonReferenceType();
    if (type->isPointerType())
      type = type->getPointeeType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr || depth > 4)
      return false;
    if (!isLibrary(*record))
      return derivable(*record) || holdsPolymorphic(*record);
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
    return specialization != nullptr &&
           llvm::any_of(typeArguments(*specialization),
                        [&](clang::QualType argument) {
                          // (RFC 0068: a pointer to an object of an aliased
                          // class is a reference, whatever the object holds.)
                          return !(argument->isPointerType() &&
                                   refersToAliased(argument)) &&
                                 polymorphicHolder(argument, depth + 1);
                        });
  }

  /// RFC 0053, amendment 57: a class of the program with a member, or a
  /// base's, that is or owns a polymorphic object (a tree with a vector of
  /// `std::unique_ptr<Node>`). (A base itself is of just its class.)
  [[nodiscard]] bool holdsPolymorphic(const clang::CXXRecordDecl &record) {
    if (record.isLambda() || !record.hasDefinition())
      return false;
    if (const auto [found, first] =
            polymorphicParts.try_emplace(&record, false);
        !first)
      return found->second;
    const auto holds = [&](clang::QualType part) {
      while (const clang::ArrayType *array = ast.getAsArrayType(part))
        part = array->getElementType();
      return !part->isPointerType() && !part->isReferenceType() &&
             polymorphicHolder(part);
    };
    const bool answer =
        llvm::any_of(record.bases(),
                     [&](const clang::CXXBaseSpecifier &base) {
                       const clang::CXXRecordDecl *of =
                           base.getType()->getAsCXXRecordDecl();
                       return of != nullptr && of->hasDefinition() &&
                              !isLibrary(*of) &&
                              holdsPolymorphic(*of->getDefinition());
                     }) ||
        llvm::any_of(record.fields(), [&](const clang::FieldDecl *field) {
          return holds(field->getType());
        });
    polymorphicParts[&record] = answer;
    return answer;
  }

  /// A class of the program followed only for such members.
  [[nodiscard]] static bool
  polymorphicParent(const clang::CXXRecordDecl *record) {
    return record != nullptr && !isLibrary(*record) && !derivable(*record);
  }

  /// A view that points elsewhere (`std::string_view`, an iterator, a
  /// closure): what its member functions return is where it points, not
  /// inside it.
  [[nodiscard]] static bool pointerClass(clang::QualType type) {
    const clang::CXXRecordDecl *record =
        type.getNonReferenceType()->getAsCXXRecordDecl();
    return record != nullptr &&
           (record->hasAttr<clang::PointerAttr>() || record->isLambda());
  }

  /// Something of type `type` holds a view of a library class, itself or in a
  /// part of it, and not only pointers, which are references in memory.
  [[nodiscard]] static bool keepsViews(clang::QualType type,
                                       unsigned depth = 0) {
    if (depth > 8)
      return true;
    type = type.getNonReferenceType();
    if (const auto *array = type->getAsArrayTypeUnsafe())
      return keepsViews(array->getElementType(), depth + 1);
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition())
      return false;
    if (pointerClass(type))
      return !record->isLambda();
    if (const auto *made =
            llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
        made != nullptr && isLibrary(*record))
      return llvm::any_of(typeArguments(*made), [&](clang::QualType argument) {
        return keepsViews(argument, depth + 1);
      });
    record = record->getDefinition();
    return !isLibrary(*record) &&
           (llvm::any_of(record->fields(),
                         [&](const clang::FieldDecl *field) {
                           return !field->getType()->isReferenceType() &&
                                  keepsViews(field->getType(), depth + 1);
                         }) ||
            llvm::any_of(record->bases(),
                         [&](const clang::CXXBaseSpecifier &base) {
                           return keepsViews(base.getType(), depth + 1);
                         }));
  }

  /// A view that owns nothing itself (`std::string_view`, an iterator): a
  /// borrow taken through it points where it points.
  [[nodiscard]] bool pureView(clang::QualType type) {
    type = type.getNonReferenceType();
    return viewClass(type->getAsCXXRecordDecl()) && !holdsOwners(type);
  }

  /// RFC 0053, amendment 231: whether `method`, whose body is in its class,
  /// changes a member that a borrow can point into: `return counters_[name];`,
  /// of a map. Every file that sees the class sees that.
  [[nodiscard]] bool changesInClass(const clang::CXXMethodDecl &method) {
    const clang::FunctionDecl *definition = nullptr;
    const clang::FunctionDecl *const pattern =
        method.getTemplateInstantiationPattern();
    if (isLibrary(method) || !method.hasBody(definition) ||
        !(pattern != nullptr ? pattern : definition)
             ->getLexicalDeclContext()
             ->isRecord())
      return false;
    // (`this->counters_`, or a member of it.)
    const auto ofThis = [](const clang::Expr *place) {
      bool member = false;
      place = place->IgnoreParenImpCasts();
      while (const auto *named = llvm::dyn_cast<clang::MemberExpr>(place)) {
        member = true;
        place = named->getBase()->IgnoreParenImpCasts();
      }
      return member && llvm::isa<clang::CXXThisExpr>(place);
    };
    const auto changes = [&](const clang::Expr *object,
                             const clang::Decl *callee) {
      const auto *called = llvm::dyn_cast_or_null<clang::CXXMethodDecl>(callee);
      return called != nullptr && called->isInstance() && !called->isConst() &&
             object != nullptr && ofThis(object) && lends(object->getType()) &&
             !accessor(*called);
    };
    llvm::SmallVector<const clang::Stmt *, 16> left{definition->getBody()};
    while (!left.empty()) {
      const clang::Stmt *each = left.pop_back_val();
      if (each == nullptr || llvm::isa<clang::LambdaExpr>(each))
        continue;
      if (const auto *call = llvm::dyn_cast<clang::CXXMemberCallExpr>(each);
          call != nullptr &&
          changes(call->getImplicitObjectArgument(), call->getMethodDecl()))
        return true;
      if (const auto *call = llvm::dyn_cast<clang::CXXOperatorCallExpr>(each);
          call != nullptr && call->getNumArgs() != 0 &&
          changes(call->getArg(0), call->getCalleeDecl()))
        return true;
      left.append(each->child_begin(), each->child_end());
    }
    return false;
  }

  /// §6: a non-const member function with a const overload of the same
  /// parameters only gives access, unless its body shows that it does more
  /// (RFC 0053, amendment 231).
  [[nodiscard]] bool accessor(const clang::CXXMethodDecl &method) {
    // An assignment or a swap changes its object, whatever twins it has
    // (C++23's `const` assignment of a `std::pair` or `std::tuple` of
    // references).
    if (method.isConst() || method.isStatic() || changesOnly(method))
      return false;
    const auto [found, inserted] =
        accessors.try_emplace(method.getCanonicalDecl(), false);
    if (!inserted)
      return found->second;
    // An instantiation of a member template is compared as it was written
    // (`find(const K &)` with its const twin).
    const clang::FunctionTemplateDecl *primary = method.getPrimaryTemplate();
    const clang::FunctionDecl *templated =
        primary != nullptr ? primary->getTemplatedDecl() : nullptr;
    const clang::FunctionDecl &mine =
        templated != nullptr ? *templated : method;
    bool twin = false;
    for (const clang::NamedDecl *other :
         method.getParent()->lookup(method.getDeclName())) {
      const auto *candidate =
          llvm::dyn_cast_or_null<clang::CXXMethodDecl>(other->getAsFunction());
      if (candidate == nullptr || !candidate->isConst() ||
          candidate->getNumParams() != mine.getNumParams())
        continue;
      bool same = true;
      for (unsigned i = 0; i < mine.getNumParams() && same; ++i)
        same = clang::ASTContext::hasSameType(
            candidate->getParamDecl(i)->getType(),
            mine.getParamDecl(i)->getType());
      if (same) {
        twin = true;
        break;
      }
    }
    twin = twin && !changesInClass(method);
    accessors[method.getCanonicalDecl()] = twin;
    return twin;
  }

  /// §6: a parameter of a library function that is not a member, taken by
  /// reference, where an overload takes the same object as const, or as one
  /// that is not (`std::get`, `std::begin`): the function only gives access
  /// through it. (The `const` one matters where what an object owns is not
  /// `const` with it, RFC 0053 §7.)
  [[nodiscard]] static bool
  accessorParameter(const clang::ParmVarDecl &parameter, bool pointer = false) {
    const auto *function =
        llvm::dyn_cast<clang::FunctionDecl>(parameter.getDeclContext());
    if (function == nullptr || !isLibrary(*function) ||
        llvm::isa<clang::CXXMethodDecl>(function))
      return false;
    const clang::FunctionDecl *pattern =
        function->getTemplateInstantiationPattern();
    const clang::FunctionDecl &mine = pattern != nullptr ? *pattern : *function;
    const unsigned index = parameter.getFunctionScopeIndex();
    // (Read on the instantiation: libstdc++'s `swap` returns an
    // `enable_if<…>::type` as written.)
    if (index >= mine.getNumParams() || changesOnly(*function))
      return false;
    const clang::QualType type = mine.getParamDecl(index)->getType();
    const auto passes = [&](clang::QualType each) {
      return pointer ? each->isPointerType() : each->isLValueReferenceType();
    };
    if (!passes(type))
      return false;
    const bool constant = type->getPointeeType().isConstQualified();
    return llvm::any_of(
        mine.getDeclContext()->getRedeclContext()->lookup(mine.getDeclName()),
        [&](const clang::NamedDecl *other) {
          const clang::FunctionDecl *candidate = other->getAsFunction();
          if (candidate == nullptr ||
              candidate->getNumParams() != mine.getNumParams())
            return false;
          const clang::QualType twin =
              candidate->getParamDecl(index)->getType();
          return passes(twin) &&
                 twin->getPointeeType().isConstQualified() != constant &&
                 clang::ASTContext::hasSameUnqualifiedType(
                     twin->getPointeeType(), type->getPointeeType());
        });
  }

  /// The overload of an accessor that takes an object that is moved from
  /// (`std::get<0>(std::move(pair))`): it gives access as the others do.
  [[nodiscard]] static bool
  movingAccessor(const clang::ParmVarDecl &parameter) {
    const auto *function =
        llvm::dyn_cast<clang::FunctionDecl>(parameter.getDeclContext());
    if (function == nullptr || !isLibrary(*function) ||
        llvm::isa<clang::CXXMethodDecl>(function))
      return false;
    const clang::FunctionDecl *pattern =
        function->getTemplateInstantiationPattern();
    const clang::FunctionDecl &mine = pattern != nullptr ? *pattern : *function;
    const unsigned index = parameter.getFunctionScopeIndex();
    if (index >= mine.getNumParams() ||
        !mine.getParamDecl(index)->getType()->isRValueReferenceType())
      return false;
    const clang::QualType type =
        mine.getParamDecl(index)->getType()->getPointeeType();
    return llvm::any_of(
        mine.getDeclContext()->getRedeclContext()->lookup(mine.getDeclName()),
        [&](const clang::NamedDecl *other) {
          const clang::FunctionDecl *candidate = other->getAsFunction();
          return candidate != nullptr &&
                 candidate->getNumParams() == mine.getNumParams() &&
                 candidate->getParamDecl(index)
                     ->getType()
                     ->isLValueReferenceType() &&
                 clang::ASTContext::hasSameUnqualifiedType(
                     candidate->getParamDecl(index)
                         ->getType()
                         ->getPointeeType(),
                     type) &&
                 accessorParameter(*candidate->getParamDecl(index));
        });
  }

  /// An assignment, or a function that gives no access (returns nothing:
  /// `swap`), whose `const` twin is not one that only reads.
  [[nodiscard]] static bool changesOnly(const clang::FunctionDecl &function) {
    return function.getReturnType()->isVoidType() ||
           (function.isOverloadedOperator() &&
            (function.getOverloadedOperator() == clang::OO_Equal ||
             clang::isCompoundAssignmentOperator(
                 function.getOverloadedOperator())));
  }

  /// A library class Clang marks as an owner (a container, a smart
  /// pointer).
  [[nodiscard]] static bool libraryOwner(const clang::CXXRecordDecl *record) {
    return record != nullptr && isLibrary(*record) &&
           record->hasAttr<clang::OwnerAttr>();
  }

  /// §8: a library class the table marks `shared`: a pointer whose object
  /// has other owners.
  [[nodiscard]] static bool shared(const clang::CXXRecordDecl *record) {
    return record != nullptr && isLibrary(*record) &&
           core::LibrarySpec::shipped().classIs(qualifiedName(*record),
                                                "shared");
  }

  /// RFC 0052, amendment 17: a library pointer the table marks `apart`: the
  /// object it owns stays where it is when the pointer is moved.
  [[nodiscard]] static bool apart(clang::QualType type) {
    const clang::CXXRecordDecl *record =
        type.getNonReferenceType()->getAsCXXRecordDecl();
    return record != nullptr && isLibrary(*record) &&
           core::LibrarySpec::shipped().classIs(qualifiedName(*record),
                                                "apart");
  }

  /// `method`, called on a pointer of type `object` that is `apart`, gives
  /// the object it owns (`*p`, `p->`, `p.get()`), not a part of the pointer
  /// (`p.get_deleter()`).
  [[nodiscard]] static bool givesApart(const clang::CXXMethodDecl &method,
                                       clang::QualType object) {
    if (!apart(object))
      return false;
    const auto *of = llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(
        object.getNonReferenceType()->getAsCXXRecordDecl());
    if (of == nullptr)
      return false;
    const auto plain = [&](clang::QualType type) {
      if (const clang::ArrayType *array =
              method.getASTContext().getAsArrayType(type))
        type = array->getElementType();
      return type.getCanonicalType().getUnqualifiedType();
    };
    const llvm::SmallVector<clang::QualType, 4> parts = typeArguments(*of);
    const clang::QualType given = method.getReturnType()->getPointeeType();
    return !parts.empty() && !given.isNull() &&
           plain(given) == plain(parts[0]) &&
           (parts.size() < 2 || plain(parts[1]) != plain(parts[0]));
  }

  /// Moving an object of `type` to other storage only copies the pointers in
  /// it: the program wrote no copy or move of it, or of a part of it, that
  /// could make another object of what they own.
  [[nodiscard]] bool movesPlainly(clang::QualType type, unsigned depth = 0) {
    if (type.isNull() || depth > 8)
      return false;
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || apart(type))
      return true;
    if (!record->hasDefinition())
      return false;
    record = record->getDefinition();
    if (isLibrary(*record)) {
      const auto *specialization =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      return specialization == nullptr ||
             llvm::all_of(typeArguments(*specialization),
                          [&](clang::QualType part) {
                            return movesPlainly(part, depth + 1);
                          });
    }
    return llvm::none_of(
               record->methods(),
               [](const clang::CXXMethodDecl *method) {
                 const auto *constructor =
                     llvm::dyn_cast<clang::CXXConstructorDecl>(method);
                 return method->isUserProvided() &&
                        (constructor != nullptr
                             ? constructor->isCopyOrMoveConstructor()
                             : method->isCopyAssignmentOperator() ||
                                   method->isMoveAssignmentOperator());
               }) &&
           llvm::all_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return movesPlainly(base.getType(), depth + 1);
                        }) &&
           llvm::all_of(record->fields(), [&](const clang::FieldDecl *field) {
             return movesPlainly(field->getType(), depth + 1);
           });
  }

  /// The name the table's class rows use: qualified, without inline
  /// namespaces.
  [[nodiscard]] static std::string
  qualifiedName(const clang::NamedDecl &record) {
    std::string name = record.getNameAsString();
    for (const clang::DeclContext *context = record.getDeclContext();
         context != nullptr; context = context->getParent()) {
      if (const auto *space = llvm::dyn_cast<clang::NamespaceDecl>(context)) {
        if (!space->isInline() && !space->isAnonymousNamespace())
          name = (space->getName() + "::" + name).str();
      } else if (const auto *outer =
                     llvm::dyn_cast<clang::CXXRecordDecl>(context)) {
        name = (outer->getName() + "::" + name).str();
      }
    }
    return name;
  }

  /// The type arguments of a library template, packs flattened.
  [[nodiscard]] static llvm::SmallVector<clang::QualType, 4>
  typeArguments(const clang::ClassTemplateSpecializationDecl &specialization) {
    llvm::SmallVector<clang::QualType, 4> types;
    const auto add = [&](const clang::TemplateArgument &argument,
                         const auto &self) -> void {
      if (argument.getKind() == clang::TemplateArgument::Type)
        types.push_back(argument.getAsType());
      else if (argument.getKind() == clang::TemplateArgument::Pack)
        for (const clang::TemplateArgument &inner : argument.pack_elements())
          self(inner, self);
    };
    for (const clang::TemplateArgument &argument :
         specialization.getTemplateArgs().asArray())
      add(argument, add);
    if (llvm::none_of(types,
                      [](clang::QualType each) {
                        return each->isReferenceType() ||
                               each->isFunctionType();
                      }) ||
        !classIs(specialization, "decays"))
      return types;
    // (`_Bind<F(int)>` holds an `F` and an `int`.)
    llvm::SmallVector<clang::QualType, 4> parts;
    for (const clang::QualType each : types)
      if (const auto *binds = each->getAs<clang::FunctionProtoType>()) {
        parts.push_back(binds->getReturnType());
        llvm::append_range(parts, binds->param_types());
      } else {
        parts.push_back(each);
      }
    // (`__bind<const F &, int>` holds an `F`.)
    for (clang::QualType &each : parts)
      if (each->isReferenceType() && !each->getPointeeType()->isFunctionType())
        each = each->getPointeeType().getUnqualifiedType();
    return parts;
  }

private:
  const clang::ASTContext &ast;
  bool relying = false;
  clang::SourceLocation relyingAt;
  const clang::VarDecl *relyingInto = nullptr;
  void noteRelied(llvm::ArrayRef<Leaned> on) {
    for (const Leaned &each : on)
      if (relyingInto != nullptr) {
        auto &by = sentBy[relyingInto];
        if (!llvm::is_contained(by, each))
          by.push_back(each);
      } else if (llvm::none_of(relied, [&](const Relied &one) {
                   return one.on == each;
                 })) {
        relied.push_back({.on = each, .at = relyingAt});
      }
  }

  [[nodiscard]] static bool viewing(Fact which) {
    return which == Fact::FrozenViews || which == Fact::FrozenCalls;
  }
  /// Settled facts; one being computed is assumed to hold (a recursive
  /// type), and a result that leaned on such an assumption is kept only if
  /// it is false, which no assumption can make true.
  /// What `pointees` found.
  struct Pointed {
    bool known = false;
    llvm::SmallVector<clang::QualType, 4> named;
  };
  std::map<std::pair<void *, unsigned>, Pointed> pointed;
  llvm::DenseMap<std::pair<const clang::Type *, unsigned>, bool> facts;
  llvm::DenseSet<std::pair<const clang::Type *, unsigned>> visiting;
  bool assumed = false;
  /// (Nodes: what is asked while one is read may add others.)
  DeclMap<const clang::CXXRecordDecl *, LockedClass> locks;

  /// A question that holds of a class when it holds of something the class
  /// has (RFC 0053's D6 and D7): its settled answers, the classes being
  /// asked, and whether an answer leaned on one of them. A class met again
  /// while it is asked adds nothing its other parts do not, so there it is
  /// taken not to hold; an answer that leaned on that is kept only if it
  /// holds, which no such assumption can undo, or if no class is still
  /// being asked. (Kept while its class was still asked, a "no" would
  /// answer for every class that has this one, whichever was asked first.)
  struct Held {
    llvm::DenseMap<const clang::CXXRecordDecl *, bool> answers;
    llvm::SmallPtrSet<const clang::CXXRecordDecl *, 8> asking;
    bool leaned = false;
  };

  /// Whether an object of `type` ends in a destructor that the program wrote,
  /// of a class that `counts`.
  [[nodiscard]] bool
  endsWith(Held &answers, clang::QualType type,
           llvm::function_ref<bool(clang::QualType)> counts) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    if (type->isPointerType())
      return false;
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr || record->isLambda())
      return false;
    // (RFC 0073 §1: with a coroutine, all that its frame holds.)
    if (holdsCoroutine(type))
      return true;
    return held(answers, record, [&] {
      if (isLibrary(*record)) {
        const auto *specialization =
            llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
        return specialization != nullptr &&
               llvm::any_of(
                   typeArguments(*specialization),
                   [&](clang::QualType argument) {
                     const clang::CXXRecordDecl *owned =
                         argument->getAsCXXRecordDecl();
                     return endsWith(answers, argument, counts) ||
                            (owned != nullptr && owned->hasDefinition() &&
                             !isLibrary(*owned) && owned->isPolymorphic() &&
                             !owned->hasAttr<clang::FinalAttr>());
                   });
      }
      const clang::CXXDestructorDecl *destructor = record->getDestructor();
      return (destructor != nullptr && destructor->isUserProvided() &&
              counts(type)) ||
             llvm::any_of(record->bases(),
                          [&](const clang::CXXBaseSpecifier &base) {
                            return endsWith(answers, base.getType(), counts);
                          }) ||
             llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
               return endsWith(answers, field->getType(), counts);
             });
    });
  }

  Held views;
  Held coroutines;
  Held shown;
  Held borrowers;
  /// `writesThrough`, of a class and of one that is a private part of an
  /// owner.
  Held writers;
  Held privateWriters;

  template <typename Compute>
  [[nodiscard]] static bool
  held(Held &question, const clang::CXXRecordDecl *record, Compute compute) {
    if (const auto found = question.answers.find(record);
        found != question.answers.end())
      return found->second;
    if (question.asking.contains(record)) {
      question.leaned = true;
      return false;
    }
    question.asking.insert(record);
    const bool outer = question.leaned;
    question.leaned = false;
    const bool answer = compute();
    question.asking.erase(record);
    if (answer || !question.leaned || question.asking.empty())
      question.answers[record] = answer;
    question.leaned = !question.asking.empty() && (question.leaned || outer);
    return answer;
  }

  [[nodiscard]] bool fact(Fact which, clang::QualType type) {
    if (relying && !collecting)
      return collect([&] { return fact(which, type); });
    const std::size_t before = pending.size();
    type = type.getCanonicalType().getUnqualifiedType();
    const std::pair<const clang::Type *, unsigned> key{
        type.getTypePtr(), static_cast<unsigned>(which)};
    if (const auto found = facts.find(key); found != facts.end())
      return found->second;
    if (visiting.contains(key)) {
      assumed = true;
      return true;
    }
    visiting.insert(key);
    const bool outer = assumed;
    assumed = false;
    const bool result = compute(which, type);
    visiting.erase(key);
    if (!result)
      forgo(before);
    if (!result || !assumed || visiting.empty())
      facts[key] = result;
    assumed |= outer;
    return result;
  }

  /// Amendment 49: what is asked of a class derived from the one that a
  /// pointer to `type` names, for `which` of the pointer.
  [[nodiscard]] Fact behindAsks(Fact which, clang::QualType type) {
    return which == Fact::Frozen && !type.isConstQualified() &&
                   shareable(type) && overridesChange(type)
               ? Fact::Shareable
               : which;
  }

  /// Amendment 69: a class derived from `type` may change its object in a
  /// function that `type` names: a virtual one that is not `const`. An
  /// interface of `const` functions alone (`virtual double area() const = 0;`)
  /// has none, though a class with no member is safe to share.
  [[nodiscard]] static bool overridesChange(clang::QualType type) {
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition())
      return true;
    const auto changes = [](const clang::CXXRecordDecl *of) {
      return llvm::any_of(of->methods(), [](const clang::CXXMethodDecl *each) {
        return each->isVirtual() && !each->isConst() &&
               !llvm::isa<clang::CXXDestructorDecl>(each);
      });
    };
    record = record->getDefinition();
    return changes(record) ||
           !record->forallBases([&](const clang::CXXRecordDecl *base) {
             return !changes(base);
           });
  }

  /// Amendment 27: `which` of what a pointer to `type` names: of the class,
  /// and of each class the unit derives from it, an object of which may be
  /// there when it has virtual functions. (Amendment 49: what is shareable is
  /// changed through a `const` owner too, so that is asked of them where the
  /// pointer is not one to `const`.)
  [[nodiscard]] bool behind(Fact which, clang::QualType type) {
    if (relying && !collecting)
      return collect([&] { return behind(which, type); });
    const std::size_t before = pending.size();
    if (!fact(which, type))
      return false;
    const Fact asked = behindAsks(which, type);
    if (failing(asked, type) != nullptr) {
      forgo(before);
      return false;
    }
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (collecting && record != nullptr && record->hasDefinition() &&
        derivable(*record->getDefinition()))
      pending.push_back({.which = asked, .record = record->getCanonicalDecl()});
    return true;
  }

  /// Amendment 49: answers `question`, and notes what it leaned on if it holds.
  [[nodiscard]] bool collect(llvm::function_ref<bool()> question) {
    collecting = true;
    pending.clear();
    // (Answers that are kept do not say what they leaned on.)
    auto kept = std::move(facts);
    facts.clear();
    const bool holds = question();
    facts = std::move(kept);
    collecting = false;
    if (holds)
      noteRelied(pending);
    pending.clear();
    return holds;
  }
  /// What a question that does not hold leaned on so far.
  void forgo(std::size_t before) {
    if (!collecting || pending.size() == before)
      return;
    pending.resize(before);
    facts.clear();
  }
  bool collecting = false;
  llvm::SmallVector<Leaned, 4> pending;

  [[nodiscard]] const clang::CXXRecordDecl *failing(Fact which,
                                                    clang::QualType type) {
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || record->getDefinition() == nullptr ||
        !derivable(*record->getDefinition()))
      return nullptr;
    if (!derived.has_value()) {
      derived.emplace();
      Derived(*derived).TraverseDecl(ast.getTranslationUnitDecl());
    }
    llvm::SmallVector<const clang::CXXRecordDecl *, 8> all{
        record->getCanonicalDecl()};
    llvm::SmallPtrSet<const clang::CXXRecordDecl *, 8> found;
    while (!all.empty())
      for (const clang::CXXRecordDecl *each :
           derived->lookup(all.pop_back_val())) {
        if (!found.insert(each).second)
          continue;
        if (!fact(which, ast.getCanonicalTagType(each)))
          return each;
        all.push_back(each->getCanonicalDecl());
      }
    return nullptr;
  }

public:
  /// Amendment 49: gives `each` the classes that the unit derives from one that
  /// has `Leaned::which`, and that have not: what other units may lean on.
  void forEachUnfit(
      llvm::function_ref<void(Leaned, const clang::CXXRecordDecl &)> each) {
    if (!derived.has_value()) {
      derived.emplace();
      Derived(*derived).TraverseDecl(ast.getTranslationUnitDecl());
    }
    llvm::SmallVector<const clang::CXXRecordDecl *, 16> bases;
    for (const auto &[base, classes] : *derived)
      if (base->hasDefinition() && derivable(*base->getDefinition()) &&
          base->isExternallyVisible())
        bases.push_back(base);
    llvm::sort(bases, [&](const auto *a, const auto *b) {
      return ast.getSourceManager().isBeforeInTranslationUnit(a->getLocation(),
                                                              b->getLocation());
    });
    for (const clang::CXXRecordDecl *base : bases)
      for (const Fact which : AllFacts) {
        const clang::QualType type = ast.getCanonicalTagType(base);
        if (fact(which, type))
          if (const clang::CXXRecordDecl *unfit = failing(which, type))
            each({.which = which, .record = base}, *unfit);
      }
  }

private:
  using DerivedClasses =
      llvm::DenseMap<const clang::CXXRecordDecl *,
                     llvm::SmallVector<const clang::CXXRecordDecl *, 2>>;
  std::optional<DerivedClasses> derived;

  /// The classes of the program that the unit defines.
  class Defined final : public CodeVisitor<Defined> {
  public:
    explicit Defined(DeclSet<const clang::CXXRecordDecl *> &all) : all(all) {}
    // RecursiveASTVisitor's names.
    // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
    bool TraverseDecl(clang::Decl *declaration) {
      // (None of the library's, nor a function's own.)
      if (declaration != nullptr &&
          !llvm::isa<clang::TranslationUnitDecl>(declaration) &&
          (llvm::isa<clang::FunctionDecl>(declaration) ||
           isLibrary(*declaration)))
        return true;
      return CodeVisitor<Defined>::TraverseDecl(declaration);
    }
    bool VisitCXXRecordDecl(clang::CXXRecordDecl *record) {
      if (record->isThisDeclarationADefinition() && definedElsewhere(*record))
        all.insert(record);
      return true;
    }
    // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

  private:
    DeclSet<const clang::CXXRecordDecl *> &all;
  };

  /// The classes of the program the unit derives from each of its others.
  class Derived final : public CodeVisitor<Derived> {
  public:
    explicit Derived(DerivedClasses &of) : of(of) {}
    // RecursiveASTVisitor's names.
    // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-convert-member-functions-to-static)
    [[nodiscard]] bool shouldVisitTemplateInstantiations() const {
      return true;
    }
    bool VisitCXXRecordDecl(clang::CXXRecordDecl *record) {
      if (record->isThisDeclarationADefinition() &&
          !record->isDependentContext())
        for (const clang::CXXBaseSpecifier &base : record->bases())
          if (const clang::CXXRecordDecl *from =
                  base.getType()->getAsCXXRecordDecl();
              from != nullptr && !isLibrary(*from))
            of[from->getCanonicalDecl()].push_back(record);
      return true;
    }
    // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-convert-member-functions-to-static)

  private:
    DerivedClasses &of;
  };

  [[nodiscard]] bool compute(Fact which, clang::QualType type) {
    const bool sends = which == Fact::Sendable || which == Fact::SendableMember;
    const bool freezes = which == Fact::Frozen || viewing(which);
    if (which == Fact::SendableMember && besideList != nullptr &&
        besideList->contains(type.getTypePtr()))
      return true;
    if (const clang::ArrayType *array = ast.getAsArrayType(type))
      return fact(which, array->getElementType());
    if (type->isFunctionType())
      return false;
    if (pointerLike(type)) {
      const clang::QualType pointee = type->getPointeeType();
      return which != Fact::Shareable &&
             (behind(Fact::Shareable, pointee) ||
              (viewing(which) && pointee.isConstQualified() &&
               behind(which, pointee)));
    }
    if (!type->isRecordType())
      return which != Fact::Shareable;
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr && record->getDefinition() == nullptr &&
        saidByArguments(*record))
      return computeLibrary(which, type, *record);
    if (record != nullptr && record->getDefinition() == nullptr &&
        definedElsewhere(*record)) {
      if (collecting)
        pending.push_back(
            {.which = which, .record = record->getCanonicalDecl()});
      return true;
    }
    if (record == nullptr || record->getDefinition() == nullptr)
      return false;
    record = record->getDefinition();
    if (isLibrary(*record))
      return computeLibrary(which, type, *record);
    // (RFC 0073 §6: what a coroutine keeps, its type does not say.)
    if (coroutineClass(record))
      return false;
    if (sends) {
      return llvm::all_of(record->bases(),
                          [&](const clang::CXXBaseSpecifier &base) {
                            return fact(which, base.getType());
                          }) &&
             llvm::all_of(record->fields(), [&](const clang::FieldDecl *field) {
               return fact(which, field->getType());
             });
    }
    if (freezes) {
      if (shareable(type))
        return true;
      if (llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
            return ownCallable(*field);
          }))
        return false;
      return llvm::all_of(record->bases(),
                          [&](const clang::CXXBaseSpecifier &base) {
                            return fact(which, base.getType());
                          }) &&
             llvm::all_of(record->fields(), [&](const clang::FieldDecl *field) {
               return field->isMutable() ? shareable(field->getType())
                                         : fact(which, field->getType());
             });
    }
    const LockedClass &info = lockedClass(*record);
    return llvm::all_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return shareable(base.getType());
                        }) &&
           llvm::all_of(record->fields(), [&](const clang::FieldDecl *field) {
             return info.threads.contains(field) || sharedMember(*field) ||
                    (info.locked.contains(field) && lockedSends(info, *field));
           });
  }

public:
  /// RFC 0046, amendment 73: `record`, a class of the program that this unit
  /// only names (`class Impl;`), is defined in another file, whose record says
  /// whether its objects may be sent or shared: the link asks it. (A struct of
  /// a library in C, `struct sqlite3;`, has none.)
  [[nodiscard]] static bool
  definedElsewhere(const clang::CXXRecordDecl &record) {
    return !isLibrary(record) && record.isExternallyVisible() &&
           record.getIdentifier() != nullptr && !record.isDependentContext() &&
           !llvm::isa<clang::ClassTemplateSpecializationDecl>(record) &&
           record.getDescribedClassTemplate() == nullptr &&
           !record.getDeclContext()->isExternCContext() &&
           !record.isInvalidDecl();
  }

private:
  /// What the lock guards in `field` may go from the thread that has the lock
  /// to the next. RFC 0046, amendment 50: the iterators of a list or a tree
  /// that the same lock guards may too (the map beside the list of a cache).
  [[nodiscard]] bool lockedSends(const LockedClass &info,
                                 const clang::FieldDecl &field) {
    if (sendableMember(field.getType()))
      return true;
    Iterators iterators;
    for (const clang::FieldDecl *beside : info.locked)
      if (beside != &field)
        listPositions(beside->getType(), iterators);
    if (iterators.empty())
      return false;
    auto kept = std::move(facts);
    facts.clear();
    const Iterators *outer = std::exchange(besideList, &iterators);
    const bool sends = fact(Fact::SendableMember, field.getType());
    besideList = outer;
    facts = std::move(kept);
    return sends;
  }
  const Iterators *besideList = nullptr;

  /// RFC 0046 amendment 38: a library class that nothing in the unit has made
  /// yet (the pairs of a map that is only a member of a class) and whose
  /// template says that its arguments are all there is to it: an owner, or one
  /// of whose members each has the type of an argument.
  [[nodiscard]] static bool
  saidByArguments(const clang::CXXRecordDecl &record) {
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&record);
    if (specialization == nullptr || !isLibrary(record))
      return false;
    const clang::CXXRecordDecl *pattern =
        specialization->getSpecializedTemplate()
            ->getTemplatedDecl()
            ->getDefinition();
    if (pattern == nullptr)
      return false;
    return pattern->hasAttr<clang::OwnerAttr>() ||
           (llvm::all_of(pattern->fields(),
                         [](const clang::FieldDecl *field) {
                           return field->getType()->isTemplateTypeParmType();
                         }) &&
            emptyBases(*pattern));
  }

  /// No base of `pattern`, a template's class, has a member.
  [[nodiscard]] static bool emptyBases(const clang::CXXRecordDecl &pattern,
                                       unsigned depth = 0) {
    return llvm::all_of(
        pattern.bases(), [&](const clang::CXXBaseSpecifier &base) {
          clang::QualType type = base.getType();
          const auto *of = type->getAs<clang::TemplateSpecializationType>();
          for (; of != nullptr && of->isTypeAlias();
               of = type->getAs<clang::TemplateSpecializationType>())
            type = of->getAliasedType();
          const clang::CXXRecordDecl *from = type->getAsCXXRecordDecl();
          if (of != nullptr)
            if (const auto *named =
                    llvm::dyn_cast_or_null<clang::ClassTemplateDecl>(
                        of->getTemplateName().getAsTemplateDecl()))
              from = named->getTemplatedDecl();
          if (from != nullptr)
            from = from->getDefinition();
          return from != nullptr && from->field_empty() && depth < 8 &&
                 emptyBases(*from, depth + 1);
        });
  }

  [[nodiscard]] bool computeLibrary(Fact which, clang::QualType type,
                                    const clang::CXXRecordDecl &record) {
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&record);
    const llvm::SmallVector<clang::QualType, 4> arguments =
        specialization != nullptr ? typeArguments(*specialization)
                                  : llvm::SmallVector<clang::QualType, 4>();
    const auto all = [&](Fact of) {
      return llvm::all_of(arguments, [&](clang::QualType argument) {
        // (The class that a base is a base of, `std::enable_shared_from_this`,
        // is asked for itself: a callback in a member it locks is no reason.)
        const clang::CXXRecordDecl *self = argument->getAsCXXRecordDecl();
        return (self != nullptr && self->hasDefinition() &&
                self->isDerivedFrom(&record)) ||
               fact(of, argument);
      });
    };
    const bool freezes = which == Fact::Frozen || viewing(which);
    const bool synchronized =
        tableIs(type, "lock") || tableIs(type, "shareable");
    if (which == Fact::Shareable)
      // (A `std::array` is its elements, as an array is: amendment 41.)
      return synchronized ? all(Fact::Sendable)
                          : tableIs(type, "values") && record.hasDefinition() &&
                                record.isAggregate() && !arguments.empty() &&
                                fact(which, arguments.front());
    if (synchronized)
      return freezes || all(Fact::Sendable);
    // RFC 0060 §4: its `const` functions change it.
    if (freezes && tableIs(type, "unsynchronized"))
      return false;
    if (guardClass(type))
      return false;
    if (shared(&record)) {
      if (arguments.empty())
        return false;
      const clang::QualType pointee = arguments.front();
      return (pointee.isConstQualified() &&
              behind(freezes ? which : Fact::Frozen, pointee)) ||
             behind(Fact::Shareable, pointee);
    }
    if (apart(type) && !arguments.empty())
      return behind(which, arguments.front()) && all(which);
    if (threadClass(type))
      return true;
    if (viewClass(&record) && !viewing(which) &&
        (besideList == nullptr || !keepsOnly(type, *besideList)))
      return false;
    if (erased(type)) {
      // A `const` path to a future waits for its result or reads it, and
      // two threads may.
      if (which == Fact::Frozen && !arguments.empty() &&
          llvm::none_of(arguments, [](clang::QualType argument) {
            return argument->isFunctionType();
          }))
        return all(Fact::Frozen);
      if (which == Fact::FrozenCalls)
        return !arguments.empty() &&
               (arguments.front()->isFunctionType() || all(which));
      // §8: what an erased object holds is not in its type. A future names
      // its result; a callable's signature names nothing it captured.
      if (which == Fact::SendableMember)
        return true;
      if (freezes || arguments.empty())
        return false;
      return llvm::none_of(arguments,
                           [](clang::QualType argument) {
                             return argument->isFunctionType();
                           }) &&
             all(Fact::Sendable);
    }
    // (What an owner keeps, its arguments say.)
    if (viewing(which) && !holdsOwners(type) &&
        writesThrough(type, 0, {.owned = true}))
      return false;
    return all(which);
  }

  std::array<llvm::DenseMap<const clang::CXXRecordDecl *, bool>, 2> selfOwners;
  llvm::DenseMap<const clang::CXXRecordDecl *, bool> polymorphicParts;
  Held mutables;
  Held selfCallers;
  /// (Nodes, so that a set stays where it is.)
  DeclMap<const clang::CXXRecordDecl *, OwnFields> ownFields;
  llvm::DenseMap<const clang::CXXRecordDecl *, bool> selfCaptures;
  DeclMap<std::pair<const clang::CXXRecordDecl *, bool>, bool> selfStarts;
  Held programs;
  Held endings;
  Held uses;
  llvm::DenseMap<const clang::CXXRecordDecl *, bool> erasures;
  llvm::DenseMap<const clang::FunctionProtoType *,
                 llvm::SmallVector<const clang::ParmVarDecl *, 4>>
      parameters;
  llvm::DenseMap<const clang::CXXMethodDecl *, bool> accessors;
  std::array<
      llvm::DenseMap<std::pair<const clang::Type *, const clang::Type *>, bool>,
      2>
      reaching;
  /// The same, past no shared pointer (`reachesShared`).
  llvm::DenseMap<std::pair<const clang::Type *, const clang::Type *>, bool>
      alone;
  /// And past no pointer that stands apart (`movesInside`).
  llvm::DenseMap<std::pair<const clang::Type *, const clang::Type *>, bool>
      moving;
  /// What `leadsOut` said.
  llvm::DenseMap<const clang::CXXRecordDecl *, bool> leading;
  /// And `sharesUnsent`.
  llvm::DenseMap<const clang::CXXRecordDecl *, bool> unsent;
  /// RFC 0052 §2: how many classes deep a question about types is followed
  /// before it is taken to reach everything. Each class is visited once per
  /// question, so this bounds only the recursion; the library's own classes
  /// nest deeper than ten (libc++'s `std::variant` has eleven bases above
  /// its union).
  static constexpr unsigned Deepest = 64;

  /// RFC 0053 §5 (D4): a library template one of whose type arguments is a
  /// pointer or a class that borrows (`std::vector<T *>`,
  /// `std::optional<std::reference_wrapper<T>>`, `std::unique_ptr<Flip>`):
  /// a view of what it is made from, however it is made.
  [[nodiscard]] bool libraryOfViews(const clang::CXXRecordDecl &record) {
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&record);
    if (specialization == nullptr || erased(ast.getCanonicalTagType(&record)))
      return false;
    return llvm::any_of(
        typeArguments(*specialization), [&](clang::QualType argument) {
          if (pointerLike(argument))
            return true;
          // (A C library's struct, `FILE`, points into what the C library
          // keeps.)
          const clang::CXXRecordDecl *of = argument->getAsCXXRecordDecl();
          return of != nullptr && of != &record &&
                 (!isLibrary(*of) || !of->isCLike() ||
                  llvm::isa<clang::ClassTemplateSpecializationDecl>(of)) &&
                 borrowing(of, 1);
        });
  }

  /// The classes a search has visited, owned or not.
  using Seen =
      llvm::SmallDenseSet<std::pair<const clang::CXXRecordDecl *, unsigned>,
                          16>;
  llvm::DenseMap<std::pair<const clang::CXXRecordDecl *, const clang::Type *>,
                 bool>
      borrowsOf;

  /// The signature that a class which erases a callable is called with.
  [[nodiscard]] static const clang::FunctionType *
  signatureOf(const clang::CXXRecordDecl &record) {
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&record);
    if (specialization != nullptr && isLibrary(record))
      for (const clang::QualType argument : typeArguments(*specialization))
        if (const auto *signature = argument->getAs<clang::FunctionType>())
          return signature;
    return nullptr;
  }

  // NOLINTNEXTLINE(misc-no-recursion)
  bool pointsInto(clang::QualType type, clang::QualType place,
                  llvm::SmallPtrSetImpl<const clang::Type *> &visited) {
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    if (type->isReferenceType() || type->isFunctionType() ||
        !visited.insert(type.getCanonicalType().getTypePtr()).second)
      return false;
    if (type->isPointerType()) {
      const clang::QualType object = type->getPointeeType();
      return (!object->isVoidType() && !object->isFunctionType() &&
              reaches(place, object)) ||
             pointsInto(object, place, visited);
    }
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || pureView(type) || !record->hasDefinition())
      return false;
    if (isLibrary(*record))
      return anyArgument(*record, [&](clang::QualType argument) {
        return pointsInto(argument, place, visited);
      });
    record = record->getDefinition();
    return llvm::any_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return pointsInto(base.getType(), place, visited);
                        }) ||
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             return pointsInto(field->getType(), place, visited);
           });
  }

  /// The types the borrowing members of an object of `type` name (as
  /// `keepsBorrow` finds them); false when it erases what it holds, or is
  /// incomplete, and so may point to anything. With `all`, what a shared
  /// pointer points to is named as well, and a class that may be a base says
  /// too little.
  [[nodiscard]] bool pointees(clang::QualType type,
                              llvm::SmallVectorImpl<clang::QualType> &named,
                              Seen &seen, unsigned depth, Taken how = {}) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    if (type->isPointerType()) {
      named.push_back(type->getPointeeType());
      return true;
    }
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    // (What a `FILE` keeps is not the program's.)
    if (record == nullptr || opaque(*record))
      return true;
    if (depth <= Deepest &&
        (record->getDefinition() == nullptr
             ? saidByArguments(*record)
             : how.calls && erased(type) && !tableIs(type, "erased")))
      return !anyArgument(*record, [&](clang::QualType argument) {
        return !pointees(argument, named, seen, depth + 1,
                         {.all = how.all, .calls = how.calls});
      });
    record = record->getDefinition();
    if (asShown && !how.calls && record != nullptr && erased(type) &&
        !view(type))
      return true;
    // (An owner of WeaveC's own headers says so: `weavec::task_detail::waiter`
    // keeps the handle of the coroutine that it is a part of.)
    if (record != nullptr && isLibrary(*record) && !isStandard(*record) &&
        record->hasAttr<clang::OwnerAttr>())
      return true;
    if (const clang::FunctionType *signature =
            how.calls && record != nullptr && erased(type)
                ? signatureOf(*record)
                : nullptr)
      return pointees(
          signature->getReturnType()->isReferenceType()
              ? ast.getPointerType(
                    signature->getReturnType().getNonReferenceType())
              : signature->getReturnType(),
          named, seen, depth + 1, {.all = true, .calls = true});
    if (record == nullptr || depth > Deepest || erased(type) ||
        coroutineClass(record) || declaresBorrows(*record) ||
        (how.all && !how.exact && mayDerive(*record)))
      return false;
    if (how.all && !how.exact &&
        namedDerived(*record, [&](clang::QualType whole) {
          return !pointees(whole, named, seen, depth + 1,
                           {.exact = true, .all = true, .calls = how.calls});
        }))
      return false;
    if (synchronizer(*record) ||
        !seen.insert({record, how.owned ? 1U : 0U}).second)
      return true;
    if (how.all && shared(record))
      (void)anyArgument(*record, [&](clang::QualType element) {
        named.push_back(element);
        return false;
      });
    if (says(*record) == Says::Arguments)
      return !anyArgument(*record, [&](clang::QualType argument) {
        // (A `std::weak_ptr` leads to an object that is not in it.)
        if (how.calls && !libraryOwner(record) && argument->isRecordType() &&
            !record->isEmpty() &&
            !holdsInside(type, argument.getUnqualifiedType()))
          named.push_back(argument);
        return !pointees(argument, named, seen, depth + 1,
                         {.all = how.all, .calls = how.calls});
      });
    if (anyElement(*record, [&](clang::QualType element) {
          return !pointees(element, named, seen, depth + 1,
                           {.all = how.all, .calls = how.calls});
        }))
      return false;
    const bool owner = ownsPointers(*record, how.owned);
    const auto member = [&](clang::QualType of, bool borrowed) {
      while (const clang::ArrayType *array = ast.getAsArrayType(of))
        of = array->getElementType();
      if (of->isReferenceType()) {
        named.push_back(of->getPointeeType());
        return true;
      }
      if (of->isPointerType()) {
        if (of->isFunctionPointerType())
          return true;
        if (owner && !borrowed && ownsBlock(*record, of))
          return pointees(of->getPointeeType(), named, seen, depth + 1,
                          {.all = how.all, .calls = how.calls});
        named.push_back(of->getPointeeType());
        return true;
      }
      return pointees(
          of, named, seen, depth + 1,
          {.owned = owner && privatePart(*record, of->getAsCXXRecordDecl()),
           .exact = true,
           .all = how.all,
           .calls = how.calls});
    };
    return llvm::all_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return !shows(*record, base.getAccessSpecifier()) ||
                                 member(base.getType(), false);
                        }) &&
           llvm::all_of(record->fields(), [&](const clang::FieldDecl *field) {
             return !shows(*record, field->getAccess()) ||
                    member(field->getType(),
                           hasAnnotation(annotationsOf(field->getType(), ast),
                                         BorrowedAnnotation));
           });
  }

  /// The class whose file `keepsBorrow` reads for; null for this one.
  const clang::CXXRecordDecl *shownFrom = nullptr;

  [[nodiscard]] bool keepsBorrow(const clang::CXXRecordDecl *record,
                                 clang::QualType given, Seen &seen,
                                 unsigned depth, bool owned) {
    if (record != nullptr &&
        (opaque(*record) || (shownFrom != nullptr && !record->hasDefinition() &&
                             !isLibrary(*record))))
      return false;
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr || depth > Deepest)
      return true;
    if (synchronizer(*record) || !seen.insert({record, owned ? 1U : 0U}).second)
      return false;
    if (shownFrom != nullptr && hiddenFrom(*shownFrom, *record))
      return false;
    // (RFC 0073 §1: a coroutine that a part of it runs was given what it holds
    // where that was made.)
    if (coroutineClass(record))
      return false;
    if (erased(ast.getCanonicalTagType(record)))
      return true;
    if (says(*record) == Says::Arguments)
      return anyArgument(*record, [&](clang::QualType argument) {
        if (argument->isPointerType())
          return reachesObject(given, argument->getPointeeType());
        const clang::CXXRecordDecl *of = argument->getAsCXXRecordDecl();
        return of != nullptr && keepsBorrow(of, given, seen, depth + 1, false);
      });
    if (anyElement(*record, [&](clang::QualType element) {
          if (element->isPointerType())
            return !element->isFunctionPointerType() &&
                   reachesObject(given, element->getPointeeType());
          const clang::CXXRecordDecl *of = element->getAsCXXRecordDecl();
          return of != nullptr &&
                 keepsBorrow(of, given, seen, depth + 1, false);
        }))
      return true;
    const bool owner = ownsPointers(*record, owned);
    const auto member = [&](clang::QualType type, bool borrowed) {
      while (const clang::ArrayType *array = ast.getAsArrayType(type))
        type = array->getElementType();
      if (type->isReferenceType())
        return !type->getPointeeType()->isFunctionType() &&
               reachesObject(given, type->getPointeeType());
      if (type->isPointerType()) {
        if (type->isFunctionPointerType())
          return false;
        if (owner && !borrowed && ownsBlock(*record, type)) {
          // An owner's own block: what is in it may borrow. RFC 0053 §5:
          // a block of pointers (`std::vector<T *>`'s) borrows what they
          // point to.
          const clang::QualType block = type->getPointeeType();
          if (block->isPointerType())
            return !block->isFunctionPointerType() &&
                   reachesObject(given, block->getPointeeType());
          const clang::CXXRecordDecl *of = block->getAsCXXRecordDecl();
          return of != nullptr &&
                 keepsBorrow(of, given, seen, depth + 1, false);
        }
        return reachesObject(given, type->getPointeeType());
      }
      const clang::CXXRecordDecl *of = type->getAsCXXRecordDecl();
      return of != nullptr && keepsBorrow(of, given, seen, depth + 1,
                                          owner && privatePart(*record, of));
    };
    return llvm::any_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return shows(*record, base.getAccessSpecifier()) &&
                                 member(base.getType(), false);
                        }) ||
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             return shows(*record, field->getAccess()) &&
                    member(field->getType(),
                           hasAnnotation(annotationsOf(field->getType(), ast),
                                         BorrowedAnnotation));
           });
  }

  /// A class of the program, or one of the library's that is made of one
  /// (`std::vector<Node>`) or of what the program chose (a `std::variant`).
  [[nodiscard]] bool madeForProgram(const clang::CXXRecordDecl &record,
                                    unsigned depth = 0) {
    if (!isLibrary(record))
      return true;
    const auto *made =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&record);
    return made != nullptr && depth <= Deepest &&
           (core::LibrarySpec::shipped().classIs(qualifiedName(record),
                                                 "alternatives") ||
            anyArgument(record, [&](clang::QualType argument) {
              const clang::CXXRecordDecl *of = argument->getAsCXXRecordDecl();
              return of != nullptr && madeForProgram(*of, depth + 1);
            }));
  }

  [[nodiscard]] bool search(clang::QualType given, clang::QualType target,
                            Seen &seen, unsigned depth, Taken how = {}) {
    given = given.getNonReferenceType().getCanonicalType();
    while (const clang::ArrayType *array = ast.getAsArrayType(given))
      given = array->getElementType().getCanonicalType();
    if (depth > Deepest)
      return true;
    if (related(given, target))
      return true;
    if (given->isVoidType())
      return true;
    if (given->isCharType() || given->isStdByteType())
      return target->isCharType() || target->isStdByteType();
    const clang::CXXRecordDecl *record = given->getAsCXXRecordDecl();
    if (record == nullptr)
      return false;
    record = record->getDefinition();
    if (record == nullptr)
      return true;
    if (!how.exact && mayDerive(*record))
      return true;
    if (!how.exact && namedDerived(*record, [&](clang::QualType whole) {
          return search(whole, target, seen, depth + 1,
                        {.exact = true, .alone = how.alone, .near = how.near});
        }))
      return true;
    if (coroutineClass(record))
      return true;
    if (synchronizer(*record) ||
        !seen.insert({record, how.owned ? 1U : 0U}).second ||
        (how.alone && shared(record)) ||
        (how.near && apart(ast.getCanonicalTagType(record))))
      return false;
    if (isLibrary(*record) &&
        core::LibrarySpec::shipped().classIs(qualifiedName(*record), "erased"))
      return searchErased(*record, target, seen, depth,
                          {.alone = how.alone, .near = how.near});
    // An object of the program's is in one of the standard library's only
    // where a type argument says so.
    if (const clang::CXXRecordDecl *of = target->getAsCXXRecordDecl();
        of != nullptr && madeForProgram(*of) && says(*record) != Says::Members)
      return anyArgument(*record, [&](clang::QualType argument) {
        return !argument->isPointerType() &&
               search(argument, target, seen, depth + 1,
                      {.alone = how.alone, .near = how.near});
      });
    // A number is in one where an argument says so too, or a member function
    // gives a reference or a pointer to it (`std::ostream::iword`): not the
    // counts and flags it keeps for itself (a `std::variant`'s index may be an
    // `unsigned char`).
    if (target->isArithmeticType() &&
        (target->isAnyCharacterType()
             ? libraryOwner(record) &&
                   llvm::isa<clang::ClassTemplateSpecializationDecl>(record)
             : says(*record) == Says::Arguments))
      return anyArgument(*record,
                         [&](clang::QualType argument) {
                           return !argument->isPointerType() &&
                                  search(
                                      argument, target, seen, depth + 1,
                                      {.alone = how.alone, .near = how.near});
                         }) ||
             givesOut(*record, target);
    if (anyElement(*record, [&](clang::QualType element) {
          return !element->isPointerType() &&
                 search(element, target, seen, depth + 1,
                        {.alone = how.alone, .near = how.near});
        }))
      return true;
    // An owner's pointers are its own blocks.
    const bool owner = ownsPointers(*record, how.owned);
    const auto member = [&](clang::QualType type) {
      while (const clang::ArrayType *array = ast.getAsArrayType(type))
        type = array->getElementType();
      if (type->isReferenceType())
        return false;
      if (type->isPointerType())
        return owner && !type->isFunctionPointerType() &&
               ownsBlock(*record, type) &&
               search(type->getPointeeType(), target, seen, depth + 1,
                      {.alone = how.alone, .near = how.near});
      return search(
          type, target, seen, depth + 1,
          {.owned = owner && privatePart(*record, type->getAsCXXRecordDecl()),
           .exact = true,
           .alone = how.alone,
           .near = how.near});
    };
    return llvm::any_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return member(base.getType());
                        }) ||
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             return member(field->getType());
           });
  }

  /// Whether a public member function of `record`, or of a base, returns a
  /// reference or a pointer to a `target`.
  [[nodiscard]] static bool givesOut(const clang::CXXRecordDecl &record,
                                     clang::QualType target,
                                     unsigned depth = 0) {
    return depth <= Deepest &&
           (llvm::any_of(record.methods(),
                         [&](const clang::CXXMethodDecl *method) {
                           const clang::QualType given =
                               method->getReturnType();
                           return method->getAccess() == clang::AS_public &&
                                  pointerLike(given) &&
                                  clang::ASTContext::hasSameUnqualifiedType(
                                      given->getPointeeType(), target);
                         }) ||
            llvm::any_of(
                record.bases(), [&](const clang::CXXBaseSpecifier &base) {
                  const clang::CXXRecordDecl *of =
                      base.getType()->getAsCXXRecordDecl();
                  return of != nullptr && of->hasDefinition() &&
                         givesOut(*of->getDefinition(), target, depth + 1);
                }));
  }

  /// What a library container with a destructor keeps in blocks its
  /// members do not name (`std::map`'s and `std::list`'s nodes are
  /// pointers to a base) is known by its type arguments: whether `holds` of
  /// one.
  [[nodiscard]] static bool
  anyElement(const clang::CXXRecordDecl &record,
             llvm::function_ref<bool(clang::QualType argument)> holds) {
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&record);
    return specialization != nullptr && libraryOwner(&record) &&
           llvm::any_of(typeArguments(*specialization), holds);
  }

  /// A class of the program an object of which may be of a derived class.
  [[nodiscard]] static bool derivable(const clang::CXXRecordDecl &record) {
    return !isLibrary(record) && record.isPolymorphic() &&
           !record.hasAttr<clang::FinalAttr>();
  }

  /// RFC 0053, amendment 112: whether `holds` of a class that `record`, a
  /// `Base<Derived>`, names and that is derived from it: its functions convert
  /// `*this` to that.
  [[nodiscard]] bool
  namedDerived(const clang::CXXRecordDecl &record,
               llvm::function_ref<bool(clang::QualType)> holds) const {
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&record);
    return !asWritten && specialization != nullptr && !isLibrary(record) &&
           llvm::any_of(typeArguments(*specialization),
                        [&](clang::QualType argument) {
                          const clang::CXXRecordDecl *of =
                              argument->getAsCXXRecordDecl();
                          return of != nullptr && of->hasDefinition() &&
                                 of->isDerivedFrom(&record) && holds(argument);
                        });
  }
  /// RFC 0053, amendment 107: the types of objects are read as they are
  /// written: what a derived class adds is not asked for.
  bool asWritten = false;
  /// Amendment 237: and what erases its contents names nothing.
  bool asShown = false;
  [[nodiscard]] bool mayDerive(const clang::CXXRecordDecl &record) const {
    return !asWritten && derivable(record);
  }

  /// `search`, for a class the table calls `erased`, whose private members
  /// say `void *`: what safe code can reach an object in it through. A
  /// callable gives the callable it holds (`target`) and what its call
  /// returns by reference; a future gives its result; a thread object gives
  /// nothing; one that names no type (`std::any`) may hold anything.
  [[nodiscard]] bool searchErased(const clang::CXXRecordDecl &record,
                                  clang::QualType target, Seen &seen,
                                  unsigned depth, Taken how) {
    if (threadClass(ast.getCanonicalTagType(&record)))
      return false;
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&record);
    const llvm::SmallVector<clang::QualType, 4> arguments =
        specialization == nullptr ? llvm::SmallVector<clang::QualType, 4>()
                                  : typeArguments(*specialization);
    if (arguments.empty())
      return true;
    return llvm::any_of(arguments, [&](clang::QualType argument) {
      const auto *called = argument->getAs<clang::FunctionType>();
      if (called == nullptr)
        return search(argument, target, seen, depth + 1, how);
      const clang::QualType result = called->getReturnType();
      return hasCallOperator(target->getAsCXXRecordDecl()) ||
             (pointerLike(result) &&
              search(result->getPointeeType(), target, seen, depth + 1, how));
    });
  }

  /// `ownsItsOwn`: the members of `record` and of its bases, searched for
  /// an object related to `target`. A base is not asked whether it is
  /// related: it is part of the object the question is about.
  [[nodiscard]] bool ownsOfType(const clang::CXXRecordDecl *record,
                                clang::QualType target, Seen &seen,
                                unsigned depth, bool owned) {
    if (depth > Deepest)
      return true;
    if (synchronizer(*record))
      return false;
    if (anyElement(*record, [&](clang::QualType element) {
          return !element->isPointerType() &&
                 search(element, target, seen, depth + 1);
        }))
      return true;
    const bool owner = ownsPointers(*record, owned);
    for (const clang::CXXBaseSpecifier &base : record->bases()) {
      const clang::CXXRecordDecl *of = base.getType()->getAsCXXRecordDecl();
      if (of != nullptr)
        of = of->getDefinition();
      if (of == nullptr || ownsOfType(of, target, seen, depth + 1, owner))
        return true;
    }
    return llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
      clang::QualType type = field->getType();
      while (const clang::ArrayType *array = ast.getAsArrayType(type))
        type = array->getElementType();
      if (type->isReferenceType())
        return false;
      if (type->isPointerType())
        return owner && !type->isFunctionPointerType() &&
               ownsBlock(*record, type) &&
               search(type->getPointeeType(), target, seen, depth + 1);
      return search(
          type, target, seen, depth + 1,
          {.owned = owner && privatePart(*record, type->getAsCXXRecordDecl()),
           .exact = true});
    });
  }

  [[nodiscard]] bool viewArgument(
      const clang::TemplateArgument &argument,
      llvm::function_ref<bool(const clang::CXXRecordDecl *part)> holds) {
    if (argument.getKind() == clang::TemplateArgument::Type) {
      const clang::QualType type = argument.getAsType();
      return type->isReferenceType() || holds(type->getAsCXXRecordDecl());
    }
    if (argument.getKind() == clang::TemplateArgument::Pack)
      return llvm::any_of(argument.pack_elements(),
                          [&](const clang::TemplateArgument &inner) {
                            return viewArgument(inner, holds);
                          });
    return false;
  }

  [[nodiscard]] bool computeView(const clang::CXXRecordDecl &record) {
    return computeView(record, [this](const clang::CXXRecordDecl *part) {
      return viewClass(part);
    });
  }
  /// Whether objects of `record` hold a borrow, where `holds` says which of its
  /// parts' classes do.
  [[nodiscard]] bool computeView(
      const clang::CXXRecordDecl &record,
      llvm::function_ref<bool(const clang::CXXRecordDecl *part)> holds) {
    if (record.hasAttr<clang::PointerAttr>())
      return true;
    if (isLibrary(record)) {
      // A library template is a view when one of its arguments is: what it
      // holds is not read from its private members.
      const auto *specialization =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&record);
      if (specialization != nullptr && classIs(record, "decays"))
        return llvm::any_of(
            typeArguments(*specialization), [&](clang::QualType argument) {
              return viewArgument(clang::TemplateArgument(argument), holds);
            });
      return specialization != nullptr &&
             llvm::any_of(specialization->getTemplateArgs().asArray(),
                          [&](const clang::TemplateArgument &argument) {
                            return viewArgument(argument, holds);
                          });
    }
    for (const clang::CXXBaseSpecifier &base : record.bases())
      if (holds(base.getType()->getAsCXXRecordDecl()))
        return true;
    for (const clang::FieldDecl *field : record.fields()) {
      clang::QualType type = field->getType();
      if (type->isReferenceType()) {
        // (RFC 0068 §2: to an aliased object, what a pointer member is.)
        if (record.isLambda() || !refersToAliased(type))
          return true;
        continue;
      }
      while (const clang::ArrayType *array = ast.getAsArrayType(type))
        type = array->getElementType();
      if (type->isPointerType()) {
        // A pointer member is a reference, unless it is a lambda's capture
        // or says WEAVEC_BORROWED.
        if (type->isFunctionPointerType())
          continue;
        if (record.isLambda() ||
            hasAnnotation(annotationsOf(field->getType(), ast),
                          BorrowedAnnotation))
          return true;
        continue;
      }
      // (RFC 0068 amendment 6: so is the place that an object of an aliased
      // class keeps of itself in the list that owns it.)
      if ((!placeInList(type) || !aliased(&record)) &&
          holds(type->getAsCXXRecordDecl()))
        return true;
    }
    return false;
  }
};

/// RFC 0053, amendment 219: the parameters of `function`, objects given by
/// reference, whose callables it copies where they outlive the call.
llvm::SmallVector<unsigned, 2>
copiesCallables(clang::ASTContext &ast, CxxKinds &kinds,
                const clang::FunctionDecl &function);

/// RFC 0053 amendment 83: whether `lambda`, which initializes `field` where it
/// is declared, may be kept there though it captures the object. Reports one
/// that may change what keeps it.
bool keptInOwnMember(clang::ASTContext &ast, CxxKinds &kinds,
                     const clang::LambdaExpr &lambda,
                     const clang::FieldDecl &field, const RuleReport &report);

/// RFC 0053, amendment 84: checks the default initializer of `field`, a
/// member of `record`, for a view into another member of the object.
void checkDefaultView(clang::ASTContext &ast, CxxKinds &kinds,
                      const clang::CXXRecordDecl &record,
                      const clang::FieldDecl &field, const RuleReport &report);

/// RFC 0044 §5 to §9, RFC 0046: the flow rules for one safe function's
/// body (a lambda's too, `lambda` the expression that wrote it). Whether
/// the dataflow settled.
bool checkCxxFlow(clang::ASTContext &ast, CxxKinds &kinds,
                  const clang::FunctionDecl &function, const clang::Stmt &body,
                  const clang::LambdaExpr *lambda, const RuleReport &report);

} // namespace weavec::frontend

#endif // WEAVEC_LIB_FRONTEND_SAFECXXKINDS_H
